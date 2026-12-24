// Signal processing with no hardware dependencies, so it can be tested on its own.
#pragma once
#include <math.h>
#include <stdint.h>

namespace dsp {

constexpr int SAMPLE_RATE = 16000;

// ---------------------------------------------------------------- Pitch (YIN)
constexpr int PITCH_SIZE = 2048;        // 128 ms of audio
constexpr int PITCH_TAU_MAX = 250;      // longest period searched (64 Hz)
constexpr int PITCH_TAU_MIN = 16;       // shortest period searched (1000 Hz)
constexpr int PITCH_WINDOW = PITCH_SIZE - PITCH_TAU_MAX - 1;
constexpr float PITCH_LOW_HZ = 65.0f;   // accepted range for a guitar string
constexpr float PITCH_HIGH_HZ = 450.0f;
constexpr float YIN_THRESHOLD = 0.15f;  // lower = stricter about periodicity
constexpr float YIN_MARGIN = 0.05f;
constexpr float SILENCE_RMS = 120.0f;   // in raw 16-bit sample units

// x must hold PITCH_SIZE samples. Returns the fundamental in Hz, or 0 if the
// block is too quiet, not periodic enough, or outside the guitar range.
inline float detectPitch(const float* x) {
  float mean = 0;
  for (int i = 0; i < PITCH_SIZE; i++) mean += x[i];
  mean /= PITCH_SIZE;
  float power = 0;
  for (int i = 0; i < PITCH_SIZE; i++) power += (x[i] - mean) * (x[i] - mean);
  if (sqrtf(power / PITCH_SIZE) < SILENCE_RMS) return 0;

  // Difference function, then its cumulative-mean-normalized form.
  static float diff[PITCH_TAU_MAX + 2], norm[PITCH_TAU_MAX + 2];
  float running = 0;
  norm[0] = 1;
  for (int tau = 1; tau <= PITCH_TAU_MAX + 1; tau++) {
    float sum = 0;
    for (int i = 0; i < PITCH_WINDOW; i++) {
      float d = x[i] - x[i + tau];
      sum += d * d;
    }
    diff[tau] = sum;
    running += sum;
    norm[tau] = running > 0 ? sum * tau / running : 1;
  }

  // Deepest point in the range. A dip must come close to it to be accepted, so
  // one loud harmonic does not win over the much better true period.
  float deepest = 1;
  for (int tau = PITCH_TAU_MIN; tau <= PITCH_TAU_MAX; tau++)
    deepest = fminf(deepest, norm[tau]);
  float threshold = fminf(YIN_THRESHOLD, deepest + YIN_MARGIN);

  // First dip below the threshold, followed down to its bottom.
  int best = 0;
  for (int tau = PITCH_TAU_MIN; tau <= PITCH_TAU_MAX; tau++) {
    if (norm[tau] < threshold) {
      while (tau < PITCH_TAU_MAX && norm[tau + 1] < norm[tau]) tau++;
      best = tau;
      break;
    }
  }
  if (best == 0) return 0;

  // Fit a parabola to find a period between two samples. A broad dip (nearly
  // pure tone) is fitted over a wider span, so noise moves the result less.
  float period = best;
  for (int pass = 0; pass < 2; pass++) {
    int mid = (int)lroundf(period), span = 1;
    while (span < mid / 8 && mid + span + 1 <= PITCH_TAU_MAX + 1 &&
           norm[mid - span - 1] - norm[mid] < 0.3f &&
           norm[mid + span + 1] - norm[mid] < 0.3f)
      span++;
    float l = diff[mid - span], c = diff[mid], r = diff[mid + span];
    float den = l - 2 * c + r;
    if (den <= 0) break;
    float offset = 0.5f * (l - r) / den;
    period = mid + span * fmaxf(-1.0f, fminf(1.0f, offset));
  }
  float hz = SAMPLE_RATE / period;
  return (hz >= PITCH_LOW_HZ && hz <= PITCH_HIGH_HZ) ? hz : 0;
}

// ------------------------------------------------------------ Guitar strings
struct GuitarString { const char* name; float hz; };
constexpr GuitarString STRINGS[6] = {
    {"E2", 82.41f},  {"A2", 110.00f}, {"D3", 146.83f},
    {"G3", 196.00f}, {"B3", 246.94f}, {"E4", 329.63f}};

inline float centsBetween(float hz, float target) {
  return 1200.0f * log2f(hz / target);
}

inline int nearestString(float hz) {
  int best = 0;
  for (int i = 1; i < 6; i++)
    if (fabsf(centsBetween(hz, STRINGS[i].hz)) <
        fabsf(centsBetween(hz, STRINGS[best].hz)))
      best = i;
  return best;
}

// ----------------------------------------------------------------- Smoothing
// Median of the recent readings. A new note must be seen twice in a row, so a
// single wrong reading is ignored. The reading is held briefly through dropouts.
class PitchSmoother {
 public:
  // Feed one detection (0 = none). Returns the value to display (0 = nothing).
  float update(float hz) {
    if (hz <= 0) {
      pending_ = 0;
      if (++missed_ > HOLD) reset();
      return shown_;
    }
    missed_ = 0;
    if (count_ == 0 || fabsf(centsBetween(hz, shown_)) > 80.0f) {
      if (pending_ > 0 && fabsf(centsBetween(hz, pending_)) < 80.0f) {
        count_ = next_ = 0;  // confirmed: start over on the new note
        push(pending_);
        push(hz);
        pending_ = 0;
      } else {
        pending_ = hz;
      }
    } else {
      pending_ = 0;
      push(hz);
    }
    return shown_;
  }
  void reset() { count_ = next_ = missed_ = 0; pending_ = shown_ = 0; }

