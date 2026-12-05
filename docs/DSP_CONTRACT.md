# DSP contract (v1)

This document defines every processing stage exactly. The C++ engine (`src/dsp`) and the
independent Python reference (`python/signallab_ref`) both implement *this text*; neither
is derived from the other. Any change here bumps the contract version and is recorded in
the experiment manifest.

## Frame

- A frame is `N` contiguous float64 samples `x[0..N-1]` of one channel, uniformly sampled
  at `fs` Hz (`fs > 0`, finite).
- `N` is even, `64 <= N <= 65536`. FFT length equals `N` (no zero padding).
- Every frame is processed independently. Filter state is reset to zero at the start of
  each frame (offline / frame mode). Stateful streaming is a separate, later mode.
- Inputs containing NaN or ±Inf are rejected before processing; they are never replaced.

## Stages

Stages run in this order. Each stage output is recorded so that the first diverging stage
can be identified.

### 1. `fir` — causal FIR filter, zero initial state

```
y[n] = sum_{k=0}^{M-1} b[k] * x[n-k],   x[i] = 0 for i < 0,   n = 0..N-1
```

- `b` has `1 <= M <= 4096` finite coefficients. Coefficients are designed on the host
  (e.g. `scipy.signal.firwin`) and shipped to every target unchanged.
- Output length is `N` (the filter transient at the start of the frame is part of the result).
- Equivalent to `scipy.signal.lfilter(b, [1.0], x)`.

### 2. `window` — periodic Hann

```
w[n] = 0.5 - 0.5 * cos(2*pi*n / N),   n = 0..N-1
v[n] = y[n] * w[n]
```

- *Periodic* (DFT-even) Hann, i.e. `scipy.signal.get_window("hann", N, fftbins=True)`.
  This is **not** `numpy.hanning(N)`, which is the symmetric variant.

### 3. `fft` — one-sided DFT of the windowed frame

```
X[k] = sum_{n=0}^{N-1} v[n] * exp(-2j*pi*k*n / N),   k = 0..N/2
```

- Unnormalized, `N/2 + 1` complex bins. Equivalent to `numpy.fft.rfft(v)`.

### 4. `amplitude` — single-sided amplitude spectrum

```
A[k] = c_k * |X[k]| / S,   S = sum_n w[n] = N/2 (periodic Hann),
c_0 = c_{N/2} = 1,   c_k = 2 otherwise
f[k] = k * fs / N
```

- For a bin-centred sinusoid of amplitude `a`, `A[k] = a`. DC and Nyquist are not doubled.
- This is an amplitude spectrum, not a PSD.

### 5. `features` — fixed-order feature vector

Time-domain features use the FIR output `y` (not the windowed signal).

| # | Name | Definition |
|---|---|---|
| 0 | `mean` | `(1/N) sum y[n]` |
| 1 | `rms` | `sqrt((1/N) sum y[n]^2)` |
| 2 | `std` | population std: `sqrt((1/N) sum (y[n]-mean)^2)` |
| 3 | `abs_peak` | `max |y[n]|` |
| 4 | `crest_factor` | `abs_peak / rms`; `0` if `rms == 0` |
| 5 | `kurtosis` | excess, population moments: `m4 / m2^2 - 3` with `m_p = (1/N) sum (y-mean)^p`; `0` if `m2 == 0` |
| 6 | `dominant_frequency_hz` | `f[k*]` with `k* = min { k >= 1 : A[k] >= (1 - 1e-12) * A_max }`, `A_max = max_{k>=1} A[k]` (DC excluded); `0` if `A_max == 0` |

Changing names, order or definitions invalidates trained models.

**Why the tie tolerance:** exact ties are real, not hypothetical. A Nyquist tone
(`+1, -1, ...`) windowed by a periodic Hann leaks half of its magnitude into bin `N/2 - 1`;
that bin is doubled by `c_k`, the Nyquist bin is not, so both amplitudes are mathematically
equal. With a plain `argmax`, the last floating-point bit decides between `f[N/2-1]` and
`f[N/2]`, and two correct implementations can disagree by a whole bin. The relative
tolerance makes the choice deterministic (smallest `k`).

## Parity rule

Outputs are compared element-wise with

```
|actual - reference| <= atol + rtol * |reference|
```

`rtol` and `atol` are set per stage and recorded with every result. Bit equality is not
required. Length mismatch, NaN/Inf, or a missing stage output is a failure on its own.
