#pragma once

#include <QString>

namespace studio {

class MainWindow;

// Story mode (maintainer tool): plays the codelab's chapters on the real target and saves the
// window pictures and events.jsonl (times, captions, widget rectangles) to outDir.
// chapter: all, target, m01, kill, qnx, p01, p01q (without the Windows run), rule.
int runStory(MainWindow& w, const QString& chapter, const QString& outDir);

}  // namespace studio
