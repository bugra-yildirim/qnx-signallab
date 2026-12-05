#pragma once

// Small UI helpers shared by the pages.

#include "console.h"

#include <QMessageBox>
#include <QString>

#include <cstdio>

namespace studio {

// In quiet mode (automated UI tests) message boxes are printed instead of shown,
// so a test never blocks on a modal dialog.
inline bool& quietMode() {
    static bool quiet = false;
    return quiet;
}

inline void warn(QWidget* parent, const QString& title, const QString& text) {
    postConsole(ConsoleLevel::Warn, title + ": " + text);
    if (quietMode()) {
        std::fprintf(stderr, "[dialog] %s: %s\n", title.toUtf8().constData(), text.toUtf8().constData());
        return;
    }
    QMessageBox::warning(parent, title, text);
}

inline void inform(QWidget* parent, const QString& title, const QString& text) {
    postConsole(ConsoleLevel::Info, title + ": " + text);
    if (quietMode()) {
        std::fprintf(stderr, "[dialog] %s: %s\n", title.toUtf8().constData(), text.toUtf8().constData());
        return;
    }
    QMessageBox::information(parent, title, text);
}

}  // namespace studio
