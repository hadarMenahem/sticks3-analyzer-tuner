// Live audio signal/spectrum analyzer and guitar tuner for the M5Stack StickS3.
//   Front button (BtnA): hold = switch analyzer/tuner, click = band-pass filter
//   Side button  (BtnB): click = freeze the screen
#include <M5Unified.h>
#include <math.h>
#include "dsp.h"

static constexpr int SAMPLE_RATE = dsp::SAMPLE_RATE;  // Hz, so the spectrum covers 0-8000 Hz
static constexpr int FFT_SIZE = 1024;       // 64 ms of audio, 15.6 Hz per bin
static constexpr int BINS = FFT_SIZE / 2;
static constexpr int MIN_BIN = 4;           // ignore DC and rumble below ~62 Hz
static constexpr float QUIET_DB = 40.0f;    // below this the peak is treated as noise

// Screen layout (landscape, 240 x 135)
static constexpr int W = 240, H = 135;
static constexpr int HEADER_H = 19;
static constexpr int WAVE_Y = HEADER_H, WAVE_H = 52;
static constexpr int SPEC_Y = WAVE_Y + WAVE_H + 2, SPEC_H = 52;

// Three buffers: the mic driver fills two while we process the third.
static int16_t audio[3][FFT_SIZE];
static int recIndex = 2;

static float window_[FFT_SIZE];
static float twCos[BINS], twSin[BINS];
static float re[FFT_SIZE], im[FFT_SIZE];
static float signal_[FFT_SIZE];             // samples with the DC offset removed
static float magDb[BINS];

static M5Canvas canvas(&M5.Display);

static_assert(dsp::PITCH_SIZE == 2 * FFT_SIZE, "tuner window is two mic blocks");
static float history[dsp::PITCH_SIZE];      // last two mic blocks, for the tuner
static dsp::PitchSmoother smoother;
static dsp::BandPass bandPass;
static bool tunerMode = false, filterOn = false, frozen = false;

static void initTables() {
  for (int i = 0; i < FFT_SIZE; i++)
    window_[i] = 0.5f - 0.5f * cosf(2.0f * PI * i / (FFT_SIZE - 1));  // Hann
  for (int i = 0; i < BINS; i++) {
    twCos[i] = cosf(2.0f * PI * i / FFT_SIZE);
    twSin[i] = -sinf(2.0f * PI * i / FFT_SIZE);
  }
}

// In-place iterative radix-2 FFT of re[] / im[].
static void fft() {
  for (int i = 1, j = 0; i < FFT_SIZE; i++) {   // bit-reversal reorder
    int bit = FFT_SIZE >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j |= bit;
    if (i < j) {
      float t = re[i]; re[i] = re[j]; re[j] = t;
      t = im[i]; im[i] = im[j]; im[j] = t;
    }
  }
  for (int len = 2; len <= FFT_SIZE; len <<= 1) {
    int half = len / 2, step = FFT_SIZE / len;
    for (int i = 0; i < FFT_SIZE; i += len) {
      for (int k = 0; k < half; k++) {
        float wr = twCos[k * step], wi = twSin[k * step];
        int a = i + k, b = a + half;
        float xr = re[b] * wr - im[b] * wi;
        float xi = re[b] * wi + im[b] * wr;
        re[b] = re[a] - xr; im[b] = im[a] - xi;
        re[a] += xr;        im[a] += xi;
      }
    }
  }
}

// Fills magDb[] and returns the dominant frequency in Hz (0 if too quiet).
static float analyze(const float* samples) {
  float mean = 0;
  for (int i = 0; i < FFT_SIZE; i++) mean += samples[i];
  mean /= FFT_SIZE;

  for (int i = 0; i < FFT_SIZE; i++) {
    signal_[i] = samples[i] - mean;
    re[i] = signal_[i] * window_[i];
    im[i] = 0;
  }
  fft();

  int peak = MIN_BIN;
  for (int i = 0; i < BINS; i++) {
    // Scaled so that a sine of amplitude A reads about 20*log10(A) dB.
    float mag = sqrtf(re[i] * re[i] + im[i] * im[i]) * 4.0f / FFT_SIZE;
    magDb[i] = 20.0f * log10f(mag + 1e-3f);
    if (i >= MIN_BIN && i < BINS - 1 && magDb[i] > magDb[peak]) peak = i;
  }
  if (magDb[peak] < QUIET_DB) return 0;

  // Parabolic interpolation around the peak for better than one-bin accuracy.
  float l = magDb[peak - 1], c = magDb[peak], r = magDb[peak + 1];
  float d = l - 2 * c + r;
  float offset = (d != 0) ? 0.5f * (l - r) / d : 0;
  return (peak + offset) * SAMPLE_RATE / FFT_SIZE;
}

