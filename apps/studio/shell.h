#pragma once

// The workbench shell around the pages (docs/adr/001-ui-shell.md):
//   NavBar    — page navigation with icons, grouped (Design / Run / Setup), state at the bottom
//   Toolstrip — tabs of grouped actions (HOME, PIPELINE, ANALYZE, LIVE), File/View/Help menus

#include <QColor>
#include <QList>
#include <QMap>
#include <QString>
#include <QWidget>

class QButtonGroup;
class QLabel;
class QMenu;
class QStackedWidget;
class QTabBar;
class QToolButton;
class QVBoxLayout;

namespace studio {

class NavBar : public QWidget {
    Q_OBJECT
public:
    explicit NavBar(QWidget* parent = nullptr);
    void addGroup(const QString& title);
    void addPage(int page, const QString& icon, const QString& text, const QString& tip);
    void finish();  // stretch and the state footer
    void setCurrent(int page);
    void setTargetState(const QString& text, bool ok);
    void setRunState(const QString& text, const QColor& color);
    QToolButton* button(int page) const;

signals:
    void pageRequested(int page);

private:
    QVBoxLayout* lay_;
    QButtonGroup* group_;
    QLabel *target_ = nullptr, *run_ = nullptr;
};

class Toolstrip : public QWidget {
    Q_OBJECT
public:
    explicit Toolstrip(QWidget* parent = nullptr);
    void addMenu(const QString& title, QMenu* menu);  // left of the tabs, like a menu bar
    int addTab(const QString& name);
    QWidget* addGroup(int tab, const QString& caption);
    QToolButton* addButton(QWidget* group, const QString& icon, const QString& text, const QString& tip);
    void setCurrentTab(int tab);
    int currentTab() const;
    int tabCount() const;
    QString tabName(int tab) const;
    bool collapsed() const { return collapsed_; }
    void setCollapsed(bool collapsed);
    QToolButton* button(const QString& text) const;  // by its label (tests, demos)
    QList<QToolButton*> buttons() const;

private:
    QWidget* menuRow_;
    QTabBar* tabs_;
    QStackedWidget* pages_;
    QMap<QString, QToolButton*> byText_;
    QList<QToolButton*> menuButtons_;
    bool collapsed_ = false;
};

}  // namespace studio
