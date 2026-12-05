#pragma once

// The Raspberry Pi 40-pin header (physical layout, BCM GPIO numbers) with live pin states.

#include <QColor>
#include <QMap>
#include <QString>
#include <QWidget>

namespace studio {

class PinHeader : public QWidget {
    Q_OBJECT
public:
    struct Role {
        QString label;
        QColor color;
    };

    explicit PinHeader(QWidget* parent = nullptr);

    // Physical header pin (1..40) of a BCM GPIO number, or -1.
    static int physicalPin(int gpio);

    void setRoles(const QMap<int, Role>& rolesByGpio);
    // 28 characters '0'/'1' for GPIO0..27 (board status "pins"); empty = unknown.
    void setStates(const QString& pins);

    QSize sizeHint() const override { return {330, 360}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QMap<int, Role> roles_;
    QString states_;
};

}  // namespace studio
