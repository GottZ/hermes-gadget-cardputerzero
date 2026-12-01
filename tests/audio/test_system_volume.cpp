// SPDX-License-Identifier: MIT
// SystemVolume: the volume keys step the sink as the launcher does, and the
// core's setting follows the sink without ever overriding it on a reload.
// The sink is a double here; test_pulse.cpp runs PulseSinkMixer against a
// PipeWire server.
#include <vector>

#include "audio/system_volume.hpp"
#include "check.hpp"

using namespace cz::audio;

namespace {

struct FakeMixer final : SinkMixer {
  bool present = true;
  SinkLevel level{40, false};
  bool event = false;
  int writes = 0;
  std::optional<SinkLevel> read() override {
    if (!present) return std::nullopt;
    return level;
  }
  bool set_percent(int p) override {
    if (!present) return false;
    level.percent = p;
    ++writes;
    return true;
  }
  bool set_muted(bool m) override {
    if (!present) return false;
    level.muted = m;
    ++writes;
    return true;
  }
  bool changed() override {
    const bool e = event;
    event = false;
    return e;
  }
};

struct Core {  // what the core's console does with "set volume N": store, then reload all settings
  SystemVolume* sv = nullptr;
  int stored = 70;
  std::vector<int> written;
  void set(int p) {
    stored = p;
    written.push_back(p);
    reload();
  }
  void reload() { sv->from_core(stored); }  // load_settings() → AudioOut::set_volume
};

struct Rig {
  FakeMixer mixer;
  SystemVolume sv{&mixer};
  Core core;
  Rig() {
    core.sv = &sv;
    sv.set_core_writer([this](int p) { core.set(p); });
  }
};

}  // namespace

TEST("system volume: steps of 10 from the rounded level, as the launcher") {
  CHECK_EQ(round_volume_percent(75), 80);
  CHECK_EQ(round_volume_percent(74), 70);
  CHECK_EQ(round_volume_percent(-5), 0);
  CHECK_EQ(round_volume_percent(130), 100);
  CHECK_EQ(level_after({40, false}, VolumeKey::Up).percent, 50);
  CHECK_EQ(level_after({40, false}, VolumeKey::Down).percent, 30);
  CHECK_EQ(level_after({75, false}, VolumeKey::Up).percent, 90);
  CHECK_EQ(level_after({75, false}, VolumeKey::Down).percent, 70);
  CHECK_EQ(level_after({100, false}, VolumeKey::Up).percent, 100);
  CHECK_EQ(level_after({3, false}, VolumeKey::Down).percent, 0);
  // A step unmutes; mute toggles and keeps the level.
  const SinkLevel up = level_after({60, true}, VolumeKey::Up);
  CHECK(!up.muted);
  CHECK_EQ(up.percent, 70);
  const SinkLevel m = level_after({60, false}, VolumeKey::Mute);
  CHECK(m.muted);
  CHECK_EQ(m.percent, 60);
  CHECK(!level_after(m, VolumeKey::Mute).muted);
}

TEST("system volume: the notice names the system's level") {
  CHECK_EQ(volume_notice(SinkLevel{70, false}), std::string("Volume 70%"));
  CHECK_EQ(volume_notice(SinkLevel{70, true}), std::string("Muted"));
  CHECK_EQ(volume_notice(std::nullopt), std::string("No audio device"));
  CHECK_EQ(core_percent({70, true}), 0);
  CHECK_EQ(core_percent({140, false}), 100);
}

