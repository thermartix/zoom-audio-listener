#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

struct AudioLevelSnapshot {
  std::uint64_t frames;
  std::uint64_t bytes;
  double rms;
};

// Thread-safe, allocation-free statistics for signed 16-bit PCM callbacks.
class AudioLevelMeter {
 public:
  void Consume(const char* data, std::size_t byte_count) noexcept;
  [[nodiscard]] AudioLevelSnapshot Snapshot() const noexcept;

 private:
  std::atomic<std::uint64_t> frames_{0};
  std::atomic<std::uint64_t> bytes_{0};
  std::atomic<double> last_rms_{0.0};
};
