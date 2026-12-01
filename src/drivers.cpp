#include "drivers.hpp"

#include <algorithm>
#include <mutex>
#include <sstream>

#include "audio/agc.hpp"
#include "audio/alsa_audio.hpp"
#include "audio/opus_decoder.hpp"
#include "audio/pulse_audio.hpp"
#include "audio/pulse_sink_mixer.hpp"
#include "audio/system_volume.hpp"
#include "audio/wav_file_audio.hpp"
#include "periph/backlight.hpp"
#include "periph/headphone.hpp"
#include "periph/imu.hpp"
#include "periph/ir_service.hpp"
#include "periph/lirc_io.hpp"
#include "periph/rpicam_camera.hpp"
#include "periph/sysfs_power.hpp"
#include "periph/system_sensors.hpp"

namespace czd {
namespace {

// The microphone with the automatic gain in front of the app: each recording
// starts the gain stage (begin), and every chunk passes through it on its way.
class AgcMic final : public hg::AudioIn {
 public:
  AgcMic(cz::audio::AgcConfig cfg) : agc_(cfg) {}
  void set_inner(std::unique_ptr<hg::AudioIn> inner) { inner_ = std::move(inner); }
  bool start(uint32_t rate) override {
    {
      std::lock_guard<std::mutex> lock(mu_);
      agc_.begin(rate);
    }
    return inner_ && inner_->start(rate);
  }
  void stop() override {
    if (inner_) inner_->stop();
  }
  // On the capture thread.
  void process(std::vector<int16_t>& pcm) {
    std::lock_guard<std::mutex> lock(mu_);
    agc_.process(pcm.data(), pcm.size());
  }
  float gain_db() {
    std::lock_guard<std::mutex> lock(mu_);
    return agc_.gain_db();
  }

 private:
  std::mutex mu_;
  cz::audio::Agc agc_;
  std::unique_ptr<hg::AudioIn> inner_;
};

std::vector<std::string> split_words(const std::string& s) {
  std::istringstream ss(s);
  std::vector<std::string> out;
  for (std::string w; ss >> w;) out.push_back(w);
  return out;
}

}  // namespace

struct Drivers::Impl {
  Impl(const cz::Config& c, cz::MainLoop& l, cz::LinuxSystem& s, cz::PanelDisplay& p, std::function<hg::App*()> a)
      : cfg(c), loop(l), sys(s), panel(p), app(std::move(a)) {}
  const cz::Config& cfg;
  cz::MainLoop& loop;
  cz::LinuxSystem& sys;
  cz::PanelDisplay& panel;
  std::function<hg::App*()> app;

  std::unique_ptr<hg::AudioIn> mic;
  AgcMic* agc = nullptr;
  // The system volume (pulse only): outlives the speaker, which hands it the core's volume.
  std::unique_ptr<cz::audio::SinkMixer> mixer;
  std::unique_ptr<cz::audio::SystemVolume> volume;
  uint32_t volume_polled_ms = 0;
  std::unique_ptr<hg::AudioOut> speaker;
  std::unique_ptr<cz::audio::OpusDecoder> opus;
  std::unique_ptr<cz::periph::SysfsPower> power;
  std::unique_ptr<cz::periph::Backlight> backlight;
  std::unique_ptr<cz::periph::ImuReader> imu;
  std::unique_ptr<cz::periph::HeadphoneJack> jack;
  std::unique_ptr<cz::periph::SystemSensors> sensors;
  std::unique_ptr<cz::periph::LinuxLircIo> lirc;
  std::unique_ptr<cz::periph::IrService> ir;
  std::unique_ptr<cz::periph::RpicamCamera> camera;
  bool camera_was_open = false;
  std::string audio_desc;

