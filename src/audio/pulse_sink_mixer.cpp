// SPDX-License-Identifier: MIT
#include "pulse_sink_mixer.hpp"

#include <pulse/pulseaudio.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <functional>

namespace cz::audio {

namespace {
using Clock = std::chrono::steady_clock;

struct SinkInfo {
  bool done = false, found = false;
  uint32_t volume = 0;
  uint8_t channels = 0;
  bool muted = false;
};
}  // namespace

struct PulseSinkMixer::Impl {
  PulseSinkMixerConfig cfg;
  LogFn log;
  pa_mainloop* ml = nullptr;
  pa_context* ctx = nullptr;
  Clock::time_point retry_at{};
  bool dirty = false;
  bool warned = false;

  ~Impl() { disconnect(); }

  void say(hg::LogLevel l, const std::string& m) {
    if (log) log(l, m);
  }

  void disconnect() {
    if (ctx) {
      pa_context_set_subscribe_callback(ctx, nullptr, nullptr);
      pa_context_disconnect(ctx);
      pa_context_unref(ctx);
      ctx = nullptr;
    }
    if (ml) {
      pa_mainloop_free(ml);
      ml = nullptr;
    }
  }

  bool ready() const { return ctx && pa_context_get_state(ctx) == PA_CONTEXT_READY; }

  // Runs the mainloop until done() or the deadline; false on timeout or a broken connection.
  bool pump(Clock::time_point deadline, const std::function<bool()>& done) {
    while (!done()) {
      if (!PA_CONTEXT_IS_GOOD(pa_context_get_state(ctx))) return false;
      const auto now = Clock::now();
      if (now >= deadline) return false;
      const auto us = std::chrono::duration_cast<std::chrono::microseconds>(deadline - now).count();
      if (pa_mainloop_prepare(ml, static_cast<int>(std::min<long long>(us, 100000))) < 0) return false;
      if (pa_mainloop_poll(ml) < 0) return false;
      if (pa_mainloop_dispatch(ml) < 0) return false;
    }
    return true;
  }

  static void on_event(pa_context*, pa_subscription_event_type_t t, uint32_t, void* ud) {
    const auto facility = t & PA_SUBSCRIPTION_EVENT_FACILITY_MASK;
    if (facility == PA_SUBSCRIPTION_EVENT_SINK || facility == PA_SUBSCRIPTION_EVENT_SERVER)
      static_cast<Impl*>(ud)->dirty = true;
  }

