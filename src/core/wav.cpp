#include "core/wav.hpp"

#include "core/scenario.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>

namespace simrun {

Sound read_wav(const std::string& bytes, const std::string& field) {
  auto bad = [&](const std::string& why) {
    return ScenarioError(field, why, "a WAV file with 8, 16, 24 or 32 bit samples. Convert others with: ffmpeg -i song.mp3 song.wav");
  };
  // Little-endian number of 1 to 4 bytes. Callers check that it is inside the file.
  auto number = [&](std::size_t at, std::size_t size) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < size; ++i) value |= static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + i])) << (8 * i);
    return value;
  };
  if (bytes.size() < 12 || bytes.compare(0, 4, "RIFF") != 0 || bytes.compare(8, 4, "WAVE") != 0) throw bad("is not a WAV file");

  std::size_t format = 0, channels = 0, bits = 0, data = 0, data_size = 0;
  std::uint32_t rate = 0;
  for (std::size_t at = 12; at + 8 <= bytes.size();) {
    const std::string id = bytes.substr(at, 4);
    const std::size_t begin = at + 8, size = std::min<std::size_t>(number(at + 4, 4), bytes.size() - begin);
    if (id == "fmt " && size >= 16) {
      format = number(begin, 2);
      channels = number(begin + 2, 2);
      rate = number(begin + 4, 4);
      bits = number(begin + 14, 2);
      if (format == 0xFFFE && size >= 26) format = number(begin + 24, 2);  // "extensible": the real format comes later
    } else if (id == "data") {
      data = begin;
      data_size = size;
      break;
    }
    at = begin + size + size % 2;
  }
  const bool pcm = format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32), real = format == 3 && (bits == 32 || bits == 64);
  if (!pcm && !real) throw bad(std::format("has an unsupported sample format (type {}, {} bit)", format, bits));
  if (channels == 0 || channels > 64) throw bad(std::format("claims to have {} channels", channels));
  if (rate < 4000 || rate > 768000) throw bad(std::format("claims {} samples per second", rate));
  const std::size_t width = bits / 8, frames = data_size / (width * channels);
  if (frames == 0) throw bad("contains no sound");

  Sound sound{static_cast<double>(rate), std::vector<float>(frames)};
  for (std::size_t f = 0; f < frames; ++f) {
    double sum = 0;
    for (std::size_t c = 0; c < channels; ++c) {
      const std::size_t at = data + (f * channels + c) * width;
      double x = 0;
      if (real && bits == 32) {
        float v = 0;
        std::memcpy(&v, bytes.data() + at, 4);
        x = v;
      } else if (real) {
        std::memcpy(&x, bytes.data() + at, 8);
      } else if (bits == 8) {
        x = (static_cast<double>(number(at, 1)) - 128) / 128;
      } else {  // move the sign bit to the top, so 16, 24 and 32 bit work the same way
        x = static_cast<std::int32_t>(number(at, width) << (32 - bits)) / 2147483648.0;
      }
      sum += std::isfinite(x) ? std::clamp(x, -8.0, 8.0) : 0.0;
    }
    sound.samples[f] = static_cast<float>(sum / static_cast<double>(channels));
  }
  return sound;
}

}  // namespace simrun
