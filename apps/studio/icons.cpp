#include "icons.h"

#include "theme.h"

#include <QFile>
#include <QHash>
#include <QPainter>
#include <QSvgRenderer>

namespace studio::Icons {

namespace {

QByteArray source(const QString& name) {
    static QHash<QString, QByteArray> cache;
    auto it = cache.find(name);
    if (it != cache.end()) return *it;
    QFile f(":/icons/" + name + ".svg");
    QByteArray svg = f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    cache.insert(name, svg);
    return svg;
}

}  // namespace

QPixmap pixmap(const QString& name, int px, const QColor& color, qreal dpr) {
    QByteArray svg = source(name);
    if (svg.isEmpty()) return QPixmap();
    svg.replace("currentColor", color.name().toUtf8());
    QSvgRenderer r(svg);
    const int dev = qRound(px * dpr);
    QPixmap pm(dev, dev);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    r.render(&p);
    p.end();
    pm.setDevicePixelRatio(dpr);
    return pm;
}

QIcon get(const QString& name, const QColor& color) {
    const QColor c = color.isValid() ? color : Theme::text();
    static QHash<QString, QIcon> cache;
    const QString key = name + c.name();
    auto it = cache.find(key);
    if (it != cache.end()) return *it;
    QIcon icon;
    for (int px : {16, 18, 20, 24, 28, 32}) {
        for (qreal dpr : {1.0, 1.25, 1.5, 2.0}) {
            icon.addPixmap(pixmap(name, px, c, dpr), QIcon::Normal);
            icon.addPixmap(pixmap(name, px, Theme::faint(), dpr), QIcon::Disabled);
        }
    }
    cache.insert(key, icon);
    return icon;
}

}  // namespace studio::Icons
