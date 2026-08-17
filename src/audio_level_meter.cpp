#include "audio_level_meter.h"

#include <cmath>
#include <cstring>

void AudioLevelMeter::Consume(const char* data, std::size_t byte_count) noexcept {
  if (data == nullptr || byte_count < sizeof(std::int16_t)) {
    return;
  }

  const std::size_t sample_count = byte_count / sizeof(std::int16_t);
  long double sum_squares = 0.0;
  for (std::size_t index = 0; index < sample_count; ++index) {
    std::int16_t sample = 0;
    std::memcpy(&sample, data + index * sizeof(sample), sizeof(sample));
    const long double normalized = static_cast<long double>(sample) / 32768.0L;
    sum_squares += normalized * normalized;
  }

  last_rms_.store(
      static_cast<double>(std::sqrt(sum_squares / sample_count)),
      std::memory_order_relaxed);
  bytes_.fetch_add(byte_count, std::memory_order_relaxed);
  frames_.fetch_add(1, std::memory_order_relaxed);
}

AudioLevelSnapshot AudioLevelMeter::Snapshot() const noexcept {
  return {
      frames_.load(std::memory_order_relaxed),
      bytes_.load(std::memory_order_relaxed),
      last_rms_.load(std::memory_order_relaxed),
  };
}
