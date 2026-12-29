#include "core/module.hpp"
#include "core/parallel.hpp"
#include "core/rng.hpp"
#include "core/stats.hpp"
#include "core/wav.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <format>
#include <numbers>

namespace simrun {
namespace {

constexpr double kTau = 2 * std::numbers::pi;
constexpr double kFrameRate = 200;          // spectra per second
constexpr double kTempoSeconds = 600;       // the tempo is worked out from at most this much sound
constexpr std::size_t kBands = 32;

struct Onset {
  double time, strength;
};

// Fast Fourier transform, size must be a power of two.
class Fft {
 public:
  explicit Fft(std::size_t size) : size_(size), twiddles_(size / 2) {
    for (std::size_t i = 0; i < size / 2; ++i) twiddles_[i] = std::polar(1.0, -kTau * static_cast<double>(i) / static_cast<double>(size));
  }
  void run(std::vector<std::complex<double>>& x) const {
    for (std::size_t i = 1, j = 0; i < size_; ++i) {
      std::size_t bit = size_ / 2;
      for (; j & bit; bit /= 2) j ^= bit;
      j ^= bit;
      if (i < j) std::swap(x[i], x[j]);
    }
    for (std::size_t half = 1; half < size_; half *= 2)
      for (std::size_t start = 0; start < size_; start += 2 * half)
        for (std::size_t k = 0; k < half; ++k) {
          const std::complex<double> odd = x[start + k + half] * twiddles_[k * (size_ / (2 * half))];
          x[start + k + half] = x[start + k] - odd;
          x[start + k] += odd;
        }
  }