  std::function<void(hg::LogLevel, std::string)> log(const char* tag) {
    return [this, tag](hg::LogLevel l, std::string m) { sys.log_from(l, tag, m); };
  }
  // Runs `fn` with the app on the app thread (drivers call this from their own threads).
  void with_app(std::function<void(hg::App&)> fn) {
    loop.post([this, fn = std::move(fn)] {
      if (hg::App* a = app()) fn(*a);
    });
  }
};

Drivers::Drivers(const cz::Config& cfg, cz::MainLoop& loop, cz::LinuxSystem& sys, cz::PanelDisplay& panel,
                 std::function<hg::App*()> app)
    : d_(new Impl(cfg, loop, sys, panel, std::move(app))) {
  Impl& d = *d_;
  cz::audio::AgcConfig agc_cfg;
  agc_cfg.enabled = cfg.agc;
  agc_cfg.fixed_gain = static_cast<float>(cfg.mic_gain);
  auto agc_mic = std::make_unique<AgcMic>(agc_cfg);
  d.agc = agc_mic.get();
  auto samples = [&d](std::vector<int16_t> pcm) {
    if (d.agc) d.agc->process(pcm);
    d.loop.post([&d, pcm = std::move(pcm)] {
      if (hg::App* a = d.app()) a->on_mic_samples(pcm.data(), pcm.size());
    });
  };

  // --- audio -----------------------------------------------------------------------------
  const auto& be = cfg.audio_backend;
  if (be == "pulse") {
    cz::audio::PulseMicConfig mc;
    mc.source = cfg.audio_input;
    mc.channels = static_cast<unsigned>(cfg.mic_channels);
    mc.channel = cfg.mic_channel;
    mc.conn.role = cfg.media_role;
    d.mic = std::make_unique<cz::audio::PulseMic>(mc, samples, d.log("mic"));
    cz::audio::PulseSpeakerConfig sc;
    sc.sink = cfg.audio_output;
    sc.rate = static_cast<unsigned>(cfg.speaker_rate);
    sc.conn.role = cfg.media_role;
    d.speaker = std::make_unique<cz::audio::PulseSpeaker>(sc, d.log("speaker"));
    cz::audio::PulseSinkMixerConfig vc;
    vc.sink = cfg.audio_output;
    d.mixer = std::make_unique<cz::audio::PulseSinkMixer>(vc, d.log("volume"));
    d.audio_desc = "pulse";
  } else if (be == "alsa") {
    cz::audio::AlsaMicConfig mc;
    if (!cfg.audio_input.empty()) mc.device = cfg.audio_input;
    mc.channels = static_cast<unsigned>(cfg.mic_channels);
    mc.channel = cfg.mic_channel;
    d.mic = std::make_unique<cz::audio::AlsaMic>(mc, samples, d.log("mic"));
    cz::audio::AlsaSpeakerConfig sc;
    if (!cfg.audio_output.empty()) sc.device = cfg.audio_output;
    sc.rate = static_cast<unsigned>(cfg.speaker_rate);
    d.speaker = std::make_unique<cz::audio::AlsaSpeaker>(sc, d.log("speaker"));
    d.audio_desc = "alsa";
  } else if (be == "file") {
    if (!cfg.mic_file.empty()) d.mic = std::make_unique<cz::audio::WavFileMic>(cfg.mic_file, samples, d.log("mic"));
    if (!cfg.speaker_file.empty()) {
      cz::audio::WavFileSpeakerOptions o;
      o.rate = static_cast<unsigned>(cfg.speaker_rate);
      d.speaker = std::make_unique<cz::audio::WavFileSpeaker>(cfg.speaker_file, d.log("speaker"), o);
    }
    d.audio_desc = "file";
  } else {
    d.audio_desc = "none";
  }
  if (d.mixer && d.speaker) {  // one volume: the system's (system_volume.hpp)
    d.volume = std::make_unique<cz::audio::SystemVolume>(d.mixer.get());
    d.volume->set_core_writer([&d](int p) {
      if (hg::App* a = d.app()) a->console("set volume " + std::to_string(p));
    });
    d.speaker = std::make_unique<cz::audio::SystemVolumeSpeaker>(std::move(d.speaker), *d.volume);
  }
  if (d.speaker && cfg.opus) d.opus = std::make_unique<cz::audio::OpusDecoder>(d.log("opus"));
  if (d.mic) {  // every microphone goes through the automatic gain
    agc_mic->set_inner(std::move(d.mic));
    d.mic = std::move(agc_mic);
  } else {
    d.agc = nullptr;
  }

  // --- power and backlight -----------------------------------------------------------------
  if (cfg.power) {
    cz::periph::PowerConfig pc;
    pc.poweroff_argv = split_words(cfg.power_off_cmd);
    pc.can_power_off = !pc.poweroff_argv.empty();
    pc.log = d.log("power");
    auto p = std::make_unique<cz::periph::SysfsPower>(pc);
    if (p->found()) d.power = std::move(p);
  }
  if (!cfg.backlight.empty() && !cfg.display_device.empty()) {
    cz::periph::BacklightConfig bc;
    if (cfg.backlight != "auto") bc.name = cfg.backlight;
    bc.log = d.log("backlight");
    auto b = std::make_unique<cz::periph::Backlight>(bc);
    if (b->available()) d.backlight = std::move(b);
  }

  // --- motion, compass ----------------------------------------------------------------------
  if (cfg.imu) {
    cz::periph::ImuConfig ic;
    ic.log = d.log("imu");
    if (cfg.imu_axes.size() == 6) {
      ic.accel_map = {static_cast<uint8_t>(cfg.imu_axes[0]), static_cast<int8_t>(cfg.imu_axes[1]),
                      static_cast<uint8_t>(cfg.imu_axes[2]), static_cast<int8_t>(cfg.imu_axes[3]),
                      static_cast<uint8_t>(cfg.imu_axes[4]), static_cast<int8_t>(cfg.imu_axes[5])};
    }
    auto imu = std::make_unique<cz::periph::ImuReader>(ic);
    if (imu->open() && imu->has_accel()) d.imu = std::move(imu);
  }
  if (cfg.headphones) {
    cz::periph::HeadphoneConfig hc;
    hc.log = d.log("jack");
    d.jack = std::make_unique<cz::periph::HeadphoneJack>(hc);
  }
  d.sensors = std::make_unique<cz::periph::SystemSensors>();

  // --- infrared ------------------------------------------------------------------------------
  if (cfg.ir) {
    cz::periph::LircConfig lc;
    lc.log = d.log("ir");
    auto io = std::make_unique<cz::periph::LinuxLircIo>(lc);
    if (io->can_send() || io->can_receive()) {
      d.lirc = std::move(io);
      cz::periph::IrServiceConfig ic;
      ic.log = d.log("ir");
      d.ir = std::make_unique<cz::periph::IrService>(*d.lirc, ic);
      d.ir->set_on_learned([&d](const cz::periph::LearnResult& r) {
        hg::json::Value data = r.to_json();
        d.with_app([data](hg::App& a) { a.emit_event("ir.learned", data, true); });
      });
      d.ir->set_on_code([&d](const cz::periph::IrCode& c) {
        hg::json::Value data = c.to_json();
        d.with_app([data](hg::App& a) { a.emit_event("ir.received", data, false); });
      });
    }
  }

  // --- camera --------------------------------------------------------------------------------
  if (cfg.camera) {
    cz::periph::RpicamConfig rc;
    rc.program = cfg.camera_vid.find('/') == std::string::npos ? "/usr/bin/" + cfg.camera_vid : cfg.camera_vid;
    rc.rotation = cfg.camera_rotation;
    if (!cfg.camera_mode.empty()) {
      for (auto* argv : {&rc.preview_argv, &rc.capture_argv}) {
        auto it = std::find(argv->begin(), argv->end(), std::string("--codec"));
        if (it != argv->end()) argv->insert(it, {"--mode", cfg.camera_mode});
      }
    }
    rc.log = d.log("camera");
    auto cam = std::make_unique<cz::periph::RpicamCamera>(panel, rc);
    if (cam->available()) d.camera = std::move(cam);
  }
}

Drivers::~Drivers() { stop(); }

hg::AudioIn* Drivers::mic() { return d_->mic.get(); }
hg::AudioOut* Drivers::speaker() { return d_->speaker.get(); }
hg::AudioDecoder* Drivers::decoder() { return d_->opus.get(); }
hg::Power* Drivers::power() { return d_->power.get(); }
hg::Camera* Drivers::camera() { return d_->camera.get(); }
bool Drivers::camera_shot_on_screen() const { return d_->camera && d_->camera->shot_on_screen(); }
bool Drivers::camera_send_shot(uint32_t ttl_ms) { return d_->camera && d_->camera->send_shot(ttl_ms); }
void Drivers::camera_cancel_send() {
  if (d_->camera) d_->camera->cancel_send();
}
bool Drivers::has_motion() const { return d_->imu != nullptr; }

std::function<void(uint8_t)> Drivers::backlight_hook() {
  if (!d_->backlight) return {};
  auto* b = d_->backlight.get();
  return [b](uint8_t percent) { b->set_percent(percent); };
}

std::vector<hg::Action> Drivers::actions() {
  std::vector<hg::Action> out;
  if (d_->camera) out.push_back(d_->camera->make_capture_action());
  if (d_->ir) {
    if (d_->lirc->can_send()) out.push_back(d_->ir->make_send_action());
    if (d_->lirc->can_receive()) out.push_back(d_->ir->make_learn_action());
  }
  return out;
}

void Drivers::start(hg::App&) {
  Impl& d = *d_;
  if (d.volume) d.volume->sync();  // the core's volume setting shows the system's from now on
  if (d.imu) {
    d.imu->set_on_motion([&d](int16_t x, int16_t y, int16_t z) {
      d.with_app([x, y, z](hg::App& a) { a.on_motion(x, y, z); });
    });
    d.imu->start();
  }
  if (d.jack) {
    d.jack->set_on_change([&d](bool in) {
      d.with_app([in](hg::App& a) {
        a.set_sensor("headphones", in ? 1 : 0);
        a.emit_event("headphones", hg::json::Value::object().set("plugged", in), false);
      });
    });
    if (!d.jack->start()) d.jack.reset();
  }
}

void Drivers::tick(hg::App& app) {
  Impl& d = *d_;
  // The camera's subprocess runs only while its screen is open (or a capture needs it).
  const bool open = app.camera_open();
  if (d.camera && d.camera_was_open && !open) {
    d.camera->stop();
    d.camera->discard_shot();  // a photo promised to Hermes stays until it is fetched or expires
  }
  d.camera_was_open = open;
  // Motion while dozing: slower, still under the core's two-second stale limit.
  if (d.imu) {
    const double want = app.dozing() ? 2.0 : 10.0;
    if (d.imu->rate_hz() != want) d.imu->set_rate_hz(want);
  }
  // The system volume changed elsewhere (launcher, other apps): the core's setting follows.
  if (d.volume && d.sys.now_ms() - d.volume_polled_ms >= 250) {
    d.volume_polled_ms = d.sys.now_ms();
    d.volume->poll();
  }
}

std::function<std::string(int)> Drivers::volume_key() {
  cz::audio::SystemVolume* v = d_->volume.get();
  if (!v) return {};
  return [v](int step) {
    return cz::audio::volume_notice(v->key(step > 0   ? cz::audio::VolumeKey::Up
                                           : step < 0 ? cz::audio::VolumeKey::Down
                                                      : cz::audio::VolumeKey::Mute));
  };
}

void Drivers::poll_sensors(hg::App& app) {
  Impl& d = *d_;
  if (d.power) {
    if (auto r = d.power->read_all()) {
      if (r->status.battery_percent) app.set_sensor("battery_pct", *r->status.battery_percent);
      if (r->status.battery_mv) app.set_sensor("battery_mv", *r->status.battery_mv);
      if (r->status.charging) app.set_sensor("charging", *r->status.charging ? 1 : 0);
      if (r->extra.current_ma) app.set_sensor("battery_ma", *r->extra.current_ma);
      if (r->extra.temperature_c) app.set_sensor("battery_temp_c", *r->extra.temperature_c);
    }
  }
  const auto s = d.sensors->read();
  if (s.cpu_temp_c) app.set_sensor("cpu_temp_c", *s.cpu_temp_c);
  if (s.wifi_rssi_dbm) app.set_sensor("wifi_rssi_dbm", *s.wifi_rssi_dbm);
  if (d.imu) {
    if (auto h = d.imu->last_heading()) app.set_sensor("heading_deg", static_cast<double>(static_cast<int>(*h)));
    if (auto t = d.imu->imu_temp_c()) app.set_sensor("imu_temp_c", static_cast<double>(static_cast<int>(*t * 10)) / 10);
  }
}

void Drivers::diag(hg::json::Value& port) {
  Impl& d = *d_;
  port.set("audio_backend", d.audio_desc);
  if (d.agc) port.set("mic_agc_gain_db", static_cast<double>(static_cast<int>(d.agc->gain_db() * 10)) / 10);
  port.set("mic", d.mic != nullptr).set("speaker", d.speaker != nullptr).set("opus", d.opus != nullptr);
  port.set("volume_control", d.volume ? "system" : "app");
  port.set("battery", d.power ? d.power->battery_path() : std::string("none"));
  port.set("backlight", d.backlight != nullptr).set("imu", d.imu != nullptr);
  port.set("compass", d.imu && d.imu->has_mag());
  port.set("headphone_jack", d.jack ? d.jack->device_path() : std::string("none"));
  port.set("ir_tx", d.lirc && d.lirc->can_send() ? d.lirc->tx_path() : std::string("none"));
  port.set("ir_rx", d.lirc && d.lirc->can_receive() ? d.lirc->rx_path() : std::string("none"));
  port.set("camera", d.camera != nullptr);
}

void Drivers::stop() {
  if (!d_) return;
  Impl& d = *d_;
  if (d.imu) d.imu->stop();
  if (d.jack) d.jack->stop();
  if (d.ir) d.ir->stop();
  if (d.camera) d.camera->stop();
  if (d.mic) d.mic->stop();
  if (d.speaker) d.speaker->abort();
}

}  // namespace czd
