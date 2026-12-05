#pragma once

#include <functional>

namespace studio {

class MainWindow;

// Guided demo for the submission video: drives every page through the predictive-maintenance
// story at a human pace, with captions above the pages, so a screen recording of it is the
// video. `signallab-studio --demo [--qnx]` exits at the end; from the Start page `finished`
// is called instead.
void runDemo(MainWindow& w, bool qnx, std::function<void()> finished = {});

}  // namespace studio