 private:
  std::size_t size_;
  std::vector<std::complex<double>> twiddles_;
};

// Spectral flux: how much louder each frequency band gets from one moment to the next, only counting
// increases. Notes and drums make sharp peaks. Finds the peaks that stand out from their surroundings.
std::vector<Onset> find_onsets(const Sound& sound, unsigned threads) {
  std::size_t window = 64;
  while (static_cast<double>(window) < 0.02 * sound.rate) window *= 2;
  const double hop = sound.rate / kFrameRate;
  const auto length = static_cast<std::int64_t>(sound.samples.size());
  // Starting one window early lets a note at the very beginning be seen as something new.
  const auto early = static_cast<std::int64_t>(std::ceil(static_cast<double>(window) / hop)) + 3;
  const auto frames = static_cast<std::int64_t>(static_cast<double>(length) / hop) + early;
  auto first_sample = [&](std::int64_t frame) { return std::llround(static_cast<double>(frame - early) * hop); };

  std::vector<double> shape(window);
  for (std::size_t i = 0; i < window; ++i) shape[i] = (0.5 - 0.5 * std::cos(kTau * static_cast<double>(i) / static_cast<double>(window))) * 4 / static_cast<double>(window);
  std::vector<std::size_t> band_of(window / 2);
  for (std::size_t bin = 1; bin < window / 2; ++bin) {
    const double hz = static_cast<double>(bin) * sound.rate / static_cast<double>(window);
    band_of[bin] = static_cast<std::size_t>(std::clamp(std::log(hz / 40) / std::log(16000.0 / 40) * kBands, 0.0, kBands - 1.0));
  }

  const Fft fft(window);
  std::vector<std::array<double, kBands>> loudness(static_cast<std::size_t>(frames));
  parallel_runs(frames, threads, [&] {
    return [&, x = std::vector<std::complex<double>>(window)](std::int64_t frame) mutable {
      const std::int64_t first = first_sample(frame);
      for (std::size_t i = 0; i < window; ++i) {
        const std::int64_t at = first + static_cast<std::int64_t>(i);
        x[i] = at >= 0 && at < length ? sound.samples[static_cast<std::size_t>(at)] * shape[i] : 0.0;
      }
      fft.run(x);
      auto& bands = loudness[static_cast<std::size_t>(frame)];
      bands.fill(0);
      for (std::size_t bin = 1; bin < window / 2; ++bin) bands[band_of[bin]] += std::norm(x[bin]);
      for (double& band : bands) band = std::sqrt(band);
    };
  });

  // The logarithm makes quiet notes visible next to loud ones; the plain rise is kept as the strength.
  const auto count = static_cast<std::size_t>(frames);
  std::vector<double> flux(count), rise(count);
  for (std::size_t i = 2; i < count; ++i)
    for (std::size_t b = 0; b < kBands; ++b) {
      const double now = loudness[i][b], before = loudness[i - 2][b];
      flux[i] += std::max(0.0, std::log1p(200 * now) - std::log1p(200 * before)) / kBands;
      rise[i] += std::max(0.0, now - before);
    }

  std::vector<double> sums(count + 1);
  for (std::size_t i = 0; i < count; ++i) sums[i + 1] = sums[i] + flux[i];
  const double loudest = *std::max_element(flux.begin(), flux.end());
  std::vector<Onset> onsets;
  if (loudest < 1e-3) return onsets;
  const std::size_t near = 6, around = 30;  // 30 ms and 150 ms
  for (std::size_t i = 1; i + 1 < count; ++i) {
    const std::size_t low = i > near ? i - near : 0, high = std::min(i + near + 1, count);
    if (*std::max_element(flux.begin() + static_cast<std::ptrdiff_t>(low), flux.begin() + static_cast<std::ptrdiff_t>(high)) > flux[i]) continue;
    const std::size_t from = i > around ? i - around : 0, to = std::min(i + around + 1, count);
    const double average = (sums[to] - sums[from]) / static_cast<double>(to - from);
    if (flux[i] < 1.5 * average + 0.08 * loudest) continue;
    // A parabola through the peak and its neighbours gives the time between two frames.
    const double a = flux[i - 1], b = flux[i], c = flux[i + 1], bend = a - 2 * b + c;
    const double shift = bend < 0 ? std::clamp(0.5 * (a - c) / bend, -0.5, 0.5) : 0.0;
    // The rise is steepest when the note is 60% into the window (measured with click tracks).
    const double time = (static_cast<double>(first_sample(static_cast<std::int64_t>(i))) + shift * hop + 0.6 * static_cast<double>(window)) / sound.rate;
    if (!onsets.empty() && time - onsets.back().time < 0.03) continue;
    onsets.push_back({std::max(time, 0.0), *std::max_element(rise.begin() + static_cast<std::ptrdiff_t>(low), rise.begin() + static_cast<std::ptrdiff_t>(high))});
  }
  return onsets;
}

// One possible tempo with evenly spaced beats, and how well it explains the onsets.
struct Tempo {
  double period = 0, first = 0;  // first beat, seconds
  double score = 0, confidence = 0;
  double bpm() const { return 60 / period; }
};

class TempoFinder {
 public:
  TempoFinder(const std::vector<Onset>& onsets, double bpm_min, double bpm_max) : low_(bpm_min / 60), high_(bpm_max / 60) {
    for (const Onset& o : onsets)
      if (o.time < kTempoSeconds) onsets_.push_back(o);
    for (const Onset& o : onsets_) {
      total_ += o.strength;
      typical_ += o.strength * o.strength;
    }
    typical_ /= total_;  // the average, with strong sounds counting more
    span_ = onsets_.back().time - onsets_.front().time;
  }

