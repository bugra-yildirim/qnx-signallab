#pragma once

// Run report: one document with what the project is and what it did, for a colleague or a
// review. HTML (self-contained, images inline) or PDF. Contents, as far as they exist:
// the pipeline and what was learned, the last local run with its plot and alarms, the live
// run's indicators, the Windows = QNX comparison with per-block timing on both platforms, and
// the Learner's comparison of AI blocks.

#include <QString>

namespace studio {

class MainWindow;

namespace report {

QString html(MainWindow& w, bool forPdf = false);
// .html or .pdf by the file's extension; returns "" or the error.
QString write(MainWindow& w, const QString& path);

}  // namespace report
}  // namespace studio
