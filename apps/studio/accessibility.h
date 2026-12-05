#pragma once

// Accessible names (docs/UPDATE_PACK.md, U30): screen readers announce a control by its accessible
// name. Buttons with text have one; combo boxes, spin boxes, text fields, lists and the custom
// drawn views do not, unless a label is their buddy. nameControls() gives each such control the
// name a sighted user reads next to it: a buddy label, the label before it in its row, its tool
// tip or placeholder. Custom views set their own names.

#include <QStringList>

class QApplication;
class QWidget;

namespace studio {

// Names every unnamed control under `root`; returns how many it named.
int nameControls(QWidget* root);

// Keeps every window named: nameControls() after widgets are shown.
void installAccessibleNames(QApplication& app);

// Controls under `root` a screen reader would announce without a name ("Class (objectName)").
QStringList unnamedControls(QWidget* root);
int controlCount(QWidget* root);  // the controls unnamedControls() looks at

}  // namespace studio
