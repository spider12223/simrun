#include "helpers.hpp"

#include "core/rng.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

TEST_SUITE_BEGIN("beat");

static json beat(const std::string& body) { return results("module = 'beat'\n" + body); }

static std::string clicks(double bpm, const std::string& more = "") {
  return "[click_track]\nbpm = " + std::to_string(bpm) + "\nduration_s = 20\n" + more;
}

TEST_CASE("generated click tracks: the BPM is right within 0.1% from 60 to 200") {
  for (const double bpm : {60.0, 72.5, 90.0, 100.0, 120.0, 128.0, 140.0, 150.0, 174.0, 185.0, 200.0}) {
    CAPTURE(bpm);
    json r = beat(clicks(bpm));
    CHECK(r["bpm"].get<double>() == doctest::Approx(bpm).epsilon(0.001));
    CHECK(r["confidence"].get<double>() > 0.8);
  }
}

TEST_CASE("beat times match the clicks one by one") {
  TempDir dir;
  simrun::Options options;
  options.trace_file = (dir.path / "trace.jsonl").string();
  json r = results("module = 'beat'\n" + clicks(120, "offset_s = 0.3\n"), options);
  CHECK(r["first_beat_s"].get<double>() == doctest::Approx(0.3).epsilon(0.03));
  CHECK(r["beats"] == 40);  // 0.3, 0.8, ... 19.8
  // The trace file has every beat time.
  std::ifstream trace(options.trace_file);
  std::string line;
  int beats = 0;
  while (std::getline(trace, line)) {
    const json entry = json::parse(line);
    if (!entry.contains("beat_s")) continue;
    CHECK(entry["beat_s"].get<double>() == doctest::Approx(0.3 + 0.5 * beats).epsilon(0.01));
    ++beats;
  }
  CHECK(beats == 40);
}

TEST_CASE("beat times are right within 3 ms at every offset") {
  for (const double offset : {0.0, 0.1, 0.123, 0.2505, 0.4}) {
    CAPTURE(offset);
    json r = beat(clicks(100, "offset_s = " + std::to_string(offset) + "\n"));
    CHECK(std::abs(r["first_beat_s"].get<double>() - offset) < 0.003);
  }
}

TEST_CASE("clicks are found under noise") {
  json r = beat(clicks(133, "noise = 0.1\n"));
  CHECK(r["bpm"].get<double>() == doctest::Approx(133).epsilon(0.002));
}

TEST_CASE("weak clicks between strong ones: the answer comes with a half/double tempo warning") {
  // Every second click is much quieter: 80 and 160 are both reasonable.
  auto reply = run("module = 'beat'\n" + clicks(160, "accent_every = 2\naccent = 6\n"));
  const double bpm = reply.body["results"]["bpm"];
  CHECK((std::abs(bpm - 160) < 0.5 || std::abs(bpm - 80) < 0.5));
  CHECK(has(reply.body["warnings"].dump(), "half or double"));
}

TEST_CASE("an even click track gives no half/double warning") {
  CHECK_FALSE(has(run("module = 'beat'\n" + clicks(120)).body["warnings"].dump(), "half or double"));
}

TEST_CASE("the BPM range settles which tempo is meant") {
  const std::string track = clicks(160, "accent_every = 2\naccent = 6\n");
  CHECK(beat("bpm_min = 100\n" + track)["bpm"].get<double>() == doctest::Approx(160).epsilon(0.002));
  CHECK(beat("bpm_max = 100\n" + track)["bpm"].get<double>() == doctest::Approx(80).epsilon(0.002));
}

TEST_CASE("sound without a beat has low confidence and a warning") {
  auto reply = run("module = 'beat'\n[click_track]\nbpm = 120\nduration_s = 20\nclick_volume = 0\nnoise = 0.3\n");
  CHECK(reply.body["results"]["confidence"].get<double>() < 0.4);
  CHECK(has(reply.body["warnings"].dump(), "confidence"));
}

TEST_CASE("silence does not crash and finds nothing") {
  auto reply = run("module = 'beat'\n[click_track]\nbpm = 120\nduration_s = 5\nclick_volume = 0\n");
  CHECK(reply.code == 0);
  CHECK(reply.body["results"]["bpm"].is_null());
  CHECK(reply.body["results"]["confidence"] == 0);
}

