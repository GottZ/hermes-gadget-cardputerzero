#include <linux/lirc.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>
#include <vector>

#include "check.hpp"
#include "fake_fs.hpp"
#include "fake_lirc.hpp"
#include "periph/ir_codec.hpp"
#include "periph/ir_service.hpp"
#include "periph/lirc_io.hpp"

namespace ir = cz::periph::ir;
using cz::periph::IrCode;
using cz::periph::IrService;
using cz::periph::IrServiceConfig;
using cz::periph::LearnResult;
using hg::json::Value;

namespace {

Value parse(const char* text) {
  Value v;
  hg::json::parse(text, v);
  return v;
}

// Receiver-like distortion: marks longer, spaces shorter.
std::vector<uint32_t> distort(std::vector<uint32_t> p, int mark_delta, int space_delta) {
  for (size_t i = 0; i < p.size(); ++i) {
    const int d = i % 2 == 0 ? mark_delta : space_delta;
    p[i] = static_cast<uint32_t>(static_cast<int>(p[i]) + d);
  }
  return p;
}

struct LearnBox {
  std::mutex mu;
  std::optional<LearnResult> result;
  int calls = 0;
  void set(const LearnResult& r) {
    std::lock_guard<std::mutex> lock(mu);
    result = r;
    ++calls;
  }
  int count() {
    std::lock_guard<std::mutex> lock(mu);
    return calls;
  }
  LearnResult get() {
    std::lock_guard<std::mutex> lock(mu);
    return result.value_or(LearnResult{});
  }
};

}  // namespace

TEST("ir: NEC frame layout") {
  CHECK_EQ(ir::nec_raw(0x04, 0x08), 0xF708FB04u);
  CHECK_EQ(ir::nec_raw(0x1234, 0x56), 0xA9561234u);  // extended: low byte, high byte
  const auto p = ir::nec_encode(0x04, 0x08, 0);
  CHECK_EQ(p.size(), static_cast<size_t>(67));
  CHECK_EQ(p[0], 9000u);
  CHECK_EQ(p[1], 4500u);
  CHECK_EQ(p[2], 562u);
  CHECK_EQ(p[3], 562u);   // bit 0 of 0x04 is 0
  CHECK_EQ(p[7], 1687u);  // bit 2 of 0x04 is 1
  CHECK_EQ(p[66], 562u);
}

TEST("ir: NEC encode then decode, standard, extended and nec32") {
  for (uint16_t addr : {0x00, 0x04, 0x7F, 0xFF, 0x0100, 0x1234, 0xFFFF}) {
    for (uint8_t cmd : {0x00, 0x08, 0x5A, 0xFF}) {
      const auto d = ir::nec_decode(ir::nec_encode(addr, cmd, 0));
      CHECK(d.kind == ir::NecKind::Frame);
      CHECK_EQ(d.consumed, static_cast<size_t>(67));
      CHECK(d.frame.command_checked);
      CHECK_EQ(d.frame.command, cmd);
      // An extended address whose high byte is the low byte's complement is the standard address.
      const bool ext = addr > 0xFF && (addr >> 8) != static_cast<uint8_t>(~(addr & 0xFF));
      CHECK_EQ(d.frame.extended, ext);
      CHECK_EQ(d.frame.raw, ir::nec_raw(addr, cmd));
      if (addr <= 0xFF || ext) CHECK_EQ(d.frame.address, addr);
    }
  }
  // A frame whose fourth byte is not ~command: nec32, raw kept.
  const uint32_t odd = 0x12345678u;
  const auto d = ir::nec_decode(ir::nec_encode_raw(odd, 0));
  CHECK(d.kind == ir::NecKind::Frame);
  CHECK(!d.frame.command_checked);
  CHECK_EQ(d.frame.raw, odd);
}

