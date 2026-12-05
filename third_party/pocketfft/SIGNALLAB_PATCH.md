# SignalLab changes to pocketfft_hdronly.h

pocketfft is used under its BSD-3-Clause licence (LICENSE.md). SignalLab adds two members and
changes nothing else:

- `rfftp<T0>::exec_with(c, scratch, fct, r2hc)`: the body of `rfftp::exec` with the scratch
  buffer passed in instead of allocated; `exec` now allocates and calls it, so its results are
  unchanged.
- `pocketfft_r<T0>::exec_with(...)` and `allocation_free()`: the same at the plan level.

Why: the real-time loop must not allocate (docs/ALGORITHM_ANALYSIS.md, H1). The arithmetic is
identical, so outputs stay bit-identical between Windows and QNX and with earlier versions.