TEST("system volume: keys step the sink and the core's setting follows") {
  Rig r;
  r.sv.sync();
  CHECK_EQ(r.core.stored, 40);  // the system's value, not the core's 70
  CHECK_EQ(r.mixer.writes, 0);
  auto l = r.sv.key(VolumeKey::Up);
  CHECK(l.has_value());
  CHECK_EQ(r.mixer.level.percent, 50);
  CHECK_EQ(r.core.stored, 50);
  r.sv.key(VolumeKey::Down);
  r.sv.key(VolumeKey::Down);
  CHECK_EQ(r.mixer.level.percent, 30);
  l = r.sv.key(VolumeKey::Mute);
  CHECK(r.mixer.level.muted);
  CHECK_EQ(r.mixer.level.percent, 30);  // mute keeps the level
  CHECK_EQ(r.core.stored, 0);
  CHECK_EQ(volume_notice(l), std::string("Muted"));
  r.sv.key(VolumeKey::Mute);
  CHECK(!r.mixer.level.muted);
  CHECK_EQ(r.core.stored, 30);
}

TEST("system volume: a change from outside shows at the next key") {
  Rig r;
  r.sv.sync();
  r.mixer.level = {80, false};  // the launcher, another app, wpctl
  const auto l = r.sv.key(VolumeKey::Down);
  CHECK_EQ(l->percent, 70);
  CHECK_EQ(r.mixer.level.percent, 70);
}

TEST("system volume: a change from outside reaches the core's setting when polled") {
  Rig r;
  r.sv.sync();
  r.mixer.level = {90, false};
  r.sv.poll();
  CHECK_EQ(r.core.stored, 40);  // no event yet: nothing read
  r.mixer.event = true;
  r.sv.poll();
  CHECK_EQ(r.core.stored, 90);
  CHECK_EQ(r.mixer.writes, 0);  // reading back never writes the sink
}

TEST("system volume: the core's setting and speaker.volume set the sink") {
  Rig r;
  r.sv.sync();
  r.sv.from_core(65);  // the settings list or the agent's speaker.volume
  CHECK_EQ(r.mixer.level.percent, 65);
  CHECK(!r.mixer.level.muted);
  r.sv.from_core(0);  // 0 mutes and keeps the level
  CHECK(r.mixer.level.muted);
  CHECK_EQ(r.mixer.level.percent, 65);
  r.sv.from_core(20);  // any other value unmutes
  CHECK(!r.mixer.level.muted);
  CHECK_EQ(r.mixer.level.percent, 20);
}

TEST("system volume: a reload of the core's settings never overrides the system") {
  Rig r;
  r.core.reload();  // App::begin loads the stored 70 before the port has synced
  CHECK_EQ(r.mixer.writes, 0);
  CHECK_EQ(r.mixer.level.percent, 40);
  r.sv.sync();
  r.mixer.level = {90, false};  // changed outside, no event seen yet
  r.core.reload();              // e.g. a brightness key: the core re-applies all settings
  CHECK_EQ(r.mixer.writes, 0);
  CHECK_EQ(r.mixer.level.percent, 90);
}

TEST("system volume: without a sink nothing breaks and the keys say so") {
  Rig r;
  r.mixer.present = false;
  r.sv.sync();
  CHECK(!r.sv.key(VolumeKey::Up).has_value());
  CHECK_EQ(volume_notice(r.sv.key(VolumeKey::Mute)), std::string("No audio device"));
  r.sv.from_core(50);
  r.mixer.event = true;
  r.sv.poll();
  CHECK(r.core.written.empty());
  SystemVolume none(nullptr);
  none.sync();
  none.from_core(30);
  none.poll();
  CHECK(!none.key(VolumeKey::Down).has_value());
}

TEST("system volume: the speaker plays at 100 % and hands its volume to the sink") {
  struct Out final : hg::AudioOut {
    int volume = -1;
    bool begin(uint32_t) override { return true; }
    void write(const int16_t*, size_t) override {}
    void end() override {}
    void abort() override {}
    bool busy() const override { return false; }
    void set_volume(uint8_t p) override { volume = p; }
  };
  Rig r;
  r.sv.sync();
  auto inner = std::make_unique<Out>();
  Out* raw = inner.get();
  SystemVolumeSpeaker spk(std::move(inner), r.sv);
  CHECK_EQ(raw->volume, 100);
  spk.set_volume(30);
  CHECK_EQ(raw->volume, 100);
  CHECK_EQ(r.mixer.level.percent, 30);
}
