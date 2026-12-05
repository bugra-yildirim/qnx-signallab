#include "signallab/blocks/builtin.hpp"

#include "blocks_internal.hpp"

namespace signallab {
namespace blocks {

void register_builtin_blocks(sdk::Registry& registry) {
    register_sources(registry);
    register_filters(registry);
    register_analysis(registry);
    register_features(registry);
    register_formula(registry);
    register_detect(registry);
    register_prognosis(registry);
    register_ml(registry);
    register_outputs(registry);
    register_hardware(registry);
    register_network(registry);
    register_rotating(registry);
}

const sdk::Registry& builtin_registry() {
    static const sdk::Registry registry = [] {
        sdk::Registry r;
        register_builtin_blocks(r);
        return r;
    }();
    return registry;
}

}  // namespace blocks
}  // namespace signallab
