#pragma once

#include "signallab/sdk/block.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace signallab {
namespace sdk {

// Catalogue of available block types.
class Registry {
public:
    void add(BlockInfo info, BlockFactory factory);

    bool has(const std::string& id) const;
    const BlockInfo& info(const std::string& id) const;  // throws ConfigError if unknown
    std::unique_ptr<Block> create(const std::string& id) const;
    std::vector<std::string> ids() const;

    // Machine-readable catalogue (Studio reads this to build its palette and panels).
    nlohmann::json catalog_json() const;

private:
    struct Entry {
        BlockInfo info;
        BlockFactory factory;
    };
    std::map<std::string, Entry> entries_;
};

// Helper: `registry.add(make_info<MyBlock>(), &create<MyBlock>)`.
template <class T>
std::unique_ptr<Block> create() {
    return std::make_unique<T>();
}

}  // namespace sdk
}  // namespace signallab
