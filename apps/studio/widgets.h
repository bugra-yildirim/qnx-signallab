#pragma once

// Small reusable widgets of the Studio look (docs/adr/002-theme-tokens.md):
//   CardButton    — icon, bold title and muted description; a clickable card
//   KpiTile       — one key figure with a caption and a state colour (Live page)
//   EventTimeline — the latest events of a run as coloured chips (Live page)

#include <QColor>
#include <QPushButton>
#include <QString>
#include <QWidget>

#include <vector>

class QTimer;

namespace studio {

class CardButton : public QPushButton {
    Q_OBJECT
public:
    // text() is "title\ndetail", as for a two-line push button.
    CardButton(const QString& icon, const QString& title, const QString& detail, const QColor& accent = QColor(),
               QWidget* parent = nullptr);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override;
    void leaveEvent(QEvent*) override;

private:
    QString icon_, title_, detail_;
    QColor accent_;
    bool hover_ = false;
};

class KpiTile : public QWidget {
    Q_OBJECT
public:
    enum class State { Idle, Normal, Good, Warn, Alarm };
    explicit KpiTile(const QString& caption, QWidget* parent = nullptr);
    void set(const QString& value, const QString& detail, State state);
    void reset();
    QString caption() const { return caption_; }
    QString value() const { return value_; }
    QString detail() const { return detail_; }
    State state() const { return state_; }
    QSize sizeHint() const override { return {170, 64}; }
    QSize minimumSizeHint() const override { return {110, 60}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QString caption_, value_ = "–", detail_;
    State state_ = State::Idle;
};

class EventTimeline : public QWidget {
    Q_OBJECT
public:
    enum class Kind { Info, Fault, Alarm, Safe, Good };
    explicit EventTimeline(QWidget* parent = nullptr);
    void add(double t, const QString& text, Kind kind);
    void clear();
    int count() const { return static_cast<int>(events_.size()); }
    QString last() const { return events_.empty() ? QString() : events_.back().text; }
    QSize sizeHint() const override { return {600, 30}; }
    QSize minimumSizeHint() const override { return {200, 30}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    struct Event {
        double t;
        QString text;
        Kind kind;
    };
    std::vector<Event> events_;
};

}  // namespace studio