 private:
  static constexpr int LEN = 5;
  static constexpr int HOLD = 12;  // about 0.8 s at one reading per 64 ms
  float values_[LEN] = {}, shown_ = 0, pending_ = 0;
  int count_ = 0, next_ = 0, missed_ = 0;

  void push(float hz) {
    values_[next_] = hz;
    next_ = (next_ + 1) % LEN;
    if (count_ < LEN) count_++;
    float s[LEN];
    for (int i = 0; i < count_; i++) {  // insertion sort
      int j = i;
      for (; j > 0 && s[j - 1] > values_[i]; j--) s[j] = s[j - 1];
      s[j] = values_[i];
    }
    shown_ = (count_ % 2) ? s[count_ / 2] : 0.5f * (s[count_ / 2 - 1] + s[count_ / 2]);
  }
};

// ---------------------------------------------------------- Band-pass filter
// Second-order IIR section (RBJ audio cookbook), transposed direct form II.
struct Biquad {
  float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;

  void design(bool highPass, float cutoff, float q) {
    float w = 2.0f * (float)M_PI * cutoff / SAMPLE_RATE;
    float cw = cosf(w), alpha = sinf(w) / (2.0f * q), a0 = 1 + alpha;
    float edge = highPass ? (1 + cw) : (1 - cw);
    b0 = b2 = edge / 2 / a0;
    b1 = (highPass ? -edge : edge) / a0;
    a1 = -2 * cw / a0;
    a2 = (1 - alpha) / a0;
    z1 = z2 = 0;
  }
  float process(float x) {
    float y = b0 * x + z1;
    z1 = b1 * x - a1 * y + z2;
    z2 = b2 * x - a2 * y;
    return y;
  }
};

// 4th-order Butterworth high-pass and low-pass in series.
struct BandPass {
  static constexpr float LOW_HZ = 500.0f, HIGH_HZ = 2000.0f;
  Biquad s[4];
  void reset() {
    s[0].design(true, LOW_HZ, 0.5412f);
    s[1].design(true, LOW_HZ, 1.3066f);
    s[2].design(false, HIGH_HZ, 0.5412f);
    s[3].design(false, HIGH_HZ, 1.3066f);
  }
  float process(float x) {
    for (auto& stage : s) x = stage.process(x);
    return x;
  }
};

}  // namespace dsp