TEST("ir: NEC repeat frames keep the 108 ms period") {
  const auto p = ir::nec_encode(0x10, 0x20, 2);
  CHECK_EQ(p.size(), static_cast<size_t>(67 + 2 * 4));
  uint64_t t = 0;
  for (size_t i = 0; i < 68; ++i) t += p[i];
  CHECK_EQ(t, static_cast<uint64_t>(108000));  // the first repeat starts 108 ms after the frame
  uint64_t t2 = 0;
  for (size_t i = 68; i < 72; ++i) t2 += p[i];
  CHECK_EQ(t2, static_cast<uint64_t>(108000));
  const auto rep = ir::nec_decode(p.data() + 68, p.size() - 68);
  CHECK(rep.kind == ir::NecKind::Repeat);
  CHECK_EQ(rep.consumed, static_cast<size_t>(3));
  CHECK_EQ(ir::nec_encode(1, 1, 99).size(), static_cast<size_t>(67 + 5 * 4));  // clamped to 5
  const auto bursts = ir::split_bursts(p);
  CHECK_EQ(bursts.size(), static_cast<size_t>(3));
  if (bursts.size() == 3) {
    CHECK_EQ(bursts[0].pulses.size(), static_cast<size_t>(67));
    CHECK_EQ(bursts[1].pulses.size(), static_cast<size_t>(3));
    CHECK_EQ(bursts[0].gap_after_us, p[67]);
    CHECK_EQ(bursts[2].gap_after_us, 0u);
  }
}

TEST("ir: NEC decoder tolerates receiver timing and refuses broken frames") {
  const auto good = ir::nec_encode(0x04, 0x08, 0);
  CHECK(ir::nec_decode(distort(good, 180, -180)).kind == ir::NecKind::Frame);
  CHECK(ir::nec_decode(distort(good, -150, 150)).kind == ir::NecKind::Frame);
  auto bad_header = good;
  bad_header[0] = 6000;
  CHECK(ir::nec_decode(bad_header).kind == ir::NecKind::None);
  auto bad_space = good;
  bad_space[1] = 3000;
  CHECK(ir::nec_decode(bad_space).kind == ir::NecKind::None);
  auto ambiguous = good;
  ambiguous[9] = 1050;  // between a 0 and a 1
  CHECK(ir::nec_decode(ambiguous).kind == ir::NecKind::None);
  auto long_mark = good;
  long_mark[20] = 1500;
  CHECK(ir::nec_decode(long_mark).kind == ir::NecKind::None);
  std::vector<uint32_t> truncated(good.begin(), good.begin() + 40);
  CHECK(ir::nec_decode(truncated).kind == ir::NecKind::None);
  std::vector<uint32_t> no_stop(good.begin(), good.begin() + 66);
  CHECK(ir::nec_decode(no_stop).kind == ir::NecKind::None);
  auto bad_stop = good;
  bad_stop[66] = 5000;
  CHECK(ir::nec_decode(bad_stop).kind == ir::NecKind::None);
  CHECK(ir::nec_decode(std::vector<uint32_t>{}).kind == ir::NecKind::None);
  CHECK(ir::nec_decode(std::vector<uint32_t>{9000, 2250}).kind == ir::NecKind::None);
}

TEST("ir: raw sequences are checked and limited") {
  std::string e;
  CHECK(ir::validate_pulses({9000, 4500, 560}, e));
  CHECK(!ir::validate_pulses({}, e));
  CHECK(!ir::validate_pulses({9000, 4500}, e));  // even
  CHECK(!ir::validate_pulses({9000, 0, 560}, e));
  CHECK(!ir::validate_pulses({250000}, e));
  CHECK(!ir::validate_pulses(std::vector<uint32_t>(513, 100), e));
  std::vector<uint32_t> long_total;
  for (int i = 0; i < 11; ++i) long_total.push_back(100000);  // 1.1 s
  CHECK(!ir::validate_pulses(long_total, e));
  // 600 ms of signal without a pause the sender could split at.
  CHECK(!ir::validate_pulses({200000, 100, 200000, 100, 200000}, e));
  CHECK(ir::validate_pulses({200000, 30000, 200000, 30000, 200000}, e));
  CHECK(ir::validate_pulses(ir::nec_encode(0x04, 0x08, 5), e));
}

