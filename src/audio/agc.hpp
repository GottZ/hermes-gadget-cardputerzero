// Automatic gain for the microphone: the CardputerZero's capture path is set
// low by its image (ES8389 PGA 24 dB, ALC off; a voice from the device's own
// speaker arrives near -70 dBFS) and the store's own Recorder app makes up for
// it in software too. This brings speech to about -20 dBFS RMS without
// clipping:
//  - the first `start_mute_ms` of every recording are muted, then faded in
//    (the codec's capture stream opens with a click of about -5 dBFS);
//  - the gain follows 10 ms blocks of speech (blocks well above the tracked
//    noise floor) towards `target_dbfs`: quickly down, slowly up, within
//    [min_gain_db, max_gain_db]; silence leaves the gain where it is;
//  - a block whose peak would pass `limit_dbfs` gets its gain cut to fit, so
//    nothing clips;
//  - the gain carries over to the next recording, so a second sentence starts
//    at the level the first one found.
#pragma once

#include <cstddef>
#include <cstdint>

namespace cz::audio {

struct AgcConfig {
  float target_dbfs = -20.0f;
  float max_gain_db = 50.0f;
  float min_gain_db = -20.0f;
  float initial_gain_db = 40.0f;
  float attack_db_per_s = 80.0f;   // how fast a loud voice brings the gain down
  float release_db_per_s = 15.0f;  // how fast a quiet voice brings it up
  float gate_db = 9.0f;            // a block counts as speech this far over the noise floor
  float limit_dbfs = -1.0f;
  unsigned start_mute_ms = 160;
  unsigned fade_ms = 20;
  float fixed_gain = 1.0f;  // a manual factor before the AGC (the `mic_gain` setting)
  bool enabled = true;
};

class Agc {
 public:
  explicit Agc(AgcConfig cfg = {});
  // A new recording at this rate (keeps the gain the last one reached).
  void begin(uint32_t rate);
  void process(int16_t* samples, size_t count);
  float gain_db() const { return gain_db_; }
  float noise_dbfs() const { return noise_db_; }
  uint64_t clipped() const { return clipped_; }

 private:
  void block(int16_t* s, size_t n);
  AgcConfig cfg_;
  uint32_t rate_ = 16000;
  float gain_db_;
  float noise_db_ = -90.0f;
  uint64_t done_ = 0;  // samples of this recording so far
  uint64_t clipped_ = 0;
};

}  // namespace cz::audio
