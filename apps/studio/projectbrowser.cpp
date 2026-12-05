#include "projectbrowser.h"

#include "icons.h"
#include "mainwindow.h"
#include "project.h"
#include "pythonblocks.h"
#include "theme.h"

#include "signallab/blocks/builtin.hpp"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHeaderView>
#include <QStandardPaths>

#include <algorithm>
#include <map>

namespace studio {

namespace {
enum Role { KindRole = Qt::UserRole, PayloadRole };
}

ProjectBrowser::ProjectBrowser(Project* project, QWidget* parent) : QTreeWidget(parent), project_(project) {
    setObjectName("browser");
    setHeaderHidden(true);
    setIndentation(14);
    setIconSize(QSize(16, 16));
    setUniformRowHeights(true);
    setExpandsOnDoubleClick(false);
    connect(this, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* it) { activate(it); });
    connect(project_, &Project::pipelineChanged, this, &ProjectBrowser::refresh);
    connect(project_, &Project::learnedChanged, this, &ProjectBrowser::refresh);
    connect(project_, &Project::loaded, this, &ProjectBrowser::refresh);
    refresh();
}

QTreeWidgetItem* ProjectBrowser::addSection(const QString& name, const QString& icon) {
    auto* s = new QTreeWidgetItem(this, QStringList(name));
    s->setIcon(0, Icons::get(icon, Theme::faint()));
    QFont f = Theme::uiFont(7.5, QFont::Bold);
    s->setFont(0, f);
    s->setForeground(0, Theme::faint());
    s->setFlags(Qt::ItemIsEnabled);
    s->setData(0, KindRole, "section");
    return s;
}

QTreeWidgetItem* ProjectBrowser::section(const QString& name) const {
    for (int i = 0; i < topLevelItemCount(); ++i) {
        if (topLevelItem(i)->text(0) == name) return topLevelItem(i);
    }
    return nullptr;
}