TEST("ir: MODE2 values become pulse sequences") {
  ir::Mode2Collector c(120000);
  CHECK(!c.feed(LIRC_SPACE(400000)));  // idle before the burst: dropped
  CHECK(!c.feed(LIRC_PULSE(9000)));
  CHECK(!c.feed(LIRC_SPACE(4000)));
  CHECK(!c.feed(LIRC_SPACE(500)));  // split space: merged
  CHECK(!c.feed(LIRC_PULSE(560)));
  CHECK(!c.feed(LIRC_SPACE(600)));
  CHECK(c.feed(LIRC_TIMEOUT(125000)));
  auto p = c.take();
  CHECK(p == (std::vector<uint32_t>{9000, 4500, 560}));
  CHECK(!c.has_data());

  CHECK(!c.feed(LIRC_PULSE(560)));
  CHECK(!c.feed(LIRC_SPACE(1690)));
  CHECK(!c.feed(LIRC_PULSE(560)));
  CHECK(c.feed(LIRC_SPACE(130000)));  // a long space ends it
  CHECK(c.take() == (std::vector<uint32_t>{560, 1690, 560}));

  CHECK(!c.feed(LIRC_PULSE(560)));
  CHECK(!c.feed(LIRC_OVERFLOW(0)));  // lost edges: dropped
  CHECK(!c.has_data());
  CHECK(!c.feed(LIRC_PULSE(700)));
  CHECK(c.finish());
  CHECK(c.take() == (std::vector<uint32_t>{700}));

  // Limits: a burst longer than kMaxPulses is cut back to a complete mark.
  for (size_t i = 0; i < ir::kMaxPulses + 40; ++i) c.feed(i % 2 == 0 ? LIRC_PULSE(300) : LIRC_SPACE(300));
  CHECK(c.feed(LIRC_TIMEOUT(0)));
  const auto cut = c.take();
  CHECK(cut.size() <= ir::kMaxPulses);
  CHECK(cut.size() % 2 == 1);
}

TEST("ir: lirc devices are found through /sys/class/rc") {
  const std::string root = fakefs::fresh_root("lirc");
  fakefs::put(root, "sys/class/rc/rc0/uevent", "NAME=rc-cec\nDRV_NAME=vc4-hdmi\n");
  fakefs::put(root, "sys/class/rc/rc1/uevent", "NAME=rc-empty\nDRV_NAME=gpio-ir-tx\nDEV_NAME=gpio_ir_tx\n");
  fakefs::put(root, "sys/class/rc/rc1/lirc0/dev", "252:0\n");
  fakefs::put(root, "sys/class/rc/rc2/uevent", "NAME=rc-rc6-mce\nDRV_NAME=gpio_ir_recv\nDEV_NAME=gpio_ir_recv\n");
  fakefs::put(root, "sys/class/rc/rc2/lirc1/dev", "252:1\n");
  CHECK_EQ(cz::periph::find_lirc_device(root, "gpio-ir-tx"), root + "/dev/lirc0");
  CHECK_EQ(cz::periph::find_lirc_device(root, "gpio_ir_recv"), root + "/dev/lirc1");
  CHECK_EQ(cz::periph::find_lirc_device(root, "nope"), std::string());
  cz::periph::LircConfig c;
  c.root = root;
  cz::periph::LinuxLircIo io(c);
  CHECK(io.can_send());
  CHECK(io.can_receive());
  std::string e;
  CHECK(!io.send({9000, 4500, 560}, 38000, 33, e));  // the node does not exist here
  CHECK(!e.empty());
  cz::periph::LircConfig none;
  none.root = fakefs::fresh_root("lirc_none");
  cz::periph::LinuxLircIo nothing(none);
  CHECK(!nothing.can_send());
  CHECK(!nothing.can_receive());
}

