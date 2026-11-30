// Shared helpers of the peripheral layer: the log callback every driver takes,
// paths under a configurable root (tests point it at a fake sysfs/devfs tree in
// the build directory), small sysfs readers and the lookups that find a device
// by its name instead of its unstable number (IIO devices, evdev nodes).
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "hg/hal.hpp"

namespace cz::periph {

// Every driver logs through this; it may be called from driver threads, so the
// callee must be thread-safe (cz::LinuxSystem::log_from is). Empty: no logging.
using LogFn = std::function<void(hg::LogLevel, std::string)>;

// `root` + `rel`, with exactly one slash between them. `root` "/" or "" gives
// the absolute path itself.
std::string path_join(std::string_view root, std::string_view rel);

// The whole file, or nullopt when it cannot be opened or read. Sysfs attributes
// are small; reads stop at max_bytes.
std::optional<std::string> read_text(const std::string& path, size_t max_bytes = 64 * 1024);
// The first line without surrounding whitespace.
std::optional<std::string> read_line(const std::string& path);
std::optional<int64_t> read_int(const std::string& path);
std::optional<double> read_double(const std::string& path);
// Writes `text` (no trailing newline added). False on any failure.
bool write_text(const std::string& path, std::string_view text);

// Strict parsers: the whole string (surrounding whitespace allowed) must be the number.
std::optional<int64_t> parse_int(std::string_view s);
std::optional<double> parse_double(std::string_view s);
std::string_view trim(std::string_view s);

// Entry names in a directory (no "." or ".."), sorted; empty when it cannot be read.
std::vector<std::string> list_dir(const std::string& path);
bool is_executable(const std::string& path);

// The IIO device directory (…/sys/bus/iio/devices/iio:deviceN) whose `name`
// file reads `name`; empty when there is none. Device numbers change between
// boots, the name does not.
std::string find_iio_device(std::string_view root, std::string_view name);

// The evdev node (…/dev/input/eventN) whose device reports `name`, found through
// /sys/class/input/eventN/device/name; empty when there is none.
std::string find_input_device(std::string_view root, std::string_view name);

// Monotonic milliseconds (CLOCK_MONOTONIC).
uint64_t mono_ms();

}  // namespace cz::periph
