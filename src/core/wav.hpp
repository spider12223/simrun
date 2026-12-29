#pragma once
#include <string>
#include <vector>

namespace simrun {

struct Sound {
  double rate = 0;             // samples per second
  std::vector<float> samples;  // mixed down to one channel, about -1 to 1
};

// Reads PCM (8, 16, 24, 32 bit) and float (32, 64 bit) WAV files. Throws ScenarioError for `field`.
Sound read_wav(const std::string& bytes, const std::string& field);

}  // namespace simrun
