// SPDX-License-Identifier: MIT
// Shared types and sample helpers of the audio layer (no device I/O here).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "hg/hal.hpp"

namespace cz::audio {

// Called from the audio threads as well as the caller's: the port's logger must
// be thread-safe (or post to the app thread). Messages never carry audio content.
using LogFn = std::function<void(hg::LogLevel, std::string)>;
// Mono PCM16 blocks of the microphone, called on the capture thread. The caller
// hands them to the app thread (App::on_mic_samples must not run elsewhere).
using SamplesFn = std::function<void(std::vector<int16_t>)>;

// Amplitude factor for a volume percentage: (percent / 100)^3. A cubic curve
// spreads loudness evenly over the slider (50 % is -18 dB); it is the curve
// PulseAudio applies to its volumes and alsamixer to dB controls, so the
// software path, the ALSA mixer path and the Pulse path sound alike.
float volume_gain(uint8_t percent);

// A mixer value for a volume percentage, in 0.01 dB, on a control spanning
// [min_db100, max_db100]: the same cubic curve fitted to the range so 0 %
// reaches its minimum. A range of 24 dB or less is mapped linearly in dB (the
// cubic curve would leave most of it unused).
long volume_to_db100(uint8_t percent, long min_db100, long max_db100);

// Mono from `frames` interleaved frames of `channels` channels: `channel` < 0
// averages all channels, otherwise takes that one. Then `gain`, rounded and
// clamped to int16. With gain 1 and one picked channel the copy is exact.
void downmix(const int16_t* in, size_t frames, unsigned channels, int channel, float gain, int16_t* out);

// Scales samples in place, rounded and clamped. A gain of 1 leaves them untouched.
void apply_gain(int16_t* samples, size_t count, float gain);

// Mono to `channels` interleaved channels (the same sample on each).
void expand_mono(const int16_t* in, size_t frames, unsigned channels, int16_t* out);

}  // namespace cz::audio
