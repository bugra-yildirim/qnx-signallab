#include "accessibility.h"

#include <QAbstractButton>
#include <QApplication>
#include <QEvent>
#include <QTimer>
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QComboBox>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QGroupBox>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabWidget>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSlider>
#include <QTextEdit>
#include <QWidget>

#include <set>

namespace studio {

namespace {

bool isControl(const QWidget* w) {
    return qobject_cast<const QAbstractButton*>(w) || qobject_cast<const QComboBox*>(w) || qobject_cast<const QAbstractSpinBox*>(w) ||
           qobject_cast<const QLineEdit*>(w) || qobject_cast<const QPlainTextEdit*>(w) || qobject_cast<const QTextEdit*>(w) ||
           qobject_cast<const QAbstractItemView*>(w) || qobject_cast<const QSlider*>(w) || w->property("a11yView").toBool();
}

// Parts of other widgets (the line edit of a combo or spin box, a view's viewport, scroll bars)
// are named through their owner.
bool isPart(const QWidget* w) {
    // up to two levels: a combo box's popup list sits in a private container inside the combo
    for (const QWidget* p = w->parentWidget(), *q = p ? p->parentWidget() : nullptr; p; p = q, q = nullptr) {
        if (qobject_cast<const QComboBox*>(p) || qobject_cast<const QAbstractSpinBox*>(p) || qobject_cast<const QAbstractItemView*>(p)) return true;
    }
    return false;
}

QString plain(QString t) {
    t.remove(QChar('&'));
    t = t.trimmed();
    if (t.endsWith(':')) t.chop(1);
    return t.section('\n', 0, 0).left(80);
}

bool hasName(const QWidget* w, const std::set<const QWidget*>& buddies) {
    if (!w->accessibleName().trimmed().isEmpty() || buddies.count(w)) return true;
    if (const auto* b = qobject_cast<const QAbstractButton*>(w)) return !plain(b->text()).isEmpty();
    return false;
}

std::set<const QWidget*> buddiesOf(QWidget* root) {
    std::set<const QWidget*> b;
    for (auto* l : root->findChildren<QLabel*>()) {
        if (l->buddy()) b.insert(l->buddy());
    }
    return b;
}

// The label right before `w` in the layout that holds it ("Show [combo]", "Run on [combo]").
QString labelBefore(QWidget* w) {
    QWidget* parent = w->parentWidget();
    if (!parent) return {};
    for (QLayout* lay : parent->findChildren<QLayout*>()) {
        const int i = lay->indexOf(w);
        if (i <= 0) continue;
        for (int k = i - 1; k >= 0; --k) {
            QWidget* prev = lay->itemAt(k) ? lay->itemAt(k)->widget() : nullptr;
            if (!prev) continue;
            if (auto* l = qobject_cast<QLabel*>(prev)) return plain(l->text());
            break;
        }
    }
    return {};
}

// What frames the control: the title of its group box, dock or tab.
QString contextName(QWidget* w) {
    QWidget* child = w;
    for (QWidget* p = w->parentWidget(); p; child = p, p = p->parentWidget()) {
        if (auto* g = qobject_cast<QGroupBox*>(p)) {
            if (!plain(g->title()).isEmpty()) return plain(g->title());
        }
        if (auto* d = qobject_cast<QDockWidget*>(p)) {
            if (!plain(d->windowTitle()).isEmpty()) return plain(d->windowTitle());
        }
        if (auto* sw = qobject_cast<QStackedWidget*>(p)) {
            if (auto* tw = qobject_cast<QTabWidget*>(sw->parentWidget())) {
                const int i = tw->indexOf(child);
                if (i >= 0) return plain(tw->tabText(i));
            }
        }
        if (!p->accessibleName().isEmpty()) return p->accessibleName();
    }
    return {};
}

}  // namespace

int nameControls(QWidget* root) {
    const auto buddies = buddiesOf(root);
    int named = 0;
    for (QWidget* w : root->findChildren<QWidget*>()) {
        if (!isControl(w) || isPart(w) || hasName(w, buddies)) continue;
        QString name = labelBefore(w);
        if (name.isEmpty()) name = plain(w->toolTip().section(". ", 0, 0).section(": ", 0, 0));
        if (name.isEmpty()) {
            if (auto* e = qobject_cast<QLineEdit*>(w)) name = plain(e->placeholderText());
            else if (auto* p = qobject_cast<QPlainTextEdit*>(w)) name = plain(p->placeholderText());
        }
        if (name.isEmpty()) {
            if (auto* b = qobject_cast<QAbstractButton*>(w)) name = plain(b->toolTip());
        }
        if (name.isEmpty()) {
            if (auto* sp = qobject_cast<QAbstractSpinBox*>(w)) {
                QString t;
                if (auto* i = qobject_cast<QSpinBox*>(sp)) t = i->prefix() + i->suffix();
                else if (auto* d = qobject_cast<QDoubleSpinBox*>(sp)) t = d->prefix() + d->suffix();
                name = plain(t);
            }
        }
        if (name.isEmpty() && QString(w->metaObject()->className()) == "QToolBarExtension") name = "More";
        if (name.isEmpty() && !w->windowTitle().isEmpty()) name = plain(w->windowTitle());
        if (name.isEmpty()) name = contextName(w);
        if (name.isEmpty()) continue;
        w->setAccessibleName(name);
        ++named;
    }
    return named;
}

QStringList unnamedControls(QWidget* root) {
    const auto buddies = buddiesOf(root);
    QStringList out;
    for (QWidget* w : root->findChildren<QWidget*>()) {
        if (!isControl(w) || isPart(w) || hasName(w, buddies)) continue;
        QStringList chain;  // where it is: the named ancestors, nearest first
        for (const QWidget* p = w->parentWidget(); p && chain.size() < 4; p = p->parentWidget()) {
            if (!p->objectName().isEmpty() && !p->objectName().startsWith("qt_")) chain << p->objectName();
            else if (QString(p->metaObject()->className()).startsWith("studio::")) chain << p->metaObject()->className();
        }
        const QString where = chain.join(" < ");
        out << QString("%1 '%2' in %3").arg(w->metaObject()->className(), w->objectName(), where);
    }
    return out;
}

int controlCount(QWidget* root) {
    int n = 0;
    for (QWidget* w : root->findChildren<QWidget*>()) n += isControl(w) && !isPart(w) ? 1 : 0;
    return n;
}

void installAccessibleNames(QApplication& app) {
    // Names controls whenever widgets are shown, once per turn of the event loop
    class Filter : public QObject {
    public:
        using QObject::QObject;
        bool eventFilter(QObject* o, QEvent* e) override {
            if (e->type() == QEvent::Show && o->isWidgetType() && !pending_) {
                pending_ = true;
                QTimer::singleShot(0, this, [this] {
                    pending_ = false;
                    for (QWidget* top : QApplication::topLevelWidgets()) nameControls(top);
                });
            }
            return false;
        }

    private:
        bool pending_ = false;
    };
    app.installEventFilter(new Filter(&app));
}

}  // namespace studio
