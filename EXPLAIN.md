# How it works, in simple words

## The path of the sound

1. The microphone turns air pressure into a voltage.
2. The audio codec (ES8311) turns the voltage into numbers, 16 000 per second.
3. The ESP32-S3 collects 1024 numbers (64 ms) at a time.
4. It does the maths and draws the screen.

The mic and speaker share the codec, so the code turns the speaker off first.

## Words you need

- **Sampling rate:** how many measurements per second. You can only capture frequencies up to half of it (the **Nyquist** limit): 8000 Hz here. Higher ones show up as false lower ones (**aliasing**).
- **FFT:** splits a block of sound into "how much of each frequency". With 1024 samples at 16 kHz, each slot (**bin**) is 16000 / 1024 = 15.6 Hz wide.
- **Window:** the block is cut abruptly at both ends, which smears energy across bins (**leakage**). The Hann window fades the ends to zero to reduce this.
- **DC offset:** a constant shift in the samples. Subtracting the average removes it.
- **Fundamental:** the frequency at which a note repeats. That is its pitch.
- **Harmonics:** multiples of the fundamental (2x, 3x, ...). They give an instrument its sound and can be louder than the fundamental.
- **Cent:** 1/100 of a semitone. `cents = 1200 * log2(measured / target)`.

## How the tuner finds the pitch (YIN)

Take the signal, shift a copy by some delay, and subtract. If the delay equals one period, the two copies line up and the difference is almost zero.

1. Compute that difference for every delay from 1 to 251 samples.
2. **Normalize** it by the average so far, so that tiny delays do not win just because neighbouring samples look alike.
3. Take the first delay that dips low enough (and nearly as low as the best one).
4. Fit a parabola around the dip to get a fraction of a sample.
5. `frequency = 16000 / delay`.

This works with strong harmonics, even a missing fundamental, because the whole waveform still repeats at the fundamental's period.

## Keeping the reading steady

- Too quiet or not repeating: ignore.
- Show the **median** of the last 5 readings. A median ignores one wild value; an average does not.
- A new note must appear twice before the display jumps.

## The band-pass filter

It keeps 500 to 2000 Hz and weakens the rest. It is an **IIR** filter: each output uses the current input and past values, so it is very cheap. It is built from four small second-order blocks (**biquads**), which is numerically safer than one big filter. **Butterworth** means flat in the passband. At the cutoff frequencies the signal is down 3 dB (about 71% of its amplitude).

## Where to look in the code

- `src/dsp.h`: pitch detection, smoothing, filter
- `src/main.cpp`: microphone, FFT, screen, buttons
- `selftest/selftest.cpp`: tests with generated signals

## Likely interview questions

**Why 16 kHz?** It covers up to 8 kHz, enough for voice and guitar, and keeps the computation light.

**Why 1024 points?** A trade-off. Longer blocks give finer frequency steps but react more slowly.

**Why not use the FFT for the tuner?** The biggest peak may be a harmonic, and 15.6 Hz steps are too coarse.

**How can you be more precise than one bin or one sample?** Fit a parabola to the three points around the peak or dip.

**What is the difference between autocorrelation and YIN?** Autocorrelation multiplies the signal by its shifted copy and looks for peaks. YIN subtracts and looks for dips, and the normalization step reduces octave errors.

**Why does the low E need a long window?** One period is about 194 samples, and you need several periods to compare.

**FIR or IIR, and why?** IIR: far fewer calculations for a sharp cutoff. The cost is that phase is not linear, which does not matter for this display.

**Why test with generated signals?** The correct answer is known exactly, so errors can be measured.

**What went wrong and how did you fix it?** Noisy pure tones were off by up to 10 cents, fixed by fitting the parabola over a wider span. A dominant 5th harmonic was read as the note, fixed by requiring the dip to be close to the deepest one.

**How does real-time audio avoid gaps?** Three buffers: the driver records into two while the program processes the third.

**What would you improve?** Test with a real guitar, handle weak low notes better, and allow the reference pitch to be changed.
