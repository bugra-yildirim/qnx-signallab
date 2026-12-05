#include "shell.h"

#include "icons.h"
#include "theme.h"

#include <QButtonGroup>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QShortcut>
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace studio {

// ---- NavBar

NavBar::NavBar(QWidget* parent) : QWidget(parent) {
    setFixedWidth(176);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    lay_ = new QVBoxLayout(this);
    lay_->setContentsMargins(0, 4, 0, 8);
    lay_->setSpacing(0);
    group_ = new QButtonGroup(this);
    group_->setExclusive(true);
    connect(group_, &QButtonGroup::idClicked, this, &NavBar::pageRequested);
}

void NavBar::addGroup(const QString& title) {
    auto* l = new QLabel(title.toUpper());
    l->setProperty("role", "navgroup");
    lay_->addWidget(l);
}

void NavBar::addPage(int page, const QString& icon, const QString& text, const QString& tip) {
    auto* b = new QToolButton;
    b->setProperty("nav", true);
    b->setCheckable(true);
    b->setText("  " + text);
    b->setToolTip(tip);
    b->setIcon(Icons::get(icon, Theme::muted()));
    b->setIconSize(QSize(18, 18));
    b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    b->setMinimumHeight(34);
    b->setObjectName("nav_" + text);
    // The icon follows the text colour of the state.
    connect(b, &QToolButton::toggled, b, [b, icon](bool on) { b->setIcon(Icons::get(icon, on ? Theme::signal() : Theme::muted())); });
    group_->addButton(b, page);
    lay_->addWidget(b);
}

void NavBar::finish() {
    lay_->addStretch(1);
    auto* line = new QFrame;
    line->setFixedHeight(1);
    line->setStyleSheet(QString("background:%1;").arg(Theme::border().name()));
    lay_->addWidget(line);
    lay_->addSpacing(6);
    target_ = new QLabel;
    run_ = new QLabel;
    for (QLabel* l : {target_, run_}) {
        l->setWordWrap(true);
        l->setContentsMargins(14, 2, 10, 2);
        l->setTextFormat(Qt::RichText);
        lay_->addWidget(l);
    }
    setTargetState("Target not checked", false);
    setRunState("Not running", Theme::faint());
}

void NavBar::setCurrent(int page) {
    if (auto* b = group_->button(page)) b->setChecked(true);
}

QToolButton* NavBar::button(int page) const { return qobject_cast<QToolButton*>(group_->button(page)); }

namespace {
QString dotLine(const QString& text, const QColor& dot) {
    return QString("<span style='color:%1; font-size:10pt'>●</span> <span style='color:%2; font-size:8pt'>%3</span>")
        .arg(dot.name(), Theme::muted().name(), text.toHtmlEscaped());
}
}  // namespace

void NavBar::setTargetState(const QString& text, bool ok) {
    if (target_) target_->setText(dotLine(text, ok ? Theme::ok() : Theme::warn()));
}

void NavBar::setRunState(const QString& text, const QColor& color) {
    if (run_) run_->setText(dotLine(text, color));
}

// ---- Toolstrip

Toolstrip::Toolstrip(QWidget* parent) : QWidget(parent) {
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    auto* top = new QHBoxLayout;
    top->setContentsMargins(6, 0, 6, 0);
    top->setSpacing(0);
    menuRow_ = new QWidget;
    auto* ml = new QHBoxLayout(menuRow_);
    ml->setContentsMargins(0, 0, 8, 0);
    ml->setSpacing(0);
    tabs_ = new QTabBar;
    tabs_->setObjectName("stripTabs");
    tabs_->setDrawBase(false);
    tabs_->setExpanding(false);
    top->addWidget(menuRow_);
    top->addWidget(tabs_);
    top->addStretch(1);
    pages_ = new QStackedWidget;
    lay->addLayout(top);
    lay->addWidget(pages_);
    connect(tabs_, &QTabBar::currentChanged, pages_, &QStackedWidget::setCurrentIndex);
    connect(tabs_, &QTabBar::tabBarClicked, this, [this](int i) {
        if (collapsed_ && i == tabs_->currentIndex()) setCollapsed(false);
    });
    connect(tabs_, &QTabBar::tabBarDoubleClicked, this, [this] { setCollapsed(!collapsed_); });
    tabs_->setToolTip("Double-click a tab to collapse or expand the toolstrip");
}

void Toolstrip::addMenu(const QString& title, QMenu* menu) {
    // Keyboard access like a menu bar (verification F-033): Alt + the title's first letter opens
    // it (a '&' mnemonic), F10 opens the first menu; the arrow keys then move inside the menus.
    auto* b = new QToolButton;
    b->setText(title.contains('&') ? title : "&" + title);
    b->setAccessibleName(QString(title).remove('&'));
    if (menuButtons_.isEmpty()) {
        auto* f10 = new QShortcut(QKeySequence(Qt::Key_F10), this);
        f10->setContext(Qt::WindowShortcut);
        connect(f10, &QShortcut::activated, b, &QToolButton::showMenu);
    }
    menuButtons_.push_back(b);
    b->setMenu(menu);
    b->setPopupMode(QToolButton::InstantPopup);
    b->setStyleSheet(QString("QToolButton { border: none; padding: 5px 10px; color: %1; }"
                             "QToolButton:hover { color: %2; background: %3; border-radius: 4px; }"
                             "QToolButton::menu-indicator { image: none; width: 0; }")
                         .arg(Theme::muted().name(), Theme::text().name(), Theme::raised().name()));
    menuRow_->layout()->addWidget(b);
}

int Toolstrip::addTab(const QString& name) {
    auto* page = new QWidget;
    auto* l = new QHBoxLayout(page);
    l->setContentsMargins(8, 2, 8, 2);
    l->setSpacing(0);
    l->addStretch(1);
    pages_->addWidget(page);
    return tabs_->addTab(name);
}

QWidget* Toolstrip::addGroup(int tab, const QString& caption) {
    auto* page = pages_->widget(tab);
    auto* l = static_cast<QHBoxLayout*>(page->layout());
    if (l->count() > 1) {  // separator before every group but the first
        auto* sep = new QFrame;
        sep->setProperty("role", "stripSeparator");
        sep->setFixedWidth(1);
        sep->setMinimumHeight(48);
        l->insertSpacing(l->count() - 1, 6);
        l->insertWidget(l->count() - 1, sep);
        l->insertSpacing(l->count() - 1, 6);
    }
    auto* g = new QWidget;
    auto* gl = new QVBoxLayout(g);
    gl->setContentsMargins(0, 0, 0, 0);
    gl->setSpacing(0);
    auto* row = new QHBoxLayout;
    row->setSpacing(2);
    gl->addLayout(row);
    auto* cap = new QLabel(caption);
    cap->setProperty("role", "caption");
    cap->setAlignment(Qt::AlignCenter);
    gl->addWidget(cap);
    l->insertWidget(l->count() - 1, g);
    return g;
}

QToolButton* Toolstrip::addButton(QWidget* group, const QString& icon, const QString& text, const QString& tip) {
    auto* b = new QToolButton;
    b->setProperty("strip", true);
    b->setText(text);
    b->setToolTip(tip.isEmpty() ? text : text + "\n" + tip);
    b->setIcon(Icons::get(icon));
    b->setIconSize(QSize(20, 20));
    b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    b->setMinimumWidth(54);
    b->setFont(Theme::uiFont(8));
    b->setObjectName("strip_" + text);
    static_cast<QHBoxLayout*>(static_cast<QVBoxLayout*>(group->layout())->itemAt(0)->layout())->addWidget(b);
    byText_.insert(text, b);
    return b;
}

void Toolstrip::setCurrentTab(int tab) { tabs_->setCurrentIndex(tab); }
int Toolstrip::currentTab() const { return tabs_->currentIndex(); }
int Toolstrip::tabCount() const { return tabs_->count(); }
QString Toolstrip::tabName(int tab) const { return tabs_->tabText(tab); }

void Toolstrip::setCollapsed(bool collapsed) {
    collapsed_ = collapsed;
    pages_->setVisible(!collapsed);
}

QToolButton* Toolstrip::button(const QString& text) const { return byText_.value(text, nullptr); }
QList<QToolButton*> Toolstrip::buttons() const { return byText_.values(); }

}  // namespace studio
