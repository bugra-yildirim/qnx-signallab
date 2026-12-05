#pragma once

// Main window: the workbench shell (docs/adr/001-ui-shell.md) around the pages — toolstrip,
// navigation, Browser and Console docks, status bar.

#include <QMainWindow>

class QDockWidget;
class QLabel;
class QMenu;
class QStackedWidget;
class QToolButton;

namespace studio {

class ComparePage;
class ConsoleView;
class FilterPage;
class LearnerPage;
class LivePage;
class NavBar;
class PinsPage;
class PipelinePage;
class ProjectBrowser;
class PythonEditor;
class QnxPage;
class StartPage;
class Project;
class TargetPage;
class Toolstrip;
class TutorialPanel;
class WorkspacePage;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();

    // Same order as the pages in the stack; Learner came later, so it is last (no Ctrl+number).
    enum Page { Start = 0, Workspace, Pipeline, Filters, Pins, Live, Compare, Qnx, Target, Learner };
    enum StripTab { HomeTab = 0, PipelineTab, AnalyzeTab, LiveTab };

    Project* project() const { return project_; }
    PipelinePage* pipelinePage() const { return pipeline_; }
    WorkspacePage* workspacePage() const { return workspace_; }
    LivePage* livePage() const { return live_; }
    FilterPage* filterPage() const { return filters_; }
    PinsPage* pinsPage() const { return pins_; }
    ComparePage* comparePage() const { return compare_; }
    QnxPage* qnxPage() const { return qnx_; }
    TargetPage* targetPage() const { return target_; }
    StartPage* startPage() const { return start_; }
    LearnerPage* learnerPage() const { return learner_; }
    Toolstrip* toolstrip() const { return strip_; }
    NavBar* navBar() const { return nav_; }
    ProjectBrowser* browser() const { return browser_; }
    ConsoleView* console() const { return console_; }
    QDockWidget* browserDock() const { return browserDock_; }
    QDockWidget* consoleDock() const { return consoleDock_; }
    PythonEditor* pythonEditor() const { return pyEditor_; }
    QDockWidget* pythonDock() const { return pyDock_; }
    TutorialPanel* tutorialPanel() const { return tutorial_; }
    QDockWidget* tutorialDock() const { return tutorialDock_; }
    void startTutorial(const QString& id);
    void importOnnx();  // file dialog, then an ml.onnx block after the selected one
    void showTutorials();  // the tutorial panel with the list

    void showPage(int index);
    int currentPage() const;
    void setCaption(const QString& text);  // banner above the pages (demo mode); "" hides it
    bool openExample(const QString& fileName);
    // As the Start page does: asks to save changes, opens the example (with its recording for
    // fan_monitor) and shows the Pipeline page.
    bool loadExample(const QString& fileName);
    QString lastExample() const { return lastExample_; }
    int examplesOpened() const { return examplesOpened_; }
    bool targetOk() const { return targetOk_; }
    // Opens examples/recordings/fan_bearing_wear.csv in the Workspace if it is there.
    void openExampleRecording();
    void selectBlock(const QString& id);  // shows the Pipeline page with that block selected

    static QString examplesDir();
    bool openProjectPath(const QString& path);  // a .slproj project or a pipeline file
    // About: versions of Studio, the runtime, Qt, the pipeline format and the licences
    static QString aboutText();
    void showAbout();
    // Windows: .slproj files open with this Studio (per user). Returns "" or the error.
    static QString registerFileTypes();

protected:
    void closeEvent(QCloseEvent* e) override;
    void showEvent(QShowEvent* e) override;

private:
    void buildMenus();
    void buildToolstrip();
    void updateActions();
    void updateTitle();
    bool maybeSave();
    void newProject();
    void openProject();
    void startDemo(bool onQnx);
    bool save(bool saveAs);
    void pythonMenu(QMenu* m);

    Project* project_;
    NavBar* nav_;
    Toolstrip* strip_;
    QStackedWidget* stack_;
    WorkspacePage* workspace_;
    PipelinePage* pipeline_;
    LivePage* live_;
    FilterPage* filters_;
    PinsPage* pins_;
    ComparePage* compare_;
    QnxPage* qnx_;
    TargetPage* target_;
    StartPage* start_;
    LearnerPage* learner_;
    ProjectBrowser* browser_;
    ConsoleView* console_;
    QDockWidget* browserDock_;
    QDockWidget* consoleDock_;
    PythonEditor* pyEditor_;
    QDockWidget* pyDock_;
    TutorialPanel* tutorial_;
    QDockWidget* tutorialDock_;
    QString lastExample_;
    int examplesOpened_ = 0;
    QMenu *fileMenu_, *viewMenu_, *helpMenu_;
    bool demoRunning_ = false;
    bool targetOk_ = false;
    bool firstShow_ = true;
    QLabel* targetStatus_;
    QToolButton* errorBadge_ = nullptr;  // "N errors" in the status bar, opens the console
    int unseenErrors_ = 0;
    void showPreferences();

public:
    // File → Import recording / a file dropped on the window: a SignalLab recording opens in
    // the Workspace; anything else goes through the import dialog first.
    void importRecording(const QString& path);

protected:
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    QMenu* editMenu_ = nullptr;
    QLabel* caption_;
};

}  // namespace studio