  // The best tempo first. Contains half and double tempo as far as the allowed range includes them.
  std::vector<Tempo> find(unsigned threads) {
    // How strongly do the onsets repeat at each frequency? Peaks are candidates.
    const double step = 1 / (8 * span_);
    const auto count = static_cast<std::int64_t>((high_ - low_) / step) + 3;
    std::vector<double> strength(static_cast<std::size_t>(count));
    parallel_runs(count, threads, [&] {
      return [&](std::int64_t i) { strength[static_cast<std::size_t>(i)] = std::abs(resonance(low_ + step * static_cast<double>(i - 1))); };
    });
    std::vector<std::pair<double, double>> peaks;
    for (std::size_t i = 1; i + 1 < strength.size(); ++i)
      if (strength[i] >= strength[i - 1] && strength[i] >= strength[i + 1]) peaks.emplace_back(strength[i], low_ + step * (static_cast<double>(i) - 1));
    std::sort(peaks.rbegin(), peaks.rend());
    if (peaks.size() > 12) peaks.resize(12);

    std::vector<Tempo> found;
    for (const auto& [unused, frequency] : peaks) {
      const double exact = sharpen(frequency, step);
      for (const double factor : {1.0, 0.5, 2.0, 1.0 / 3, 3.0})
        if (exact * factor >= low_ * 0.999 && exact * factor <= high_ * 1.001) found.push_back(judge(exact * factor));
    }
    std::sort(found.begin(), found.end(), [](const Tempo& a, const Tempo& b) { return a.score != b.score ? a.score > b.score : a.period < b.period; });
    return found;
  }

 private:
  std::complex<double> resonance(double frequency) const {
    double re = 0, im = 0;
    for (const Onset& o : onsets_) {
      const double angle = kTau * frequency * o.time;
      re += o.strength * std::cos(angle);
      im += o.strength * std::sin(angle);
    }
    return {re, im};
  }

  double sharpen(double frequency, double step) const {
    double low = frequency - step, high = frequency + step;
    for (int i = 0; i < 40; ++i) {
      const double a = low + (high - low) / 3, b = high - (high - low) / 3;
      (std::abs(resonance(a)) < std::abs(resonance(b)) ? low : high) = std::abs(resonance(a)) < std::abs(resonance(b)) ? a : b;
    }
    return (low + high) / 2;
  }

  Tempo judge(double frequency) const {
    Tempo t;
    t.period = 1 / frequency;
    const double tolerance = std::min(0.1 * t.period, 0.05);
    // The phase that covers the most onset strength. Every onset is tried as "this one is on the beat".
    double best = -1;
    const std::size_t stride = onsets_.size() / 200 + 1;
    for (std::size_t i = 0; i < onsets_.size(); i += stride) {
      const double covered = coverage(onsets_[i].time, t.period, tolerance);
      if (covered > best + 1e-12) {
        best = covered;
        t.first = onsets_[i].time;
      }
    }
    // Fit a straight line through the covered onsets: beat number -> time.
    for (int round = 0; round < 3; ++round) {
      double w = 0, n = 0, x = 0, nn = 0, nx = 0;
      for (const Onset& o : onsets_) {
        const double number = std::round((o.time - t.first) / t.period);
        if (std::abs(o.time - t.first - number * t.period) > tolerance) continue;
        w += o.strength;
        n += o.strength * number;
        x += o.strength * o.time;
        nn += o.strength * number * number;
        nx += o.strength * number * o.time;
      }
      const double spread = w * nn - n * n;
      if (spread <= 1e-9 * w * w) break;
      const double period = (w * nx - n * x) / spread;
      if (std::abs(period / t.period - 1) > 0.02) break;
      t.period = period;
      t.first = (x - period * n) / w;
    }

    const double recall = coverage(t.first, t.period, tolerance);  // share of the sound that lies on beats
    std::vector<double> loudest(static_cast<std::size_t>(span_ / t.period) + 3);  // per beat
    const double start = std::round((onsets_.front().time - t.first) / t.period);
    for (const Onset& o : onsets_) {
      const double number = std::round((o.time - t.first) / t.period);
      if (std::abs(o.time - t.first - number * t.period) > tolerance) continue;
      double& beat = loudest[static_cast<std::size_t>(std::max(0.0, number - start))];
      beat = std::max(beat, o.strength);
    }
    // Share of beats with a sound. A quiet sound counts less, or the hi-hats between the real beats would
    // double the tempo of most songs.
    double sounding = 0;
    for (const double strength : loudest) sounding += std::min(1.0, std::sqrt(strength / typical_));
    const double beats = std::max(1.0, std::round(span_ / t.period) + 1);
    const double precision = std::min(1.0, sounding / beats);
    const double octaves = std::log2(t.bpm() / 120) / 2;  // tempos near 120 are a little more likely
    t.score = precision + recall > 0 ? 2 * precision * recall / (precision + recall) * std::exp(-0.5 * octaves * octaves) : 0;

    // Random onsets also hit some beats. Confidence is what is left above that.
    const double lucky_recall = 2 * tolerance / t.period;
    const double lucky_precision = 1 - std::exp(-static_cast<double>(onsets_.size()) / std::max(span_, 1e-9) * 2 * tolerance);
    auto above = [](double x, double luck) { return luck >= 1 ? 0.0 : std::clamp((x - luck) / (1 - luck), 0.0, 1.0); };
    t.confidence = std::sqrt(above(recall, lucky_recall) * above(precision, lucky_precision));
    return t;
  }