TEST("ir: ir.send checks its arguments and transmits") {
  FakeLircIo io;
  IrService svc(io);
  hg::Action a = svc.make_send_action();
  CHECK_EQ(a.name, std::string("ir.send"));
  CHECK(a.params.is_object() && a.params["properties"]["pulses"].is_object());
  CHECK(!a.description.empty());

  Value result;
  std::string err;
  CHECK(a.handler(parse(R"({"protocol":"nec","address":4,"command":8})"), result, err));
  CHECK(result["sent"].as_bool());
  CHECK_EQ(result["duration_ms"].as_int(), 69);  // 68.03 ms: 16 ones and 16 zeros, rounded up
  auto sent = io.sent();
  CHECK_EQ(sent.size(), static_cast<size_t>(1));
  if (!sent.empty()) {
    CHECK_EQ(sent[0].carrier_hz, 38000u);
    CHECK(ir::nec_decode(sent[0].pulses).frame.raw == ir::nec_raw(4, 8));
  }

  result = Value();
  CHECK(a.handler(parse(R"({"protocol":"nec","address":4660,"command":86,"repeats":2})"), result, err));
  CHECK(result["extended"].as_bool());
  CHECK_EQ(io.sent().size(), static_cast<size_t>(4));  // frame + 2 repeat frames, each its own write

  result = Value();
  CHECK(a.handler(parse(R"({"protocol":"nec32","code":305419896})"), result, err));
  CHECK_EQ(result["code"].as_int(), 305419896);

  result = Value();
  CHECK(a.handler(parse(R"({"pulses":[9000,4500,560,1690,560],"carrier_hz":36000})"), result, err));
  CHECK_EQ(result["pulses"].as_int(), 5);
  sent = io.sent();
  CHECK(!sent.empty() && sent.back().carrier_hz == 36000u);

  const size_t before = io.sent().size();
  const char* bad[] = {
      R"({})",
      R"({"protocol":"nec","address":4})",
      R"({"protocol":"nec","address":70000,"command":1})",
      R"({"protocol":"nec","address":4,"command":2.5})",
      R"({"protocol":"nec","address":4,"command":"8"})",
      R"({"protocol":"nec","address":4,"command":8,"repeats":6})",
      R"({"protocol":"rc5","address":4,"command":8})",
      R"({"protocol":"nec","address":4,"command":8,"pulses":[100]})",
      R"({"pulses":[9000,4500]})",
      R"({"pulses":[9000,"x",560]})",
      R"({"pulses":[9000,4500,0]})",
      R"({"pulses":"9000"})",
      R"({"pulses":[9000,4500,560],"carrier_hz":100000})",
      R"({"protocol":"nec32","code":-1})",
  };
  for (const char* b : bad) {
    std::string e;
    Value r;
    CHECK(!a.handler(parse(b), r, e));
    CHECK(!e.empty());
  }
  CHECK_EQ(io.sent().size(), before);  // nothing went out

  FakeLircIo no_tx;
  no_tx.tx = false;
  IrService svc2(no_tx);
  std::string e2;
  Value r2;
  CHECK(!svc2.handle_send(parse(R"({"protocol":"nec","address":4,"command":8})"), r2, e2));
  CHECK(e2.find("transmitter") != std::string::npos);
}

TEST("ir: ir.learn answers at once and reports the code later") {
  FakeLircIo io;
  IrService svc(io);
  LearnBox box;
  svc.set_on_learned([&](const LearnResult& r) { box.set(r); });
  hg::Action a = svc.make_learn_action();
  CHECK_EQ(a.name, std::string("ir.learn"));
  Value result;
  std::string err;
  const auto t0 = std::chrono::steady_clock::now();
  CHECK(a.handler(parse(R"({"seconds":3})"), result, err));
  const auto took = std::chrono::steady_clock::now() - t0;
  CHECK(took < std::chrono::milliseconds(50));
  CHECK(result["listening"].as_bool());
  CHECK_EQ(result["until_s"].as_int(), 3);
  CHECK(svc.learning());

  io.inject({560, 300, 560});  // noise: too short to count
  io.inject(distort(ir::nec_encode(0x1234, 0x56, 1), 120, -120));
  CHECK(fakefs::wait_for([&] { return box.count() >= 1; }, 2000));
  const LearnResult r = box.get();
  CHECK(r.received);
  CHECK(r.code.has_value());
  if (r.code) {
    CHECK_EQ(r.code->protocol, std::string("nec"));
    CHECK_EQ(r.code->address, static_cast<uint16_t>(0x1234));
    CHECK_EQ(r.code->command, static_cast<uint8_t>(0x56));
    CHECK(r.code->extended);
  }
  CHECK_EQ(r.repeat_frames, 1);
  CHECK_EQ(r.pulses.size(), static_cast<size_t>(67 + 4));
  CHECK(!svc.learning());

  const Value payload = r.to_json();
  CHECK(payload["received"].as_bool());
  CHECK_EQ(payload["protocol"].as_string(), std::string("nec"));
  CHECK_EQ(payload["address"].as_int(), 0x1234);
  CHECK_EQ(payload["command"].as_int(), 0x56);
  CHECK_EQ(payload["pulses"].size(), static_cast<size_t>(71));
  // What was learned can be sent back as reported.
  Value resend = Value::object();
  resend.set("pulses", payload["pulses"]);
  Value sr;
  std::string se;
  CHECK(svc.make_send_action().handler(resend, sr, se));
  CHECK(fakefs::wait_for([&] { return !io.is_open(); }, 1000));  // the receiver closes after learning
}

