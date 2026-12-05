#pragma once

// Registration hooks for the built-in blocks (one per source file).

#include "signallab/sdk/registry.hpp"

namespace signallab {
namespace blocks {

void register_sources(sdk::Registry& r);    // source.generator, source.recording
void register_filters(sdk::Registry& r);    // filter.butterworth, filter.fir
void register_analysis(sdk::Registry& r);   // analysis.spectrum, analysis.envelope
void register_formula(sdk::Registry& r);    // features.formula
void register_features(sdk::Registry& r);   // features.time, .band, .order, .merge, .window
void register_detect(sdk::Registry& r);     // detect.threshold, .zscore, .mahalanobis, .ewma, .cusum
void register_prognosis(sdk::Registry& r);  // prognosis.rul
void register_hardware(sdk::Registry& r);   // source.accel, source.tach, output.gpio, output.pwm
void register_outputs(sdk::Registry& r);    // output.recorder
void register_rotating(sdk::Registry& r);   // analysis.order_track, analysis.tsa, features.gear
void register_network(sdk::Registry& r);    // source.udp
void register_ml(sdk::Registry& r);         // ml.model, ml.onnx

}  // namespace blocks
}  // namespace signallab