static void drawWaveform() {
  // Start at a rising zero crossing so a steady tone stands still.
  int start = 0;
  for (int i = 1; i < FFT_SIZE - W; i++) {
    if (signal_[i - 1] < 0 && signal_[i] >= 0) { start = i; break; }
  }
  float amp = 500;   // smallest full scale, so silence is not blown up
  for (int i = start; i < start + W; i++) amp = fmaxf(amp, fabsf(signal_[i]));

  int mid = WAVE_Y + WAVE_H / 2;
  float scale = (WAVE_H / 2 - 1) / amp;
  canvas.drawFastHLine(0, mid, W, TFT_DARKGREY);
  int prevY = mid - (int)(signal_[start] * scale);
  for (int x = 1; x < W; x++) {
    int y = mid - (int)(signal_[start + x] * scale);
    canvas.drawLine(x - 1, prevY, x, y, TFT_GREEN);
    prevY = y;
  }
}

static void drawSpectrum() {
  const float floorDb = 20, topDb = 90;
  for (int x = 0; x < W; x++) {
    int first = x * BINS / W, last = (x + 1) * BINS / W;
    float best = magDb[first];
    for (int i = first + 1; i < last; i++) best = fmaxf(best, magDb[i]);
    float level = constrain((best - floorDb) / (topDb - floorDb), 0.0f, 1.0f);
    int h = (int)(level * SPEC_H);
    canvas.drawFastVLine(x, SPEC_Y + SPEC_H - h, h, TFT_CYAN);
  }
  // Axis labels every 2 kHz
  canvas.setTextSize(1);
  canvas.setTextColor(TFT_LIGHTGREY);
  for (int khz = 2; khz <= 6; khz += 2) {
    int x = khz * 1000 * W / (SAMPLE_RATE / 2);
    canvas.drawFastVLine(x, SPEC_Y + SPEC_H, 3, TFT_WHITE);
    canvas.setCursor(x - 6, H - 8);
    canvas.printf("%dk", khz);
  }
}

static void drawScreen(float hz) {
  canvas.fillSprite(TFT_BLACK);
  canvas.setTextSize(2);
  canvas.setTextColor(TFT_YELLOW);
  canvas.setCursor(2, 1);
  if (hz > 0) canvas.printf("Peak %4.0f Hz", hz);
  else canvas.print("Peak  --- Hz");
  if (filterOn) {
    canvas.setTextColor(TFT_MAGENTA);
    canvas.setCursor(W - 72, 1);
    canvas.print("BPF");
  }
  drawWaveform();
  drawSpectrum();
}