void ProjectBrowser::refresh() {
    // Keep which sections and categories are open across refreshes.
    std::map<QString, bool> open;
    for (QTreeWidgetItemIterator it(this); *it; ++it) open[(*it)->data(0, KindRole).toString() + (*it)->text(0)] = (*it)->isExpanded();
    clear();
    auto item = [](QTreeWidgetItem* parent, const QString& text, const QString& icon, const QColor& c, const QString& kind,
                   const QString& payload, const QString& tip = QString()) {
        auto* it = new QTreeWidgetItem(parent, QStringList(text));
        it->setIcon(0, Icons::get(icon, c));
        it->setData(0, KindRole, kind);
        it->setData(0, PayloadRole, payload);
        if (!tip.isEmpty()) it->setToolTip(0, tip);
        return it;
    };

    // Project
    auto* proj = addSection("PROJECT", "pipeline");
    const int blocks = static_cast<int>(project_->pipeline()["blocks"].size());
    item(proj, QString("%1%2").arg(project_->name(), project_->modified() ? " *" : ""), "pipeline", Theme::signal(), "page",
         QString::number(MainWindow::Pipeline), QString("%1 blocks; double-click to edit").arg(blocks));

    // Example pipelines
    auto* pipes = addSection("PIPELINES", "folder");
    const QString ex = MainWindow::examplesDir();
    if (!ex.isEmpty()) {
        for (const QString& f : QDir(ex).entryList({"*.slpipe.json"}, QDir::Files, QDir::Name)) {
            item(pipes, QString(f).remove(".slpipe.json"), "pipeline", Theme::muted(), "pipeline", f, "Example pipeline: double-click to open");
        }
    }

    // Recordings: the examples and the latest ones recorded from Live
    auto* recs = addSection("RECORDINGS", "recording");
    QFileInfoList files;
    if (!ex.isEmpty()) files += QDir(QDir(ex).filePath("recordings")).entryInfoList({"*.csv"}, QDir::Files, QDir::Name);
    const QString mine = QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath("SignalLab/recordings");
    QFileInfoList recorded = QDir(mine).entryInfoList({"*.csv"}, QDir::Files, QDir::Time);
    while (recorded.size() > 8) recorded.removeLast();
    files += recorded;
    for (const QFileInfo& fi : files) {
        item(recs, fi.completeBaseName(), "recording", Theme::muted(), "recording", fi.absoluteFilePath(),
             QString("%1 · %2 kB; double-click to open in the Workspace").arg(fi.fileName()).arg(fi.size() / 1024));
    }
    if (files.isEmpty()) item(recs, "No recordings yet", "clock", Theme::faint(), "none", QString());

    // Block catalogue
    auto* cat = addSection("BLOCKS", "block");
    const auto catalog = signallab::blocks::builtin_registry().catalog_json();
    std::map<QString, QTreeWidgetItem*> cats;
    for (const QString& c : {"Source", "Filter", "Analysis", "Features", "Detect", "AI", "Prognosis", "Output"}) {
        cats[c] = item(cat, c, "folder", Theme::category(c), "category", c);
    }
    for (const auto& b : catalog["blocks"]) {
        const QString c = QString::fromStdString(b.value("category", "Other"));
        if (!cats.count(c)) cats[c] = item(cat, c, "folder", Theme::category(c), "category", c);
        item(cats[c], QString::fromStdString(b.value("title", "")), "block", Theme::category(c), "block",
             QString::fromStdString(b["id"].get<std::string>()),
             QString::fromStdString(b["id"].get<std::string>() + "\n" + b.value("description", "")) +
                 "\nDouble-click to add it after the selected block.");
    }

    for (const auto& f : python::blockFiles()) {
        const QString title = f.block.is_object() ? QString::fromStdString(f.block.value("title", "")) : f.name;
        item(cats["AI"], title + (f.example ? "" : "  (mine)"), "learn", Theme::category("AI"), "pyblock", f.path,
             f.name + "\nPython block: double-click to add it after the selected block.");
    }
    // Trained ONNX models shipped with the examples (any other: PIPELINE > ONNX)
    for (const QFileInfo& fi : QDir(QDir(MainWindow::examplesDir()).filePath("models")).entryInfoList({"*.onnx"}, QDir::Files, QDir::Name)) {
        item(cats["AI"], fi.completeBaseName() + "  (ONNX)", "learn", Theme::category("AI"), "onnx", fi.absoluteFilePath(),
             fi.fileName() + "\nTrained ONNX model: double-click to add it after the selected block.");
    }

    // Learned models of the project
    auto* models = addSection("MODELS", "learn");
    const auto& learned = project_->learned();
    for (auto it = learned.begin(); it != learned.end(); ++it) {
        item(models, QString::fromStdString(it.key()) + "  · learned baseline", "learn", Theme::warn(), "model",
             QString::fromStdString(it.key()), "Learned from healthy data; double-click to show the block");
    }
    if (learned.empty()) item(models, "Nothing learned yet", "learn", Theme::faint(), "none", QString(), "Pipeline → Learn baseline");

    // Targets
    auto* targets = addSection("TARGETS", "link");
    item(targets, targetText_, "server", targetOk_ ? Theme::ok() : Theme::warn(), "page", QString::number(MainWindow::Target),
         "QNX 8.0 in VirtualBox; double-click for the target settings");
    item(targets, "Windows simulator", "monitor", Theme::ok(), "page", QString::number(MainWindow::Live),
         "The same runtime on Windows with the simulated board");

    // Sections open; block categories closed unless they were open
    for (QTreeWidgetItemIterator it(this); *it; ++it) {
        const QString key = (*it)->data(0, KindRole).toString() + (*it)->text(0);
        const bool isSection = (*it)->data(0, KindRole).toString() == "section";
        (*it)->setExpanded(open.count(key) ? open[key] : isSection);
    }
}

void ProjectBrowser::setTargetStatus(const QString& text, bool ok) {
    targetText_ = text;
    targetOk_ = ok;
    refresh();
}

void ProjectBrowser::activate(QTreeWidgetItem* it) {
    const QString kind = it->data(0, KindRole).toString(), payload = it->data(0, PayloadRole).toString();
    if (kind == "section" || kind == "category") it->setExpanded(!it->isExpanded());
    else if (kind == "pipeline") emit openPipeline(payload);
    else if (kind == "recording") emit openRecording(payload);
    else if (kind == "block") emit insertBlock(payload);
    else if (kind == "pyblock") emit insertPythonBlock(payload);
    else if (kind == "onnx") emit insertOnnxModel(payload);
    else if (kind == "model") emit showBlock(payload);
    else if (kind == "page") emit showPage(payload.toInt());
}

}  // namespace studio