TEST("ir: ir.learn times out with an error and refuses bad arguments") {
  FakeLircIo io;
  IrService svc(io);
  LearnBox box;
  svc.set_on_learned([&](const LearnResult& r) { box.set(r); });
  Value result;
  std::string err;
  CHECK(!svc.handle_learn(parse(R"({"seconds":16})"), result, err));
  CHECK(!svc.handle_learn(parse(R"({"seconds":0})"), result, err));
  CHECK(!svc.handle_learn(parse(R"({"seconds":1.5})"), result, err));
  CHECK(svc.handle_learn(parse(R"({"seconds":1})"), result, err));
  CHECK(fakefs::wait_for([&] { return box.count() >= 1; }, 2500));
  const LearnResult r = box.get();
  CHECK(!r.received);
  CHECK(!r.error.empty());
  CHECK(!r.to_json()["received"].as_bool());
  CHECK(r.to_json()["error"].is_string());

  // A non-NEC signal is learned as raw pulses only.
  CHECK(svc.handle_learn(Value::object(), result, err));
  CHECK_EQ(result["until_s"].as_int(), 10);
  io.inject({2400, 600, 1200, 600, 600, 600, 1200, 600, 600});  // a Sony-like burst
  CHECK(fakefs::wait_for([&] { return box.count() >= 2; }, 2000));
  const LearnResult raw = box.get();
  CHECK(raw.received);
  CHECK(!raw.code.has_value());
  CHECK_EQ(raw.pulses.size(), static_cast<size_t>(9));
  CHECK(!raw.to_json().has("protocol"));

  FakeLircIo failing;
  failing.fail_open = true;
  IrService svc2(failing);
  LearnBox box2;
  svc2.set_on_learned([&](const LearnResult& lr) { box2.set(lr); });
  CHECK(svc2.handle_learn(Value::object(), result, err));
  CHECK(fakefs::wait_for([&] { return box2.count() >= 1; }, 1000));
  CHECK(!box2.get().received);

  FakeLircIo no_rx;
  no_rx.rx = false;
  IrService svc3(no_rx);
  std::string e3;
  CHECK(!svc3.handle_learn(Value::object(), result, e3));
  CHECK(e3.find("receiver") != std::string::npos);
}

TEST("ir: passive receiving reports decoded codes, rate limited") {
  FakeLircIo io;
  IrServiceConfig c;
  c.passive_min_interval_ms = 0;
  c.passive_same_code_ms = 10000;
  IrService svc(io, c);
  std::mutex mu;
  std::vector<IrCode> codes;
  svc.set_on_code([&](const IrCode& code) {
    std::lock_guard<std::mutex> lock(mu);
    codes.push_back(code);
  });
  svc.set_passive(true);
  CHECK(fakefs::wait_for([&] { return io.is_open(); }, 1000));
  io.inject(ir::nec_encode(0x04, 0x08, 0));
  io.inject(ir::nec_encode(0x04, 0x08, 0));  // the same code again at once: dropped
  io.inject(ir::nec_encode(0x04, 0x09, 0));
  io.inject({560, 300, 560, 300, 560});  // not NEC: no callback
  CHECK(fakefs::wait_for(
      [&] {
        std::lock_guard<std::mutex> lock(mu);
        return codes.size() >= 2;
      },
      2000));
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  {
    std::lock_guard<std::mutex> lock(mu);
    CHECK_EQ(codes.size(), static_cast<size_t>(2));
    if (codes.size() == 2) {
      CHECK_EQ(codes[0].command, static_cast<uint8_t>(0x08));
      CHECK_EQ(codes[1].command, static_cast<uint8_t>(0x09));
      CHECK_EQ(codes[1].to_json()["protocol"].as_string(), std::string("nec"));
    }
  }
  svc.set_passive(false);
  CHECK(fakefs::wait_for([&] { return !io.is_open(); }, 1000));
  svc.stop();
}