  double coverage(double first, double period, double tolerance) const {
    double covered = 0;
    for (const Onset& o : onsets_) {
      const double beats = (o.time - first) / period;
      if (std::abs(beats - std::round(beats)) * period <= tolerance) covered += o.strength;
    }
    return covered / total_;
  }

  double low_, high_, total_ = 0, typical_ = 0, span_ = 0;
  std::vector<Onset> onsets_;
};

Sound make_clicks(const json& c, std::uint64_t seed) {
  constexpr double rate = 44100;
  const double period = 60 / c["bpm"].get<double>(), offset = c["offset_s"], volume = c["click_volume"], noise = c["noise"], accent = c["accent"];
  const std::int64_t every = c["accent_every"];
  Sound sound{rate, std::vector<float>(static_cast<std::size_t>(c["duration_s"].get<double>() * rate))};
  Rng rng(seed, 0);
  for (std::size_t i = 0; i < sound.samples.size(); ++i) {
    const double since_first = static_cast<double>(i) / rate - offset;
    double x = noise > 0 ? rng.uniform(-noise, noise) : 0;
    if (since_first >= 0) {
      const double number = std::floor(since_first / period), t = since_first - number * period;
      const double loud = static_cast<std::int64_t>(number) % every == 0 ? volume : volume / accent;
      if (t < 0.05) x += loud * std::sin(kTau * 1200 * t) * std::exp(-t * 120);
    }
    sound.samples[i] = static_cast<float>(x);
  }
  return sound;
}

void check(const json& cfg) {
  if (cfg.contains("file") == cfg.contains("click_track"))
    throw ScenarioError("file", cfg.contains("file") ? "is given together with click_track" : "is missing", "either file or click_track");
  if (cfg["bpm_min"].get<double>() >= cfg["bpm_max"].get<double>())
    throw ScenarioError("bpm_min", "is not lower than bpm_max", "bpm_min < bpm_max");
}

json run(Job& job) {
  check(job.cfg);
  const Sound sound = job.cfg.contains("file") ? read_wav(read_file(job.cfg["file"].get<std::string>()), "file") : make_clicks(job.cfg["click_track"], job.seed);
  const double duration = static_cast<double>(sound.samples.size()) / sound.rate;
  const std::vector<Onset> onsets = find_onsets(sound, job.threads);
  if (job.trace)
    for (const Onset& o : onsets) *job.trace << json{{"onset_s", tidy(o.time)}, {"strength", tidy(o.strength)}}.dump() << "\n";

  json out{{"bpm", nullptr}, {"confidence", 0}, {"beat_interval_s", nullptr}, {"first_beat_s", nullptr}, {"beats", 0}, {"first_beats_s", json::array()},
           {"other_tempos", json::array()}, {"onsets", onsets.size()}, {"duration_s", tidy(duration)}, {"sample_rate", sound.rate}};
  if (onsets.size() < 4 || onsets.back().time - onsets.front().time < 1) {
    job.warnings.push_back("too few notes or drum hits were found to work out a tempo");
    return out;
  }
  if (duration > kTempoSeconds) job.warnings.push_back(std::format("the tempo comes from the first {} minutes only", kTempoSeconds / 60));

  const std::vector<Tempo> tempos = TempoFinder(onsets, job.cfg["bpm_min"], job.cfg["bpm_max"]).find(job.threads);
  if (tempos.empty()) {
    job.warnings.push_back("no tempo between bpm_min and bpm_max fits");
    return out;
  }
  const Tempo& best = tempos[0];
  std::vector<double> beats;
  const double start = std::ceil((onsets.front().time - best.first) / best.period - 0.25);
  for (double n = start;; ++n) {
    const double time = best.first + n * best.period;
    if (time >= duration || time > onsets.back().time + best.period / 2) break;
    if (time > -0.02) beats.push_back(std::max(time, 0.0));
  }

  std::vector<double> listed{best.bpm()};
  bool octave = false;
  for (const Tempo& t : tempos) {
    if (std::any_of(listed.begin(), listed.end(), [&](double bpm) { return std::abs(t.bpm() / bpm - 1) < 0.02; })) continue;
    if (listed.size() > 3) break;
    listed.push_back(t.bpm());
    const double likelihood = t.score / best.score, ratio = t.bpm() / best.bpm();
    out["other_tempos"].push_back({{"bpm", tidy(t.bpm())}, {"compared_with_best", tidy(std::round(likelihood * 100) / 100)}});
    if (likelihood > 0.8 && (std::abs(ratio - 2) < 0.05 || std::abs(ratio - 0.5) < 0.02) && !std::exchange(octave, true))
      job.warnings.push_back(std::format("possible half or double tempo mistake: {} BPM fits almost as well as {}. Check by ear, or set bpm_min / bpm_max", tidy(std::round(t.bpm() * 10) / 10),
                                         tidy(std::round(best.bpm() * 10) / 10)));
  }
  if (best.confidence < 0.4) job.warnings.push_back("low confidence: the sound may have no steady beat, or a tempo that changes");

  out["bpm"] = tidy(std::round(best.bpm() * 1000) / 1000);
  out["confidence"] = tidy(std::round(best.confidence * 1000) / 1000);
  out["beat_interval_s"] = tidy(best.period);
  out["beats"] = beats.size();
  for (std::size_t i = 0; i < beats.size(); ++i) {
    if (i == 0) out["first_beat_s"] = tidy(beats[i]);
    if (i < 8) out["first_beats_s"].push_back(tidy(std::round(beats[i] * 1000) / 1000));
    if (job.trace) *job.trace << json{{"beat_s", std::round(beats[i] * 10000) / 10000}}.dump() << "\n";
  }
  return out;
}

}  // namespace

Module beat_module() {
  Module m;
  m.name = "beat";
  m.summary = "Finds note onsets, BPM and beat times in a WAV file, with a confidence score and a warning about half/double tempo.";
  m.rules = {
      "Assumes one steady tempo. Songs that speed up or slow down get a low confidence.",
      "confidence: 1 = every beat has a sound and every sound is on a beat, 0 = no better than chance.",
      "If a note file is needed, --trace writes every onset and every beat time.",
      "Only WAV. Convert other files first: ffmpeg -i song.mp3 song.wav",
  };
  m.fields = {
      file("file", "The WAV file, relative to the scenario file.").optional(),
      number("bpm_min", "").range(20, 500).def(40),
      number("bpm_max", "Narrow the range to settle half/double tempo questions.").range(20, 500).def(240),
      table("click_track", "Test sound made by simrun, instead of a file.", {
          number("bpm", "").range(20, 500),
          number("duration_s", "").range(1, 3600).def(30),
          number("offset_s", "Time of the first click.").range(0, 3600).def(0),
          number("click_volume", "").range(0, 1).def(0.5),
          integer("accent_every", "Every how many clicks one is loud.").range(1, 64).def(1),
          number("accent", "How many times louder than the others.").range(1, 1000).def(1),
          number("noise", "Volume of added noise.").range(0, 1).def(0),
      }).optional(),
  };
  m.headline = {"/bpm", "/confidence", "/beats"};
  m.repeats = false;
  m.check = check;
  m.run = run;
  return m;
}

}  // namespace simrun
