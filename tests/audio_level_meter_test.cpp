#include "audio_level_meter.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

int main() {
  AudioLevelMeter meter;
  meter.Consume(nullptr, 0);
  assert(meter.Snapshot().frames == 0);

  const std::vector<std::int16_t> samples = {16384, -16384, 16384, -16384};
  std::vector<char> bytes(samples.size() * sizeof(std::int16_t));
  std::memcpy(bytes.data(), samples.data(), bytes.size());
  meter.Consume(bytes.data(), bytes.size());

  const auto snapshot = meter.Snapshot();
  assert(snapshot.frames == 1);
  assert(snapshot.bytes == bytes.size());
  assert(std::abs(snapshot.rms - 0.5) < 0.0001);
  return 0;
}
