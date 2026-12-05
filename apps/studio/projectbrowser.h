#pragma once

// Browser dock: the objects of the workbench — the project, example pipelines, recordings,
// the block catalogue, learned models and targets. Double-click acts on an object.

#include <QTreeWidget>

namespace studio {

class Project;

class ProjectBrowser : public QTreeWidget {
    Q_OBJECT
public:
    ProjectBrowser(Project* project, QWidget* parent = nullptr);
    QTreeWidgetItem* section(const QString& name) const;  // PROJECT, PIPELINES, RECORDINGS, BLOCKS, MODELS, TARGETS

public slots:
    void refresh();
    void setTargetStatus(const QString& text, bool ok);

signals:
    void openPipeline(const QString& fileName);   // an example in examples/
    void openRecording(const QString& path);
    void insertBlock(const QString& type);
    void insertPythonBlock(const QString& path);
    void insertOnnxModel(const QString& path);
    void showBlock(const QString& id);
    void showPage(int page);

private:
    void activate(QTreeWidgetItem* item);
    QTreeWidgetItem* addSection(const QString& name, const QString& icon);

    Project* project_;
    QString targetText_ = "QNX 8.0 target";
    bool targetOk_ = false;
};

}  // namespace studio
