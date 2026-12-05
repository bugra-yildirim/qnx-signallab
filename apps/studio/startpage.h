#pragma once

// Start page: what SignalLab is, the examples, recent projects, the target's state and the
// guided demo, one click each.

#include <QStringList>
#include <QWidget>

class QLabel;
class QGridLayout;
class QVBoxLayout;

namespace studio {

class StartPage : public QWidget {
    Q_OBJECT
public:
    explicit StartPage(QWidget* parent = nullptr);

    // Most recent first, at most 6; stored per user (QSettings).
    static QStringList recentProjects();
    static void addRecentProject(const QString& path);

public slots:
    void refreshRecent();
    void setTargetStatus(const QString& text, bool ok);
    void refreshTutorials();

signals:
    void openExample(const QString& fileName);
    void openProjectFile(const QString& path);
    void openProjectDialog();
    void startDemo(bool onQnx);
    void goToPage(int page);
    void startTutorial(const QString& id);

private:
    QVBoxLayout* recentList_;
    QGridLayout* tutorials_;
    QLabel* target_;
};

}  // namespace studio
