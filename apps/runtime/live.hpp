#pragma once

#include <string>
#include <vector>

namespace signallab {
namespace runtime {

// `signallab-runtime live ...`; returns the process exit code.
int cmd_live(const std::vector<std::string>& args);

}  // namespace runtime
}  // namespace signallab
