#pragma once

// Signal helpers shared by the Studio pages (Workspace, Filter design). The filters are the
// same code the pipeline blocks run (signallab::dsp), so what the designer shows is what
// runs on QNX.

#include <nlohmann/json.hpp>

#include <complex>
#include <cstddef>
#include <string>
#include <vector>

namespace studio {

// Welch amplitude spectrum of x[i0, i1): Hann segments (largest power of two up to maxSeg
// that fits), 50 % overlap, mean removed per segment, RMS-averaged. A sine of amplitude a
// reads about a. `segLen`/`segments` report what was used.
std::vector<double> welchAmplitude(const std::vector<double>& x, std::size_t i0, std::size_t i1,
                                   std::size_t maxSeg, std::size_t* segLen, int* segments);

// A filter as the pipeline describes it: the params of a filter.butterworth or filter.fir
// block (window design).
struct FilterSpec {
    std::string type = "filter.butterworth";  // or "filter.fir"
    std::string kind = "lowpass";             // lowpass | highpass | bandpass
    int order = 4;                            // Butterworth
    int taps = 63;                            // FIR
    double f1 = 200, f2 = 400;                // Hz; f2 for band-pass

    nlohmann::json params() const;            // block params
    static FilterSpec fromBlock(const std::string& type, const nlohmann::json& params);
};

struct FilterDesign {
    std::string error;                        // empty when valid
    std::vector<double> freq;                 // Hz, 0..fs/2
    std::vector<double> magDb, phaseDeg;      // unwrapped phase
    std::vector<double> groupDelayMs;
    std::vector<double> edges3dB;             // frequencies where the response crosses peak - 3 dB
    double latencyMs = 0;                     // group delay at the passband centre
};

FilterDesign designFilter(const FilterSpec& spec, double fs, std::size_t points = 1024);

// Envelope band for bearing diagnostics: the band where spectral kurtosis (Antoni's STFT
// kurtogram, windows of 16 ... 128 samples) stands out most above its median, over the whole
// recording, above fMin. `kurtosis` is that excess (about 0.4 for healthy CWRU bearings,
// 1.4-5 for inner and outer race faults). Averaged
// over every frame of the recording: one short frame picks noise bands
// (docs/ALGORITHM_ANALYSIS.md §6.1), a whole recording does not.
struct BandSuggestion {
    bool ok = false;
    double lo = 0, hi = 0, centre = 0, kurtosis = 0;
    int window = 0;
    std::string error;
};
BandSuggestion suggestEnvelopeBand(const std::vector<double>& x, double fs, double fMin);

// Filters a whole signal with the streaming implementation the block uses.
std::vector<double> applyFilter(const FilterSpec& spec, double fs, const std::vector<double>& x);

}  // namespace studio