// --- WAV files ---------------------------------------------------------------

template <class T>
static void put(std::string& out, T value) {
  char bytes[sizeof(T)];
  std::memcpy(bytes, &value, sizeof(T));
  out.append(bytes, sizeof(T));
}

// 10 s of 100 BPM clicks in the asked format. bits = -32 means 32-bit float.
static std::string wav(int rate, int channels, int bits, bool extensible = false, bool extra_chunk = false) {
  const int bytes = std::abs(bits) / 8;
  std::string data;
  for (int i = 0; i < rate * 10; ++i) {
    const double since_click = std::fmod(i / double(rate), 0.6);
    const double x = since_click < 0.03 ? 0.7 * std::sin(since_click * 2 * 3.14159265 * 1500) * std::exp(-since_click * 150) : 0;
    for (int c = 0; c < channels; ++c) {
      if (bits == -32) put(data, static_cast<float>(x));
      else if (bits == 8) data += static_cast<char>(static_cast<unsigned char>(std::lround(128 + x * 127)));
      else {
        const auto v = static_cast<std::int32_t>(std::lround(x * (std::pow(2.0, bits - 1) - 1)));
        for (int b = 0; b < bytes; ++b) data += static_cast<char>((v >> (8 * b)) & 0xFF);
      }
    }
  }
  std::string fmt;
  put<std::uint16_t>(fmt, extensible ? 0xFFFE : bits < 0 ? 3 : 1);
  put<std::uint16_t>(fmt, static_cast<std::uint16_t>(channels));
  put<std::uint32_t>(fmt, static_cast<std::uint32_t>(rate));
  put<std::uint32_t>(fmt, static_cast<std::uint32_t>(rate * channels * bytes));
  put<std::uint16_t>(fmt, static_cast<std::uint16_t>(channels * bytes));
  put<std::uint16_t>(fmt, static_cast<std::uint16_t>(std::abs(bits)));
  if (extensible) {
    put<std::uint16_t>(fmt, 22);
    put<std::uint16_t>(fmt, static_cast<std::uint16_t>(std::abs(bits)));
    put<std::uint32_t>(fmt, 3);
    put<std::uint16_t>(fmt, bits < 0 ? 3 : 1);
    fmt += std::string("\x00\x00\x00\x00\x10\x00\x80\x00\x00\xaa\x00\x38\x9b\x71", 14);
  }
  std::string body = "WAVEfmt ";
  put<std::uint32_t>(body, static_cast<std::uint32_t>(fmt.size()));
  body += fmt;
  if (extra_chunk) {
    body += "LIST";
    put<std::uint32_t>(body, 5);
    body += std::string("abcde\0", 6);  // odd length: one byte of padding
  }
  body += "data";
  put<std::uint32_t>(body, static_cast<std::uint32_t>(data.size()));
  body += data;
  std::string out = "RIFF";
  put<std::uint32_t>(out, static_cast<std::uint32_t>(body.size()));
  return out + body;
}

static simrun::Reply analyse(const std::string& bytes, const std::string& more = "") {
  TempDir dir;
  dir.write("song.wav", bytes);
  simrun::Options options;
  options.command = "run";
  return simrun::execute(options, "module = 'beat'\nfile = 'song.wav'\n" + more, dir.path);
}