  bool connect() {
    if (ready()) return true;
    disconnect();
    if (Clock::now() < retry_at) return false;
    ml = pa_mainloop_new();
    pa_proplist* pl = pa_proplist_new();
    pa_proplist_sets(pl, PA_PROP_APPLICATION_NAME, cfg.conn.app_name.c_str());
    pa_proplist_sets(pl, PA_PROP_APPLICATION_ID, "hermes-gadget");
    ctx = pa_context_new_with_proplist(pa_mainloop_get_api(ml), cfg.conn.app_name.c_str(), pl);
    pa_proplist_free(pl);
    const char* server = cfg.conn.server.empty() ? nullptr : cfg.conn.server.c_str();
    const auto deadline = Clock::now() + std::chrono::milliseconds(cfg.conn.connect_timeout_ms);
    if (!ctx || pa_context_connect(ctx, server, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0 ||
        !pump(deadline, [this] { return pa_context_get_state(ctx) == PA_CONTEXT_READY; })) {
      if (!warned) say(hg::LogLevel::Warn, "no sound server for the system volume");
      warned = true;
      disconnect();
      retry_at = Clock::now() + std::chrono::milliseconds(cfg.retry_ms);
      return false;
    }
    if (warned) say(hg::LogLevel::Info, "sound server back for the system volume");
    warned = false;
    pa_context_set_subscribe_callback(ctx, &Impl::on_event, this);
    if (pa_operation* o = pa_context_subscribe(
            ctx, static_cast<pa_subscription_mask_t>(PA_SUBSCRIPTION_MASK_SINK | PA_SUBSCRIPTION_MASK_SERVER), nullptr,
            nullptr))
      pa_operation_unref(o);
    dirty = true;  // whatever happened while there was no connection
    return true;
  }

  // Waits for an operation; a timeout or a broken connection drops the connection.
  bool wait(pa_operation* op) {
    if (!op) return false;
    const auto deadline = Clock::now() + std::chrono::milliseconds(cfg.timeout_ms);
    const bool ok = pump(deadline, [op] { return pa_operation_get_state(op) != PA_OPERATION_RUNNING; });
    pa_operation_unref(op);
    if (!ok) disconnect();
    return ok;
  }

  std::string sink_name() {
    if (!cfg.sink.empty()) return cfg.sink;
    std::string name;
    auto cb = [](pa_context*, const pa_server_info* i, void* ud) {
      if (i && i->default_sink_name) *static_cast<std::string*>(ud) = i->default_sink_name;
    };
    if (!wait(pa_context_get_server_info(ctx, cb, &name))) return {};
    return name;
  }

  bool sink(const std::string& name, SinkInfo& out) {
    auto cb = [](pa_context*, const pa_sink_info* i, int eol, void* ud) {
      auto* s = static_cast<SinkInfo*>(ud);
      if (eol || !i || s->found) return;
      s->found = true;
      s->volume = pa_cvolume_max(&i->volume);
      s->channels = i->volume.channels;
      s->muted = i->mute != 0;
    };
    return wait(pa_context_get_sink_info_by_name(ctx, name.c_str(), cb, &out)) && out.found;
  }

  static void on_success(pa_context*, int success, void* ud) { *static_cast<int*>(ud) = success; }
};

PulseSinkMixer::PulseSinkMixer(PulseSinkMixerConfig cfg, LogFn log) : d_(std::make_unique<Impl>()) {
  d_->cfg = std::move(cfg);
  d_->log = std::move(log);
}

PulseSinkMixer::~PulseSinkMixer() = default;

int PulseSinkMixer::percent_from_volume(uint32_t volume) {
  return static_cast<int>((static_cast<uint64_t>(volume) * 100 + PA_VOLUME_NORM / 2) / PA_VOLUME_NORM);
}

uint32_t PulseSinkMixer::volume_from_percent(int percent) {
  return static_cast<uint32_t>(static_cast<uint64_t>(std::clamp(percent, 0, 100)) * PA_VOLUME_NORM / 100);
}

std::optional<SinkLevel> PulseSinkMixer::read() {
  Impl& d = *d_;
  if (!d.connect()) return std::nullopt;
  const std::string name = d.sink_name();
  SinkInfo s;
  if (name.empty() || !d.sink(name, s)) return std::nullopt;
  return SinkLevel{percent_from_volume(s.volume), s.muted};
}

bool PulseSinkMixer::set_percent(int percent) {
  Impl& d = *d_;
  if (!d.connect()) return false;
  const std::string name = d.sink_name();
  SinkInfo s;
  if (name.empty() || !d.sink(name, s) || s.channels == 0) return false;
  pa_cvolume cv;
  pa_cvolume_set(&cv, s.channels, volume_from_percent(percent));
  int ok = 0;
  return d.wait(pa_context_set_sink_volume_by_name(d.ctx, name.c_str(), &cv, &Impl::on_success, &ok)) && ok;
}

bool PulseSinkMixer::set_muted(bool muted) {
  Impl& d = *d_;
  if (!d.connect()) return false;
  const std::string name = d.sink_name();
  if (name.empty()) return false;
  int ok = 0;
  return d.wait(pa_context_set_sink_mute_by_name(d.ctx, name.c_str(), muted ? 1 : 0, &Impl::on_success, &ok)) && ok;
}

bool PulseSinkMixer::changed() {
  Impl& d = *d_;
  if (!d.ready() && !d.connect()) return false;
  for (int i = 0; i < 64 && pa_mainloop_iterate(d.ml, 0, nullptr) > 0; ++i) {
  }
  if (!PA_CONTEXT_IS_GOOD(pa_context_get_state(d.ctx))) {
    d.disconnect();
    d.retry_at = Clock::now() + std::chrono::milliseconds(d.cfg.retry_ms);
    return false;
  }
  const bool c = d.dirty;
  d.dirty = false;
  return c;
}

}  // namespace cz::audio
