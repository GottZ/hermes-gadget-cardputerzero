#include "setup_probe.hpp"

#include "text/strings.hpp"

#include "hg/json.hpp"

namespace czd {

void WsProbe::start(const std::string& url, const std::string& token, Done done) {
  cancel();
  done_ = std::move(done);
  token_ = token;
  started_ = now_();
  active_ = true;
  const uint32_t g = ++gen_;
  cz::net::WsCallbacks cb;
  cz::net::WsOptions opt;
  opt.connect_timeout_ms = 8000;
  cb.on_open = [this, g](uint32_t) {
    loop_.post([this, g] {
      if (g != gen_ || !active_ || !ws_) return;
      // The hello the core sends, minus capabilities: enough for the hub to answer.
      hg::json::Value hello = hg::json::Value::object();
      hello.set("type", "hello").set("proto", 1).set("device_id", device_id_()).set("name", "setup test");
      hello.set("board", "cardputer-zero").set("firmware", "setup").set("caps", hg::json::Value::object());
      if (!token_.empty()) hello.set("token", token_);
      ws_->send_text(hello.dump());
    });
  };
  cb.on_text = [this, g](uint32_t, std::string text) {
    loop_.post([this, g, text = std::move(text)] {
      if (g != gen_ || !active_) return;
      hg::json::Value m;
      if (!hg::json::parse(text, m)) return;
      const std::string& type = m["type"].as_string();
      if (type == "challenge") return finish(true, cz::tr(cz::Str::TestOk));
      if (type == "error") {
        const std::string& code = m["code"].as_string();
        if (code == "bad_token") return finish(false, cz::tr(cz::Str::TestBadToken));
        return finish(false, cz::tr(cz::Str::TestHermesSaid, {m["message"].as_string().empty() ? code : m["message"].as_string()}));
      }
    });
  };
  cb.on_closed = [this, g](uint32_t, std::string reason) {
    loop_.post([this, g, reason = std::move(reason)] {
      if (g != gen_ || !active_) return;
      finish(false, cz::describe_connect_failure(reason));
    });
  };
  ws_ = std::make_unique<cz::net::WsTransport>(std::move(cb), opt);
  ws_->connect(url, "hermes-gadget.v1");
}

void WsProbe::tick() {
  if (active_ && now_() - started_ > kTimeoutMs) finish(false, cz::tr(cz::Str::TestNoAnswer));
}

void WsProbe::finish(bool ok, std::string message) {
  if (!active_) return;
  active_ = false;
  ++gen_;
  Done done = std::move(done_);
  done_ = nullptr;
  // The socket closes on the next loop turn, outside its own callback chain.
  if (ws_) {
    auto* raw = ws_.release();
    loop_.post([raw] { delete raw; });
  }
  if (done) done(ok, std::move(message));
}

void WsProbe::cancel() {
  active_ = false;
  ++gen_;
  done_ = nullptr;
  ws_.reset();
}

}  // namespace czd
