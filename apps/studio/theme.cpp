#include "theme.h"

#include <QApplication>
#include <QFontDatabase>
#include <QMap>
#include <QPalette>
#include <QStyleFactory>

namespace studio {

namespace {
bool g_light = false;
QColor pick(const QColor& dark, const QColor& light) { return g_light ? light : dark; }
}  // namespace

void Theme::setLight(bool light) { g_light = light; }
bool Theme::light() { return g_light; }

QColor Theme::chrome() { return pick(QColor(0x0d, 0x12, 0x15), QColor(0xe4, 0xe9, 0xec)); }
QColor Theme::window() { return pick(QColor(0x11, 0x17, 0x1b), QColor(0xf2, 0xf4, 0xf6)); }
QColor Theme::panel() { return pick(QColor(0x16, 0x1e, 0x23), QColor(0xff, 0xff, 0xff)); }
QColor Theme::raised() { return pick(QColor(0x1d, 0x27, 0x2d), QColor(0xe8, 0xed, 0xf0)); }
QColor Theme::plotBackground() { return pick(QColor(0x0d, 0x12, 0x15), QColor(0xff, 0xff, 0xff)); }
QColor Theme::border() { return pick(QColor(0x24, 0x30, 0x37), QColor(0xd3, 0xdb, 0xe0)); }
QColor Theme::borderStrong() { return pick(QColor(0x33, 0x42, 0x4b), QColor(0xb3, 0xbf, 0xc6)); }
// Edges of input fields: 3.3:1 against panels (WCAG 1.4.11 asks 3:1; the card border is 1.25:1)
QColor Theme::inputBorder() { return pick(QColor(0x61, 0x71, 0x7b), QColor(0x7a, 0x88, 0x91)); }
QColor Theme::text() { return pick(QColor(0xe3, 0xea, 0xee), QColor(0x14, 0x20, 0x2a)); }
QColor Theme::muted() { return pick(QColor(0x8f, 0xa0, 0xaa), QColor(0x4a, 0x5a, 0x65)); }
// WCAG AA: 4.9:1 on the lightest surface (raised), 5.8:1 on window (was 2.8-3.4:1)
QColor Theme::faint() { return pick(QColor(0x84, 0x94, 0x9e), QColor(0x5b, 0x6b, 0x76)); }
// Light theme status colours: at least 4.6:1 on every surface (WCAG AA for normal text)
QColor Theme::signal() { return pick(QColor(0x3c, 0xc3, 0xbd), QColor(0x0a, 0x73, 0x6e)); }
QColor Theme::accentDeep() { return pick(QColor(0x1f, 0x6f, 0x6c), QColor(0xc4, 0xe8, 0xe5)); }
QColor Theme::target() { return pick(QColor(0x86, 0xa8, 0xe0), QColor(0x2f, 0x5f, 0xb3)); }
QColor Theme::warn() { return pick(QColor(0xe8, 0xb3, 0x4a), QColor(0x90, 0x5c, 0x00)); }
QColor Theme::alarm() { return pick(QColor(0xff, 0x6b, 0x3d), QColor(0xba, 0x39, 0x0f)); }
QColor Theme::ok() { return pick(QColor(0x5c, 0xc8, 0x7a), QColor(0x21, 0x76, 0x3c)); }
QColor Theme::grid() { return pick(QColor(0x22, 0x2d, 0x33), QColor(0xe2, 0xe8, 0xec)); }
QColor Theme::axis() { return pick(QColor(0x3a, 0x48, 0x50), QColor(0xb6, 0xc1, 0xc8)); }

QColor Theme::purple() { return pick(QColor(0xc9, 0x8b, 0xe8), QColor(0x7d, 0x45, 0xb8)); }
QColor Theme::pink() { return pick(QColor(0xe8, 0x7a, 0xc4), QColor(0xa8, 0x37, 0x82)); }
QColor Theme::gold() { return pick(QColor(0xe8, 0xc0, 0x5c), QColor(0x84, 0x61, 0x00)); }
QColor Theme::okBg() { return pick(QColor(0x16, 0x3a, 0x2a), QColor(0xdc, 0xf2, 0xe3)); }
QColor Theme::warnBg() { return pick(QColor(0x3a, 0x34, 0x16), QColor(0xfa, 0xee, 0xcc)); }
QColor Theme::alarmBg() { return pick(QColor(0x2a, 0x17, 0x12), QColor(0xfb, 0xe2, 0xd8)); }
QColor Theme::neutralBg() { return pick(QColor(0x1c, 0x26, 0x2c), QColor(0xe8, 0xed, 0xf0)); }
QColor Theme::onAccent() { return pick(QColor(0xff, 0xff, 0xff), QColor(0x0b, 0x2e, 0x2c)); }
QColor Theme::onAlarm() { return pick(QColor(0x1a, 0x0d, 0x08), QColor(0xff, 0xff, 0xff)); }
QColor Theme::edge() { return pick(QColor(0x4a, 0x58, 0x60), QColor(0x9a, 0xa7, 0xaf)); }

QColor Theme::series(int i) {
    static const QColor c[] = {signal(), warn(), target(), purple(), ok(), alarm()};
    return c[i % 6];
}

QColor Theme::category(const QString& c) {
    if (c == "Source") return target();
    if (c == "Filter") return signal();
    if (c == "Analysis") return purple();
    if (c == "Features") return ok();
    if (c == "Detect") return warn();
    if (c == "AI") return pink();
    if (c == "Prognosis") return gold();
    if (c == "Output") return alarm();
    return muted();
}

namespace {

QString firstInstalled(const QStringList& candidates) {
    const QStringList families = QFontDatabase::families();
    for (const QString& c : candidates) {
        if (families.contains(c, Qt::CaseInsensitive)) return c;
    }
    return candidates.last();
}

// Replaces {token} placeholders with the token values.
QString fill(QString qss) {
    const QMap<QString, QString> t = {
        {"chrome", Theme::chrome().name()},       {"window", Theme::window().name()},
        {"panel", Theme::panel().name()},         {"raised", Theme::raised().name()},
        {"plot", Theme::plotBackground().name()}, {"border", Theme::border().name()},
        {"borderStrong", Theme::borderStrong().name()}, {"text", Theme::text().name()},
        {"inputBorder", Theme::inputBorder().name()},
        {"muted", Theme::muted().name()},         {"faint", Theme::faint().name()},
        {"signal", Theme::signal().name()},       {"accentDeep", Theme::accentDeep().name()},
        {"warn", Theme::warn().name()},           {"alarm", Theme::alarm().name()},
        {"ok", Theme::ok().name()},               {"mono", Theme::monoFamily()},
        {"onAccent", Theme::onAccent().name()},
        {"accentHover", Theme::light() ? QString("#b0dfdb") : QString("#24807c")},
        {"dangerBg", Theme::light() ? QString("#fbe2d8") : QString("#5a2617")},
        {"onDanger", Theme::light() ? Theme::alarm().name() : QString("#ffffff")},
        {"navSelected", Theme::light() ? QString("#dcebea") : QString("#172126")},
        {"r", QString::number(Theme::radius)},    {"rc", QString::number(Theme::radiusCard)},
    };
    for (auto it = t.begin(); it != t.end(); ++it) qss.replace("{" + it.key() + "}", it.value());
    return qss;
}

}  // namespace

QString Theme::uiFamily() {
    static const QString f = firstInstalled({"Segoe UI Variable Text", "Segoe UI", "Sans Serif"});
    return f;
}

QString Theme::monoFamily() {
    static const QString f = firstInstalled({"Cascadia Mono", "Consolas", "Monospace"});
    return f;
}

QFont Theme::uiFont(double pt, int weight) {
    QFont f(uiFamily());
    f.setPointSizeF(pt);
    f.setWeight(static_cast<QFont::Weight>(weight));
    return f;
}

QFont Theme::monoFont(double pt, int weight) {
    QFont f(monoFamily());
    f.setPointSizeF(pt);
    f.setWeight(static_cast<QFont::Weight>(weight));
    f.setStyleHint(QFont::Monospace);
    return f;
}

void Theme::apply(QApplication& app) {
    app.setStyle(QStyleFactory::create("Fusion"));
    QPalette p;
    p.setColor(QPalette::Window, window());
    p.setColor(QPalette::WindowText, text());
    p.setColor(QPalette::Base, plotBackground());
    p.setColor(QPalette::AlternateBase, panel());
    p.setColor(QPalette::ToolTipBase, panel());
    p.setColor(QPalette::ToolTipText, text());
    p.setColor(QPalette::Text, text());
    p.setColor(QPalette::Button, raised());
    p.setColor(QPalette::ButtonText, text());
    p.setColor(QPalette::BrightText, alarm());
    p.setColor(QPalette::Highlight, accentDeep());
    p.setColor(QPalette::HighlightedText, text());
    p.setColor(QPalette::PlaceholderText, faint());
    p.setColor(QPalette::Link, signal());
    p.setColor(QPalette::Mid, border());
    p.setColor(QPalette::Dark, chrome());
    p.setColor(QPalette::Disabled, QPalette::Text, faint());
    p.setColor(QPalette::Disabled, QPalette::ButtonText, faint());
    p.setColor(QPalette::Disabled, QPalette::WindowText, faint());
    app.setPalette(p);
    app.setFont(uiFont(9));

    app.setStyleSheet(fill(R"(
        QMainWindow::separator { background: {border}; width: 1px; height: 1px; }

        /* Cards: group boxes with the title above the card */
        QGroupBox { background: {panel}; border: 1px solid {border}; border-radius: {rc}px;
                    margin-top: 20px; padding: 8px 6px 6px 6px; }
        QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; left: 4px; top: 1px;
                           padding: 0 2px 3px 2px; color: {muted}; font-weight: 600; }

        QPushButton { padding: 5px 12px; border: 1px solid {borderStrong}; border-radius: {r}px; background: {raised}; }
        QPushButton:hover { border-color: {signal}; }
        QPushButton:pressed { background: {panel}; }
        QPushButton:disabled { color: {faint}; border-color: {border}; background: {panel}; }
        QPushButton[accent="true"] { background: {accentDeep}; border-color: {signal}; color: {onAccent}; font-weight: 600; }
        QPushButton[accent="true"]:hover { background: {accentHover}; }
        QPushButton[accent="true"]:disabled { background: {panel}; border-color: {border}; color: {faint}; }
        QPushButton[danger="true"] { background: {dangerBg}; border-color: {alarm}; color: {onDanger}; }

        QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox, QPlainTextEdit, QTextEdit, QTreeWidget, QListWidget, QTableWidget {
            border: 1px solid {inputBorder}; border-radius: {r}px; background: {plot}; padding: 3px;
            selection-background-color: {accentDeep}; }
        QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus { border-color: {signal}; }
        QComboBox QAbstractItemView { background: {panel}; border: 1px solid {borderStrong}; }
        QTreeWidget::item, QListWidget::item { padding: 2px 2px; }
        QTreeWidget::item:hover, QListWidget::item:hover { background: {raised}; }
        QTreeWidget::item:selected, QListWidget::item:selected { background: {accentDeep}; color: {onAccent}; }
        QHeaderView::section { background: {panel}; color: {muted}; border: none; border-bottom: 1px solid {border};
                               padding: 4px 6px; font-weight: 600; }
        QTableWidget { gridline-color: {border}; }

        QTabWidget::pane { border: 1px solid {border}; border-radius: {r}px; top: -1px; background: {window}; }
        QTabBar::tab { background: transparent; color: {muted}; padding: 6px 14px; border: none;
                       border-bottom: 2px solid transparent; }
        QTabBar::tab:selected { color: {text}; border-bottom: 2px solid {signal}; }
        QTabBar::tab:hover { color: {text}; }

        QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
        QScrollBar:horizontal { background: transparent; height: 10px; margin: 0; }
        QScrollBar::handle { background: {borderStrong}; border-radius: 4px; min-height: 24px; min-width: 24px; }
        QScrollBar::handle:hover { background: {faint}; }
        QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
        QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
        QSplitter::handle { background: transparent; }
        QSplitter::handle:hover { background: {border}; }

        QMenuBar { background: {chrome}; border-bottom: 1px solid {border}; }
        QMenuBar::item { padding: 4px 10px; background: transparent; }
        QMenuBar::item:selected { background: {raised}; }
        QMenu { background: {panel}; border: 1px solid {borderStrong}; padding: 4px; }
        QMenu::item { padding: 5px 22px 5px 12px; border-radius: 4px; }
        QMenu::item:selected { background: {accentDeep}; }
        QMenu::separator { height: 1px; background: {border}; margin: 4px 6px; }
        QStatusBar { background: {chrome}; color: {muted}; border-top: 1px solid {border}; }
        QStatusBar::item { border: none; }
        QToolTip { background: {panel}; color: {text}; border: 1px solid {borderStrong}; padding: 4px; }

        QLabel[role="heading"] { font-size: 14pt; font-weight: 600; color: {text}; }
        QLabel[role="title"] { font-size: 11pt; font-weight: 600; color: {text}; }
        QLabel[role="hint"] { color: {muted}; }
        QLabel[role="caption"] { color: {faint}; font-size: 8pt; }

        /* Toolstrip (docs/adr/001-ui-shell.md) */
        QToolBar#toolstrip { background: {panel}; border: none; border-bottom: 1px solid {border}; padding: 0; spacing: 0; }
        QTabBar#stripTabs { background: transparent; }
        QTabBar#stripTabs::tab { font-size: 8pt; font-weight: 700; padding: 5px 16px 4px 16px; color: {muted}; }
        QTabBar#stripTabs::tab:selected { color: {text}; border-bottom: 2px solid {signal}; }
        QToolButton[strip="true"] { border: 1px solid transparent; border-radius: {r}px; padding: 3px 6px; color: {text};
                                    background: transparent; }
        QToolButton[strip="true"]:hover { background: {raised}; border-color: {border}; }
        QToolButton[strip="true"]:pressed, QToolButton[strip="true"]:checked { background: {accentDeep}; }
        QToolButton[strip="true"]:disabled { color: {faint}; }
        QToolButton[strip="true"]::menu-indicator { subcontrol-position: bottom right; width: 7px; }
        QFrame[role="stripSeparator"] { background: {border}; }

        /* Navigation */
        QToolBar#navbar { background: {chrome}; border: none; border-right: 1px solid {border}; padding: 0; spacing: 0; }
        QToolButton[nav="true"] { border: none; border-left: 3px solid transparent; padding: 7px 10px 7px 11px; color: {muted};
                                  text-align: left; background: transparent; }
        QToolButton[nav="true"]:hover { color: {text}; background: {panel}; }
        QToolButton[nav="true"]:checked { color: {text}; background: {navSelected}; border-left: 3px solid {signal}; }
        QLabel[role="navgroup"] { color: {faint}; font-size: 7.5pt; font-weight: 700; padding: 12px 14px 3px 14px; }

        /* Docks */
        QDockWidget { color: {muted}; }
        QDockWidget::title { background: {chrome}; padding: 6px 10px; border-bottom: 1px solid {border}; }
        QTreeWidget#browser { background: {window}; border: none; padding: 2px; }
        QPlainTextEdit#console { background: {plot}; border: none; font-family: "{mono}"; font-size: 9pt; }
    )"));
}

}  // namespace studio
