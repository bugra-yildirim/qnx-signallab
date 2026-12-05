#include "pythoneditor.h"

#include "console.h"
#include "project.h"
#include "pythonblocks.h"
#include "theme.h"

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSyntaxHighlighter>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

namespace studio {

using nlohmann::json;

namespace {

class PythonHighlighter : public QSyntaxHighlighter {
public:
    explicit PythonHighlighter(QTextDocument* doc) : QSyntaxHighlighter(doc) {
        auto fmt = [](const QColor& c, bool bold = false, bool italic = false) {
            QTextCharFormat f;
            f.setForeground(c);
            if (bold) f.setFontWeight(QFont::DemiBold);
            f.setFontItalic(italic);
            return f;
        };
        const QStringList kw = {"and", "as", "assert", "break", "class", "continue", "def", "del", "elif", "else", "except",
                                "False", "finally", "for", "from", "global", "if", "import", "in", "is", "lambda", "None",
                                "nonlocal", "not", "or", "pass", "raise", "return", "True", "try", "while", "with", "yield"};
        rules_.push_back({QRegularExpression("\\b(" + kw.join('|') + ")\\b"), fmt(Theme::purple(), true)});
        rules_.push_back({QRegularExpression("\\bself\\b"), fmt(Theme::target(), false, true)});
        rules_.push_back({QRegularExpression("\\b[0-9]+(\\.[0-9]*)?([eE][-+]?[0-9]+)?\\b"), fmt(Theme::warn())});
        rules_.push_back({QRegularExpression("@[A-Za-z_][A-Za-z0-9_.]*"), fmt(Theme::signal(), true)});
        rules_.push_back({QRegularExpression("\\b(Param|block)\\b"), fmt(Theme::signal())});
        rules_.push_back({QRegularExpression("\"[^\"\\\\]*(\\\\.[^\"\\\\]*)*\"|'[^'\\\\]*(\\\\.[^'\\\\]*)*'"), fmt(Theme::ok())});
        rules_.push_back({QRegularExpression("#[^\n]*"), fmt(Theme::faint(), false, true)});
        doc_ = fmt(Theme::ok());
    }

protected:
    void highlightBlock(const QString& text) override {
        for (const auto& r : rules_) {
            auto it = r.re.globalMatch(text);
            while (it.hasNext()) {
                const auto m = it.next();
                setFormat(static_cast<int>(m.capturedStart()), static_cast<int>(m.capturedLength()), r.format);
            }
        }
        // Triple-quoted strings (docstrings) across lines
        setCurrentBlockState(0);
        int start = previousBlockState() == 1 ? 0 : static_cast<int>(text.indexOf("\"\"\""));
        int offset = previousBlockState() == 1 ? 0 : 3;
        while (start >= 0) {
            const int end = static_cast<int>(text.indexOf("\"\"\"", start + offset));
            const int len = end < 0 ? static_cast<int>(text.length()) - start : end - start + 3;
            if (end < 0) setCurrentBlockState(1);
            setFormat(start, len, doc_);
            start = end < 0 ? -1 : static_cast<int>(text.indexOf("\"\"\"", end + 3));
            offset = 3;
        }
    }

private:
    struct Rule {
        QRegularExpression re;
        QTextCharFormat format;
    };
    std::vector<Rule> rules_;
    QTextCharFormat doc_;
};

}  // namespace

PythonEditor::PythonEditor(Project* project, QWidget* parent) : QWidget(parent), project_(project) {
    title_ = new QLabel("No Python block open. Select one on the Pipeline page and press Edit code.");
    title_->setProperty("role", "hint");
    title_->setWordWrap(true);
    edit_ = new QPlainTextEdit;
    edit_->setObjectName("pythonCode");
    edit_->setFont(Theme::monoFont(9.5));
    edit_->setLineWrapMode(QPlainTextEdit::NoWrap);
    edit_->setTabStopDistance(4 * QFontMetricsF(edit_->font()).horizontalAdvance(' '));
    new PythonHighlighter(edit_->document());
    status_ = new QLabel;
    status_->setWordWrap(true);
    apply_ = new QPushButton("Apply");
    apply_->setProperty("accent", true);
    apply_->setToolTip("Use this code for the block (Python reads its settings); then Train on the Pipeline page");
    revert_ = new QPushButton("Revert");
    external_ = new QPushButton("Open in external editor");
    external_->setToolTip("Edit in your own editor (e.g. VS Code); saving there updates this view");
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(apply_);
    buttons->addWidget(revert_);
    buttons->addStretch(1);
    buttons->addWidget(external_);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(6, 6, 6, 6);
    lay->addWidget(title_);
    lay->addWidget(edit_, 1);
    lay->addWidget(status_);
    lay->addLayout(buttons);
    watcher_ = new QFileSystemWatcher(this);
    connect(watcher_, &QFileSystemWatcher::fileChanged, this, [this](const QString& path) {
        QFile f(path);
        if (f.open(QIODevice::ReadOnly)) {
            const QString text = QString::fromUtf8(f.readAll());
            if (!text.isEmpty() && text != code()) {
                setCode(text);
                status_->setText("Updated from the external editor; Apply to use it.");
            }
        }
        if (!watcher_->files().contains(path)) watcher_->addPath(path);  // editors that replace the file
    });
    connect(apply_, &QPushButton::clicked, this, &PythonEditor::apply);
    connect(revert_, &QPushButton::clicked, this, [this] { open(row_); });
    connect(external_, &QPushButton::clicked, this, &PythonEditor::openExternally);
    for (auto* b : {apply_, revert_, external_}) b->setEnabled(false);
}

QString PythonEditor::code() const { return edit_->toPlainText(); }
void PythonEditor::setCode(const QString& code) { edit_->setPlainText(code); }

void PythonEditor::open(int row) {
    const auto& blocks = project_->pipeline()["blocks"];
    if (row < 0 || row >= static_cast<int>(blocks.size())) return;
    const json py = blocks[row].value("params", json::object()).value("python", json::object());
    if (!py.contains("code")) return;
    row_ = row;
    name_ = QString::fromStdString(py.value("name", "block.slblock.py"));
    title_->setText(QString("<b>%1</b> · block <b>%2</b>").arg(name_.toHtmlEscaped(),
                                                             QString::fromStdString(blocks[row].value("id", "")).toHtmlEscaped()));
    title_->setTextFormat(Qt::RichText);
    setCode(QString::fromStdString(py.value("code", "")));
    status_->setText("fit() may use any Python library; it runs only here, on Windows. The trained model runs in C++ on QNX.");
    status_->setStyleSheet(QString("color:%1").arg(Theme::muted().name()));
    for (auto* b : {apply_, revert_, external_}) b->setEnabled(true);
}

void PythonEditor::apply() {
    if (row_ < 0) return;
    const QString text = code(), name = name_;
    const int row = row_;
    apply_->setEnabled(false);
    status_->setText("Reading the block through Python…");
    auto* w = new QFutureWatcher<python::Result>(this);
    connect(w, &QFutureWatcher<python::Result>::finished, this, [this, w, text, row] {
        const python::Result r = w->result();
        w->deleteLater();
        apply_->setEnabled(true);
        if (r.ok) {
            status_->setText("Applied. Train the block on the Pipeline page.");
            status_->setStyleSheet(QString("color:%1").arg(Theme::ok().name()));
            emit applied(row, text, QString::fromStdString(r.data.dump()));
        } else {
            status_->setText("Not applied: " + r.error);
            status_->setStyleSheet(QString("color:%1").arg(Theme::alarm().name()));
            postConsole(ConsoleLevel::Error, "Python block: " + r.error);
        }
    });
    w->setFuture(QtConcurrent::run([name, text] { return python::describe(name, text); }));
}

void PythonEditor::openExternally() {
    const QString dir = QDir(python::userBlocksDir()).filePath("editing");
    QDir().mkpath(dir);
    externalPath_ = QDir(dir).filePath(name_);
    QFile f(externalPath_);
    if (f.open(QIODevice::WriteOnly)) f.write(code().toUtf8());
    f.close();
    if (!watcher_->files().isEmpty()) watcher_->removePaths(watcher_->files());
    watcher_->addPath(externalPath_);
    QDesktopServices::openUrl(QUrl::fromLocalFile(externalPath_));
    status_->setText("Opened " + QFileInfo(externalPath_).fileName() + " in your editor; saving there updates this view.");
}

}  // namespace studio
