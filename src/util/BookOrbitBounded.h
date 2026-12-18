#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <utility>

// Fallible, bounded arrays for the BookOrbit library's per-book state on the no-PSRAM X3.
//
// The firmware builds without exceptions, so a std::vector that cannot grow aborts the device. These
// arrays allocate with new (std::nothrow), report failure to the caller instead, never grow past the
// capacity the caller asks for, and can drop their buffer when it is idle (release()).
namespace BookOrbitBounded {

template <typename T>
class Array {
 public:
  Array() = default;
  Array(const Array&) = delete;
  Array& operator=(const Array&) = delete;
  Array(Array&&) noexcept = default;
  Array& operator=(Array&&) noexcept = default;

  size_t size() const { return size_; }
  size_t capacity() const { return cap_; }
  bool empty() const { return size_ == 0; }
  T& operator[](const size_t i) { return data_[i]; }
  const T& operator[](const size_t i) const { return data_[i]; }
  T* data() { return data_.get(); }
  const T* begin() const { return data_.get(); }
  const T* end() const { return data_.get() + size_; }
  T* begin() { return data_.get(); }
  T* end() { return data_.get() + size_; }

  // Frees the buffer.
  void release() {
    data_.reset();
    size_ = cap_ = 0;
  }
  void clear() { size_ = 0; }
  // Grows the buffer to exactly `cap` elements, keeping the contents. False (unchanged) on OOM.
  bool reserve(const size_t cap) {
    if (cap <= cap_) return true;
    std::unique_ptr<T[]> next(new (std::nothrow) T[cap]);
    if (!next) return false;
    for (size_t i = 0; i < size_; ++i) next[i] = std::move(data_[i]);
    data_ = std::move(next);
    cap_ = cap;
    return true;
  }
  // Appends, growing by doubling but never past `limit` elements. False when full or on OOM.
  bool push(const T& value, const size_t limit) {
    if (size_ >= limit) return false;
    if (size_ == cap_) {
      size_t next = cap_ ? cap_ * 2 : 16;
      if (next > limit) next = limit;
      if (!reserve(next)) return false;
    }
    data_[size_++] = value;
    return true;
  }
  // Exactly `n` elements, all `value`. False (and empty) on OOM.
  bool assign(const size_t n, const T& value) {
    release();
    if (n == 0) return true;
    if (!reserve(n)) return false;
    for (size_t i = 0; i < n; ++i) data_[i] = value;
    size_ = n;
    return true;
  }
  void truncate(const size_t n) {
    if (n < size_) size_ = n;
  }

 private:
  std::unique_ptr<T[]> data_;
  size_t size_ = 0;
  size_t cap_ = 0;
};

// Record ordinals in a display order (at most 4,096 books: 8 KiB).
using OrdinalList = Array<uint16_t>;

}  // namespace BookOrbitBounded
