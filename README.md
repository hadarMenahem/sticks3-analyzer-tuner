# StickS3 audio analyzer and guitar tuner

Firmware for the M5Stack StickS3 (ESP32-S3) that uses the built-in microphone as

- a **live analyzer**: waveform, FFT spectrum and dominant frequency in Hz, with an optional band-pass filter
- a **guitar tuner**: nearest string in standard tuning, measured Hz, cents flat or sharp, and a needle

Built with Claude Code

https://github.com/user-attachments/assets/9dacb832-df3f-4e93-a09f-e8b8e5a87d29



## Controls

| Button | Action |
|---|---|
| Front (BtnA), hold 0.6 s | switch between analyzer and tuner |
| Front (BtnA), click | band-pass filter on/off (analyzer only) |
| Side (BtnB), click | freeze / unfreeze the screen |

For testing over USB serial (115200 baud), sending `m` switches mode and `f` toggles the filter.

## Build and flash

Needs PlatformIO.

```
pio run -t upload                   # the app
pio run -e selftest -t upload       # on-device tests; results print over USB
```

## Signal processing

| | |
|---|---|
| Sampling rate | 16 000 Hz, 16-bit mono |
| Mic gain (`magnification`) | 8 (the M5Unified default is 16) |
| FFT size | 1024 samples (64 ms), 15.6 Hz per bin, 0 to 8000 Hz |
| Window | Hann, to reduce spectral leakage |
| Dominant frequency | highest bin from about 62 Hz up, refined by parabolic interpolation; `---` below 40 dB |
| Tuner method | YIN (difference-function form of autocorrelation) |
| Tuner window | 2048 samples (128 ms), updated every 1024 samples |
| Tuner range | 65 to 450 Hz |

**Why not use the FFT peak for tuning?** A guitar harmonic can be stronger than the fundamental, so the peak can be an octave or more too high. FFT bins (15.6 Hz) are also far too coarse: near low E, one semitone is about 5 Hz. YIN measures the period of the waveform instead.

**YIN details:** a dip must be below 0.15 and also within 0.05 of the deepest dip, so one loud harmonic is less likely to win. The period is refined with a parabolic fit, using a wider span when the dip is broad (reduces noise error on nearly pure tones).

**Silence and smoothing:** blocks below 120 RMS or without a clear period are ignored. The display shows the median of the last 5 readings, needs two matching readings before jumping to a new note, and holds a reading for about 0.8 s.

**Band-pass filter:** 500 to 2000 Hz, a 4th-order Butterworth high-pass followed by a 4th-order Butterworth low-pass (four biquads). IIR was chosen because it needs very little computation, and Butterworth because its passband is flat. The range was chosen so the effect is easy to see on the spectrum. The filter is not used by the tuner, since it would remove the low strings.

## What was tested

**Generated signals, run on the StickS3 itself** (`selftest/`, 120 of 120 checks passed):

- all six strings at -40, -10, 0, +10 and +40 cents, with a strong-harmonic mix, a missing fundamental and a pure sine, plus noise
- all six strings with a dominant 3rd or 5th harmonic
- worst pitch error 1.28 cents
- silence, white noise, 50 Hz hum and a 1000 Hz tone are rejected by the tuner
- smoothing behaviour
- filter gain: -56 dB at 100 Hz, -3 dB at 500 and 2000 Hz, about 0 dB at 1000 Hz, -45 dB at 5000 Hz
- one pitch detection takes 19.6 ms

**Through the real microphone, with tones from a PC speaker:**

- tuner: the six string frequencies and 112 Hz, with harmonics, read within 0.4 cents of the frequency played
- analyzer: with tones containing several harmonics, turning the filter on moved the dominant peak into the passband
- an earlier version of the analyzer (tag `analyzer-v1`) read 500, 1000 and 3000 Hz pure tones within 0.2 Hz, and its screen was checked by eye

**Checked by hand on the board:** the items listed under Controls (mode switch, filter and freeze buttons) and playing a real guitar all worked. The tuner's accuracy on a real guitar was not measured against a reference tuner.

## Limitations

- If high harmonics dominate and the low ones are barely audible, the tuner can report a harmonic. A test tone at 82.41 Hz made only of equal 3rd, 4th and 5th harmonics read about 410 Hz through the PC speaker and mic.
- One note at a time; chords are not supported.
- The needle is limited to ±50 cents. A string tuned far off is matched to whichever string is nearest.
- Only standard tuning with A4 = 440 Hz.
- Loud sounds close to the mic still clip, which adds false harmonics.
- Accuracy depends on the board's clock and was not compared with a calibrated reference.
