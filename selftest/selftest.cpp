// Runs src/dsp.h on the ESP32-S3 against generated signals. Results go to USB.
#include <Arduino.h>
#include "dsp.h"

static float buf[dsp::PITCH_SIZE];
static int passed = 0, failed = 0;

static float noise(float amp) {
  return amp * ((esp_random() / 4294967295.0f) * 2.0f - 1.0f);
}

// Sum of harmonics 1..5 with the given relative strengths, plus white noise.
static void make(float hz, const float (&h)[5], float amp, float noiseAmp) {
  for (int i = 0; i < dsp::PITCH_SIZE; i++) {
    float v = 0;
    for (int k = 0; k < 5; k++)
      v += h[k] * sinf(2.0f * PI * hz * (k + 1) * i / dsp::SAMPLE_RATE + 1.3f * k);
    buf[i] = amp * v + noise(noiseAmp);
  }
}

static void check(bool ok, const char* what, float a, float b) {
  ok ? passed++ : failed++;
  Serial.printf("%s %-28s %8.2f %8.2f\n", ok ? "PASS" : "FAIL", what, a, b);
}

static void pitchTests() {
  const float strongHarmonics[5] = {0.3f, 1.0f, 0.8f, 0.5f, 0.3f};
  const float noFundamental[5] = {0.0f, 1.0f, 0.8f, 0.5f, 0.3f};
  const float pure[5] = {1, 0, 0, 0, 0};
  const float offsets[5] = {-40, -10, 0, 10, 40};
  float worst = 0;

  for (auto& s : dsp::STRINGS) {
    for (float off : offsets) {
      const float(*sets[3])[5] = {&strongHarmonics, &noFundamental, &pure};
      const char* names[3] = {"harmonics", "no fundamental", "pure"};
      for (int k = 0; k < 3; k++) {
        float hz = s.hz * powf(2.0f, off / 1200.0f);
        make(hz, *sets[k], 3000, 600);
        float got = dsp::detectPitch(buf);
        float err = got > 0 ? dsp::centsBetween(got, hz) : 9999;
        worst = fmaxf(worst, fabsf(err));
        char label[40];
        snprintf(label, sizeof(label), "%s %+.0fc %s", s.name, off, names[k]);
        bool ok = fabsf(err) < 3.0f && &dsp::STRINGS[dsp::nearestString(got)] == &s;
        check(ok, label, hz, got);
      }
    }
  }
  // One high harmonic carrying most of the energy.
  const float loudFifth[5] = {0.15f, 0.2f, 0.2f, 0.25f, 1.0f};
  const float loudThird[5] = {0.15f, 0.2f, 1.0f, 0.2f, 0.15f};
  for (auto& s : dsp::STRINGS) {
    const float(*sets[2])[5] = {&loudThird, &loudFifth};
    const char* names[2] = {"loud 3rd", "loud 5th"};
    for (int k = 0; k < 2; k++) {
      make(s.hz, *sets[k], 3000, 100);
      float got = dsp::detectPitch(buf);
      float err = got > 0 ? dsp::centsBetween(got, s.hz) : 9999;
      worst = fmaxf(worst, fabsf(err));
      char label[40];
      snprintf(label, sizeof(label), "%s %s", s.name, names[k]);
      check(fabsf(err) < 3.0f, label, s.hz, got);
    }
  }
  Serial.printf("worst pitch error: %.2f cents\n", worst);

  for (int i = 0; i < dsp::PITCH_SIZE; i++) buf[i] = 0;
  check(dsp::detectPitch(buf) == 0, "silence rejected", 0, 0);
  for (int n = 0; n < 5; n++) {
    make(100, pure, 0, 8000);
    float got = dsp::detectPitch(buf);
    check(got == 0, "loud white noise rejected", 0, got);
  }
  make(50, pure, 3000, 100);
  float hum = dsp::detectPitch(buf);
  check(hum == 0, "50 Hz hum rejected", 50, hum);
  make(1000, pure, 3000, 100);
  float high = dsp::detectPitch(buf);
  check(high == 0, "1000 Hz tone rejected", 1000, high);

  make(82.41f, strongHarmonics, 3000, 100);
  uint32_t t = micros();
  dsp::detectPitch(buf);
  Serial.printf("detectPitch time: %.1f ms\n", (micros() - t) / 1000.0f);
}

static void smootherTests() {
  dsp::PitchSmoother sm;
  check(sm.update(110) == 0, "one reading is not shown", 110, 0);
  float v = sm.update(110.2f);
  check(fabsf(v - 110.1f) < 0.01f, "two readings are shown", 110.1f, v);
  v = sm.update(220);
  check(fabsf(v - 110.1f) < 0.01f, "single glitch ignored", 110.1f, v);
  sm.update(110);
  sm.update(196);
  v = sm.update(196);
  check(fabsf(v - 196) < 0.01f, "new note followed", 196, v);
  for (int i = 0; i < 20; i++) v = sm.update(0);
  check(v == 0, "cleared after silence", 0, v);
}

static float filterGainDb(float hz) {
  dsp::BandPass bp;
  bp.reset();
  float in = 0, out = 0;
  for (int i = 0; i < 16000; i++) {
    float x = sinf(2.0f * PI * hz * i / dsp::SAMPLE_RATE);
    float y = bp.process(x);
    if (i >= 8000) { in += x * x; out += y * y; }
  }
  return 10.0f * log10f(out / in);
}

static void filterTests() {
  float g;
  g = filterGainDb(100);  check(g < -40, "filter at 100 Hz (dB)", -40, g);
  g = filterGainDb(500);  check(fabsf(g + 3) < 0.5f, "filter at 500 Hz (dB)", -3, g);
  g = filterGainDb(1000); check(g > -1, "filter at 1000 Hz (dB)", 0, g);
  g = filterGainDb(2000); check(fabsf(g + 3) < 0.5f, "filter at 2000 Hz (dB)", -3, g);
  g = filterGainDb(5000); check(g < -30, "filter at 5000 Hz (dB)", -30, g);
}

void setup() {
  Serial.begin(115200);
}

// Repeats so that the PC can connect at any time.
void loop() {
  delay(3000);
  passed = failed = 0;
  Serial.println("BEGIN");
  pitchTests();
  smootherTests();
  filterTests();
  Serial.printf("END passed=%d failed=%d\n", passed, failed);
}
