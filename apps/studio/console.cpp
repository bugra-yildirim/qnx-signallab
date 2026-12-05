#include "console.h"

#include "applog.h"
#include "theme.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QMenu>
#include <QThread>

namespace studio {

void postConsole(ConsoleLevel level, const QString& text) {
    if (text.trimmed().isEmpty()) return;
    ConsoleHub* hub = ConsoleHub::instance();
    if (QThread::currentThread() != hub->thread()) {
        QMetaObject::invokeMethod(hub, [hub, level, text] { hub->add(level, text); }, Qt::QueuedConnection);
        return;
    }
    hub->add(level, text);
}

ConsoleHub* ConsoleHub::instance() {
    static ConsoleHub* hub = [] {
        auto* h = new ConsoleHub;
        if (QCoreApplication::instance()) h->moveToThread(QCoreApplication::instance()->thread());
        return h;
    }();
    return hub;
}

void ConsoleHub::add(ConsoleLevel level, const QString& text) {
    // The same message twice in a row (e.g. a repeated status) is shown once.
    if (!history_.isEmpty() && history_.back().text == text && history_.back().level == level) return;
    static const char* const kLevel[] = {"info", "ok", "warning", "error", "alarm"};
    applog::write(kLevel[static_cast<int>(level)], text);
    Line l{QDateTime::currentDateTime().toString("HH:mm:ss"), text, level};
    history_.push_back(l);
    if (history_.size() > 2000) history_.removeFirst();
    emit posted(l);
}

ConsoleView::ConsoleView(QWidget* parent) : QPlainTextEdit(parent) {
    setObjectName("console");
    setReadOnly(true);
    setMaximumBlockCount(2000);
    setLineWrapMode(QPlainTextEdit::WidgetWidth);
    setFont(Theme::monoFont(9));
    for (const auto& l : ConsoleHub::instance()->history()) append(l);
    connect(ConsoleHub::instance(), &ConsoleHub::posted, this, &ConsoleView::append);
    setContextMenuPolicy(Qt::CustomContextMenu);
    connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QMenu* m = createStandardContextMenu();
        m->addSeparator();
        m->addAction("Clear", this, &QPlainTextEdit::clear);
        m->exec(mapToGlobal(pos));
        delete m;
    });
}

void ConsoleView::append(const ConsoleHub::Line& line) {
    QColor c;
    QString tag;
    switch (line.level) {
    case ConsoleLevel::Info: c = Theme::text(); tag = "   "; break;
    case ConsoleLevel::Good: c = Theme::ok(); tag = " ✓ "; break;
    case ConsoleLevel::Warn: c = Theme::warn(); tag = " ! "; break;
    case ConsoleLevel::Error: c = Theme::alarm(); tag = " ✗ "; break;
    case ConsoleLevel::Alarm: c = Theme::alarm(); tag = " ▲ "; break;
    }
    appendHtml(QString("<span style='color:%1'>%2</span><span style='color:%3'>%4%5</span>")
                   .arg(Theme::faint().name(), line.time, c.name(), tag.toHtmlEscaped(), line.text.toHtmlEscaped()));
}

}  // namespace studio