// Kick on 1 and 3, snare on 2 and 4, hi-hats on every half beat, and a chord that changes every bar.
static std::string drum_loop(double bpm) {
  const int rate = 22050;
  simrun::Rng rng(7, 0);
  std::string data;
  for (int i = 0; i < rate * 30; ++i) {
    const double t = i / double(rate), beat = 60 / bpm, tau = 2 * 3.14159265358979;
    const double kick = std::fmod(t, 2 * beat), snare = t >= beat ? std::fmod(t - beat, 2 * beat) : 9, hat = std::fmod(t, beat / 2);
    const int bar = static_cast<int>(t / (4 * beat));
    const double root = 110 * std::pow(2.0, (bar * 5 % 7) / 12.0);
    double x = 0.6 * std::sin(tau * (50 * kick + 4 * (1 - std::exp(-kick * 30)))) * std::exp(-kick * 12);
    x += 0.35 * rng.uniform(-1, 1) * std::exp(-snare * 18) + 0.12 * rng.uniform(-1, 1) * std::exp(-hat * 60);
    for (const double interval : {1.0, 1.25, 1.5}) x += 0.05 * std::sin(tau * root * interval * t);
    put(data, static_cast<std::int16_t>(std::lround(std::clamp(x, -1.0, 1.0) * 32000)));
  }
  std::string out = "RIFF";
  put<std::uint32_t>(out, static_cast<std::uint32_t>(data.size() + 36));
  out += "WAVEfmt ";
  put<std::uint32_t>(out, 16);
  put<std::uint16_t>(out, 1);
  put<std::uint16_t>(out, 1);
  put<std::uint32_t>(out, rate);
  put<std::uint32_t>(out, rate * 2);
  put<std::uint16_t>(out, 2);
  put<std::uint16_t>(out, 16);
  out += "data";
  put<std::uint32_t>(out, static_cast<std::uint32_t>(data.size()));
  return out + data;
}

TEST_CASE("a drum loop with off-beat hi-hats and chords: right tempo, or half/double with a warning") {
  int exact = 0;
  const std::vector<double> tempos{75, 90, 105, 120, 128, 140, 155, 174};
  for (const double bpm : tempos) {
    CAPTURE(bpm);
    auto reply = analyse(drum_loop(bpm));
    INFO(reply.body.dump());
    const double ratio = reply.body["results"]["bpm"].get<double>() / bpm;
    if (std::abs(ratio - 1) < 0.002) ++exact;
    else CHECK(((std::abs(ratio - 2) < 0.004 || std::abs(ratio - 0.5) < 0.001) && has(reply.body["warnings"].dump(), "half or double")));
  }
  CHECK(exact >= 7);
}

TEST_CASE("all common WAV formats are read") {
  for (const auto& bytes : {wav(44100, 2, 16), wav(48000, 1, 24), wav(22050, 1, 8), wav(44100, 1, 32), wav(44100, 2, -32), wav(96000, 2, 24, true),
                            wav(44100, 2, 16, false, true), wav(8000, 1, 16)}) {
    auto reply = analyse(bytes);
    INFO(reply.body.dump());
    REQUIRE(reply.code == 0);
    CHECK(reply.body["results"]["bpm"].get<double>() == doctest::Approx(100).epsilon(0.002));
    CHECK(reply.body["results"]["duration_s"] == 10);
    CHECK(reply.body["results"]["first_beats_s"][1].get<double>() == doctest::Approx(0.6).epsilon(0.004));  // at every sample rate
  }
}

TEST_CASE("broken or unsupported files are refused with exit code 1, never a crash") {
  const std::string good = wav(8000, 1, 16);
  CHECK(has(analyse("ID3 this is an mp3").body["errors"][0]["problem"], "not a WAV"));
  for (const std::size_t size : {0u, 3u, 11u, 12u, 20u, 30u, 43u, 44u}) CHECK(analyse(good.substr(0, size)).code == 1);
  CHECK(analyse(good.substr(0, good.size() / 2)).code == 0);  // cut off in the middle of the sound: use what is there
  simrun::Rng rng(1, 0);
  for (int i = 0; i < 300; ++i) {  // random damage in the header must never crash
    std::string bad = good.substr(0, 4000);
    for (int k = 0; k < 4; ++k) bad[static_cast<std::size_t>(rng.between(0, 47))] = static_cast<char>(rng.between(0, 255));
    const int code = analyse(bad).code;
    CHECK((code == 0 || code == 1));
  }
}

TEST_CASE("wrong beat scenarios get clear errors") {
  CHECK(first_error("module = 'beat'")["field"] == "file");
  CHECK(first_error("module = 'beat'\nfile = 'nope.wav'")["field"] == "file");
  CHECK(first_error("module = 'beat'\nbpm_min = 150\nbpm_max = 100\n" + clicks(120))["field"] == "bpm_min");
}

TEST_SUITE_END();