static void drawTuner(float hz) {
  canvas.fillSprite(TFT_BLACK);
  canvas.setTextSize(1);
  canvas.setTextColor(TFT_LIGHTGREY);
  canvas.setCursor(2, 2);
  canvas.print("GUITAR TUNER");

  const int barY = 112, half = 112, mid = W / 2;   // needle spans -50..+50 cents
  canvas.drawFastHLine(mid - half, barY, 2 * half, TFT_DARKGREY);
  for (int c = -50; c <= 50; c += 25)
    canvas.drawFastVLine(mid + c * half / 50, barY - 6, 12, c == 0 ? TFT_WHITE : TFT_DARKGREY);
  canvas.setCursor(2, H - 9);
  canvas.print("FLAT");
  canvas.setCursor(W - 32, H - 9);
  canvas.print("SHARP");

  if (hz <= 0) {
    canvas.setTextSize(2);
    canvas.setCursor(48, 50);
    canvas.print("Play a string");
    return;
  }
  const auto& str = dsp::STRINGS[dsp::nearestString(hz)];
  float cents = dsp::centsBetween(hz, str.hz);
  bool inTune = fabsf(cents) <= 5;
  uint16_t color = inTune ? TFT_GREEN : (fabsf(cents) <= 15 ? TFT_YELLOW : TFT_RED);

  canvas.setTextColor(color);
  canvas.setTextSize(6);
  canvas.setCursor(8, 20);
  canvas.print(str.name);

  canvas.setTextColor(TFT_WHITE);
  canvas.setTextSize(2);
  canvas.setCursor(100, 20);
  canvas.printf("%6.1f Hz", hz);
  canvas.setTextSize(1);
  canvas.setCursor(100, 40);
  canvas.printf("target %.2f Hz", str.hz);
  canvas.setTextColor(color);
  canvas.setTextSize(3);
  canvas.setCursor(100, 56);
  canvas.printf("%+.0f c", cents);
  canvas.setTextSize(2);
  canvas.setCursor(8, 82);
  canvas.print(inTune ? "IN TUNE" : (cents < 0 ? "tune UP" : "tune DOWN"));

  int x = mid + (int)(constrain(cents, -50.0f, 50.0f) * half / 50);
  canvas.fillRect(x - 3, barY - 14, 7, 24, color);
}

static void showFrame() {
  if (frozen) {
    canvas.setTextSize(2);
    canvas.setTextColor(TFT_BLACK, TFT_ORANGE);
    canvas.setCursor(W - 30, 1);
    canvas.print("||");
  }
  canvas.pushSprite(0, 0);
}

void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);
  Serial.begin(115200);

  M5.Display.setRotation(1);
  canvas.setColorDepth(16);
  canvas.createSprite(W, H);
  initTables();
  bandPass.reset();
  M5.BtnA.setHoldThresh(600);

  // Lower than the default gain (16), which clipped on loud sounds.
  auto mic = M5.Mic.config();
  mic.magnification = 8;
  M5.Mic.config(mic);

  // Mic and speaker share the audio codec: stop the speaker first.
  M5.Speaker.end();
  if (!M5.Mic.begin()) {
    M5.Display.println("Mic failed to start");
    while (true) delay(1000);
  }
}

void loop() {
  M5.update();
  int key = Serial.read();  // USB test keys: m = mode, f = filter
  if (M5.BtnA.wasHold() || key == 'm') {
    tunerMode = !tunerMode;
    frozen = false;
    smoother.reset();
  } else if ((M5.BtnA.wasClicked() || key == 'f') && !tunerMode && !frozen) {
    filterOn = !filterOn;
    bandPass.reset();
  }
  if (M5.BtnB.wasClicked()) {
    frozen = !frozen;
    if (frozen) showFrame();  // add the freeze mark to the picture on screen
    else smoother.reset();
  }

  // record() queues a buffer and waits while the queue is already full.
  if (!M5.Mic.record(audio[recIndex], FFT_SIZE, SAMPLE_RATE)) { delay(1); return; }
  recIndex = (recIndex + 1) % 3;
  // The buffer that will be reused next is the oldest one, already filled.
  const int16_t* ready = audio[recIndex];
  if (frozen) return;

  // The tuner always gets unfiltered audio: the filter would remove low strings.
  memmove(history, history + FFT_SIZE, sizeof(float) * FFT_SIZE);
  for (int i = 0; i < FFT_SIZE; i++) history[FFT_SIZE + i] = ready[i];

  float hz;
  if (tunerMode) {
    hz = smoother.update(dsp::detectPitch(history));
    drawTuner(hz);
  } else {
    static float block[FFT_SIZE];
    for (int i = 0; i < FFT_SIZE; i++)
      block[i] = filterOn ? bandPass.process(ready[i]) : ready[i];
    hz = analyze(block);
    drawScreen(hz);
  }
  showFrame();

  static uint32_t lastLog = 0;
  if (millis() - lastLog > 500) {
    lastLog = millis();
    float peakAbs = 0;
    for (int i = 0; i < FFT_SIZE; i++) peakAbs = fmaxf(peakAbs, fabsf(history[FFT_SIZE + i]));
    Serial.printf("mode=%s filter=%d hz=%.2f raw_peak=%.0f\n",
                  tunerMode ? "tuner" : "analyzer", filterOn, hz, peakAbs);
  }
}
