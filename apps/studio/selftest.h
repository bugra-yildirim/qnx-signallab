#pragma once

namespace studio {

class MainWindow;

// Drives the UI like a user and checks the results; returns the process exit code.
int runSelfTest(MainWindow& w, bool qnx);

}  // namespace studio
