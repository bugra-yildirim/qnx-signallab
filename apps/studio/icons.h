#pragma once

// SignalLab's line icons (apps/studio/icons/*.svg, made by python/tools/make_studio_icons.py),
// rendered in any colour at any size and device pixel ratio.

#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QString>

namespace studio::Icons {

// Normal state in `color`, disabled state in the theme's faint colour.
QIcon get(const QString& name, const QColor& color = QColor());
// One rendering, `px` device-independent pixels square.
QPixmap pixmap(const QString& name, int px, const QColor& color, qreal dpr = 1.0);

}  // namespace studio::Icons
