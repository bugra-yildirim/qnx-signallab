#pragma once

// Visual theme of SignalLab Studio (docs/adr/002-theme-tokens.md): one set of tokens for
// colours, type, spacing and radii; the application style sheet is generated from them.
// Dark, instrument-like surfaces with a teal accent, amber for warnings, red-orange for alarms;
// or the same tokens on light surfaces (Preferences, applied at the next start; --light).

#include <QColor>
#include <QFont>
#include <QString>

class QApplication;

namespace studio {

struct Theme {
    static void apply(QApplication& app);
    static void setLight(bool light);  // before apply(): the light token set
    static bool light();

    // Surfaces, darkest to lightest
    static QColor chrome();          // navigation, menu and status bars
    static QColor window();          // page background
    static QColor panel();           // cards
    static QColor raised();          // buttons, hovered rows
    static QColor plotBackground();  // plots, editors, consoles
    static QColor border();
    static QColor borderStrong();
    static QColor inputBorder();  // edges of input fields (WCAG 1.4.11)

    // Text
    static QColor text();
    static QColor muted();
    static QColor faint();

    // Accents
    static QColor signal();      // teal: primary actions, selection, signals
    static QColor accentDeep();  // teal background of primary buttons and selections
    static QColor target();      // blue (QNX side)
    static QColor warn();        // amber
    static QColor alarm();       // red-orange
    static QColor ok();          // green
    static QColor purple();      // analysis blocks, keywords
    static QColor pink();        // AI blocks
    static QColor gold();        // prognosis blocks
    // Tinted card backgrounds behind a state, and text on the strong accent colours
    static QColor okBg();
    static QColor warnBg();
    static QColor alarmBg();
    static QColor neutralBg();
    static QColor onAccent();    // text on accentDeep
    static QColor onAlarm();     // text on alarm() / warn() backgrounds
    static QColor edge();        // data-flow connections

    // Plots
    static QColor grid();
    static QColor axis();
    static QColor series(int i);
    static QColor category(const QString& blockCategory);  // Source, Filter, Analysis, ...

    // Type: interface and numbers. Sizes in points (caption 8, body 9, title 11, heading 14, display 20).
    static QFont uiFont(double pt = 9, int weight = QFont::Normal);
    static QFont monoFont(double pt = 9.5, int weight = QFont::Normal);
    static QString uiFamily();
    static QString monoFamily();

    // Spacing (px) and radii
    static constexpr int space1 = 4, space2 = 8, space3 = 12, space4 = 16;
    static constexpr int radius = 6, radiusCard = 8;
};

}  // namespace studio
