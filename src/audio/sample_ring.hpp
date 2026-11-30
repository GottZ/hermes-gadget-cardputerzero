// SPDX-License-Identifier: MIT
// Fixed-storage ring of mono PCM16 samples. The storage is allocated once; the
// usable capacity can be lowered (per stream rate) but never grows past it.
// Not synchronized: the owner locks.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace cz::audio {

class SampleRing {
 public:
  explicit SampleRing(size_t storage) : buf_(storage), cap_(storage) {}

  // Empties the ring and sets its capacity, at most the storage size.
  void reset(size_t capacity) {
    cap_ = std::min(capacity, buf_.size());
    head_ = size_ = 0;
  }
  void clear() { head_ = size_ = 0; }

  size_t storage() const { return buf_.size(); }
  size_t capacity() const { return cap_; }
  size_t size() const { return size_; }
  size_t free() const { return cap_ - size_; }
  bool empty() const { return size_ == 0; }

  // Appends what fits; returns how many samples were taken.
  size_t push(const int16_t* in, size_t n) {
    n = std::min(n, free());
    size_t tail = (head_ + size_) % (cap_ ? cap_ : 1);
    for (size_t done = 0; done < n;) {
      const size_t run = std::min(n - done, cap_ - tail);
      std::copy(in + done, in + done + run, buf_.begin() + static_cast<std::ptrdiff_t>(tail));
      done += run;
      tail = (tail + run) % cap_;
    }
    size_ += n;
    return n;
  }

  // Removes up to n samples from the front into out; returns how many.
  size_t pop(int16_t* out, size_t n) {
    n = std::min(n, size_);
    for (size_t done = 0; done < n;) {
      const size_t run = std::min(n - done, cap_ - head_);
      std::copy(buf_.begin() + static_cast<std::ptrdiff_t>(head_),
                buf_.begin() + static_cast<std::ptrdiff_t>(head_ + run), out + done);
      done += run;
      head_ = (head_ + run) % cap_;
    }
    size_ -= n;
    if (size_ == 0) head_ = 0;
    return n;
  }

 private:
  std::vector<int16_t> buf_;
  size_t cap_ = 0, head_ = 0, size_ = 0;
};

}  // namespace cz::audio
