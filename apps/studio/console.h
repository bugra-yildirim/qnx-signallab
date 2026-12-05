#pragma once

// Console: one place for the messages of every page (runs, deployment, live events, dialogs).
// postConsole() can be called from any page; the Console dock shows the history.

#include <QObject>
#include <QPlainTextEdit>
#include <QString>
#include <QStringList>

namespace studio {

// Alarm: an event of the monitored machine (shown like an error, but not a software error:
// the status bar's error badge does not count it).
enum class ConsoleLevel { Info, Good, Warn, Error, Alarm };

// Adds a line to the console (GUI thread; other threads are queued to it).
void postConsole(ConsoleLevel level, const QString& text);

class ConsoleHub : public QObject {
    Q_OBJECT
public:
    static ConsoleHub* instance();
    struct Line {
        QString time, text;
        ConsoleLevel level;
    };
    const QList<Line>& history() const { return history_; }
    void add(ConsoleLevel level, const QString& text);

signals:
    void posted(const studio::ConsoleHub::Line& line);

private:
    QList<Line> history_;
};

class ConsoleView : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit ConsoleView(QWidget* parent = nullptr);
    int lines() const { return blockCount(); }

private:
    void append(const ConsoleHub::Line& line);
};

}  // namespace studio
