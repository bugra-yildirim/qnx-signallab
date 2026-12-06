#include "tutorial.h"

#include "analysis.h"
#include "filterpage.h"
#include "learnerpage.h"
#include "livepage.h"
#include "mainwindow.h"
#include "pipelinepage.h"
#include "project.h"
#include "pythonblocks.h"
#include "pythoneditor.h"
#include "qnxpage.h"
#include "theme.h"
#include "ui.h"
#include "widgets.h"
#include "workspacepage.h"

#include <QAbstractButton>
#include <algorithm>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSettings>
#include <QStackedWidget>
#include <QTabBar>
#include <QTextBrowser>
#include <QTextStream>
#include <QTimer>
#include <QVBoxLayout>

namespace studio {

namespace tutorial {

namespace {

QHash<QString, QPair<int, bool>>& memoryProgress() {
    static QHash<QString, QPair<int, bool>> m;
    return m;
}

}  // namespace

Tutorial parse(const QString& path) {
    Tutorial t;
    t.path = path;
    t.id = QFileInfo(path).completeBaseName();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        t.error = "cannot read " + path;
        return t;
    }
    QStringList lines = QString::fromUtf8(f.readAll()).split('\n');
    for (QString& l : lines) if (l.endsWith('\r')) l.chop(1);

    int i = 0;
    if (!lines.isEmpty() && lines[0].trimmed() == "---") {
        for (i = 1; i < lines.size() && lines[i].trimmed() != "---"; ++i) {
            const int c = lines[i].indexOf(':');
            if (c < 0) continue;
            const QString key = lines[i].left(c).trimmed(), value = lines[i].mid(c + 1).trimmed();
            if (key == "id") t.id = value;
            else if (key == "title") t.title = value;
            else if (key == "summary") t.summary = value;
            else if (key == "minutes") t.minutes = value.toInt();
            else if (key == "requires") {
                for (const QString& r : value.split(',', Qt::SkipEmptyParts)) t.requires << r.trimmed();
            }
        }
        if (i >= lines.size()) {
            t.error = "front matter is not closed with ---";
            return t;
        }
        ++i;
    }
    static const QRegularExpression setting("^(target|when|do):\\s*(.*)$");
    QStringList intro;
    Step* cur = nullptr;
    bool inSettings = false;
    for (; i < lines.size(); ++i) {
        const QString& l = lines[i];
        if (l.startsWith("## ")) {
            t.steps.push_back(Step{});
            cur = &t.steps.back();
            cur->title = l.mid(3).trimmed();
            inSettings = true;
            continue;
        }
        if (!cur) {
            if (!l.startsWith("# ")) intro << l;
            continue;
        }
        if (inSettings) {
            const auto m = setting.match(l);
            if (m.hasMatch()) {
                const QString v = m.captured(2).trimmed();
                if (m.captured(1) == "target") cur->target = v;
                else if (m.captured(1) == "when") cur->when = v;
                else cur->action = v;
                continue;
            }
            inSettings = false;
            if (l.trimmed().isEmpty()) continue;
        }
        cur->body += l + "\n";
    }
    t.intro = intro.join('\n').trimmed();
    for (Step& s : t.steps) {
        s.body = s.body.trimmed();
        if (s.when.isEmpty()) s.when = "manual";
    }
    if (t.title.isEmpty()) t.title = t.id;
    if (t.steps.empty() && t.error.isEmpty()) t.error = "no steps (## headings)";
    return t;
}

std::vector<Tutorial> all() {
    std::vector<Tutorial> v;
    QDir d(QDir(MainWindow::examplesDir()).filePath("tutorials"));
    for (const QFileInfo& fi : d.entryInfoList({"*.md"}, QDir::Files, QDir::Name)) {
        if (fi.fileName().compare("README.md", Qt::CaseInsensitive) == 0) continue;
        v.push_back(parse(fi.absoluteFilePath()));
    }
    return v;
}

QString codelab(const Tutorial& t) {
    QString s;
    QTextStream o(&s);
    o << "# " << t.title << "\n\n";
    o << "*" << t.summary << ".* About " << t.minutes << " minutes.";
    if (t.requires.contains("python")) o << " Needs Python with the SignalLab SDK (Python → Set up in Studio).";
    if (t.requires.contains("qnx")) o << " Needs the QNX 8.0 target (docs/ENVIRONMENT.md).";
    o << "\n\n";
    o << "> Generated from `examples/tutorials/" << QFileInfo(t.path).fileName()
      << "`. In Studio the same tutorial runs step by step: Help → Tutorials, or the Learn section of the "
         "Start page. Each step highlights where to click, and **Do it for me** does the step.\n\n";
    if (!t.intro.isEmpty()) o << t.intro << "\n\n";
    int n = 1;
    for (const Step& st : t.steps) {
        o << "## " << n++ << ". " << st.title << "\n\n" << st.body << "\n\n";
    }
    return s;
}

int exportCodelabs(const QString& dir) {
    if (!QDir().mkpath(dir)) return -1;
    int written = 0;
    QString index = "# SignalLab Studio tutorials\n\nThe tutorials of Studio's Help menu as plain text, generated by "
                    "`signallab-studio --export-codelabs docs/tutorials`. Do not edit these files; edit "
                    "`examples/tutorials/` instead.\n\n| Tutorial | What you do | Minutes |\n|---|---|---|\n";
    for (const Tutorial& t : all()) {
        if (!t.error.isEmpty()) {
            std::fprintf(stderr, "%s: %s\n", t.path.toUtf8().constData(), t.error.toUtf8().constData());
            return -1;
        }
        QFile f(QDir(dir).filePath(t.id + ".md"));
        if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) return -1;
        f.write(codelab(t).toUtf8());
        index += QString("| [%1](%2.md) | %3 | %4 |\n").arg(t.title, t.id, t.summary).arg(t.minutes);
        ++written;
    }
    QFile f(QDir(dir).filePath("index.md"));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) return -1;
    f.write(index.toUtf8());
    return written;
}

int progress(const QString& id) {
    if (quietMode()) return memoryProgress().value(id).first;
    return QSettings().value("tutorials/" + id + "/steps", 0).toInt();
}

bool finished(const QString& id) {
    if (quietMode()) return memoryProgress().value(id).second;
    return QSettings().value("tutorials/" + id + "/done", false).toBool();
}

void setProgress(const QString& id, int steps, bool done) {
    done = done || finished(id);
    if (quietMode()) {
        memoryProgress()[id] = {steps, done};
        return;
    }
    QSettings s;
    s.setValue("tutorials/" + id + "/steps", steps);
    s.setValue("tutorials/" + id + "/done", done);
}

QString describeCondition(const QString& when) {
    const QString w = when.section(' ', 0, 0), arg = when.section(' ', 1);
    if (w == "page") return "the " + arg + " page to open";
    if (w == "example") return "the example " + arg + " to open";
    if (w == "selected") return "block '" + arg + "' to be selected";
    if (w == "added") return "a new " + arg + " block in the pipeline";
    if (w == "learned") return "the baseline to be learned";
    if (w == "ran") return "a run on Windows to finish";
    if (w == "alarm") return "a run that raises an alarm";
    if (w == "recording") return "a recording in the Workspace";
    if (w == "filter") return "a " + arg + " filter design";
    if (w == "editor") return "the Python editor to open";
    if (w == "trained") return "the training to finish";
    if (w == "live") return "live frames from the runtime";
    if (w == "livealarm") return "the live alarm";
    if (w == "stopped") return "the live run to stop";
    if (w == "learner") return "the Learner to finish";
    if (w == "used") return "a model to be used in the pipeline";
    if (w == "onnxchecked") return "the check against ONNX Runtime";
    return "you to press Next";
}

}  // namespace tutorial

// ---------------------------------------------------------------- overlay

TutorialOverlay::TutorialOverlay(QWidget* window) : QWidget(window) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::NoFocus);
    hide();
}

void TutorialOverlay::setAreas(const QRect& target, const QRect& panel) {
    if (target == target_ && panel == panel_ && geometry() == parentWidget()->rect()) return;
    target_ = target;
    panel_ = panel;
    setGeometry(parentWidget()->rect());
    update();
}

void TutorialOverlay::paintEvent(QPaintEvent*) {
    if (target_.isNull()) return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF hole = QRectF(target_).adjusted(-5, -5, 5, 5);
    QPainterPath dim;
    dim.addRect(rect());
    QPainterPath cut;
    cut.addRoundedRect(hole, 6, 6);
    if (!panel_.isNull()) cut.addRect(panel_);
    p.fillPath(dim.subtracted(cut), QColor(0, 0, 0, 150));
    QColor ring = Theme::signal();
    p.setPen(QPen(ring, 2.5));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(hole, 6, 6);
    ring.setAlpha(70);
    p.setPen(QPen(ring, 6));
    p.drawRoundedRect(hole.adjusted(-3, -3, 3, 3), 8, 8);
}

// ---------------------------------------------------------------- panel

namespace {

int pageIndex(const QString& name) {
    static const QHash<QString, int> pages = {
        {"start", MainWindow::Start},       {"workspace", MainWindow::Workspace}, {"pipeline", MainWindow::Pipeline},
        {"filters", MainWindow::Filters},   {"filter", MainWindow::Filters},      {"pins", MainWindow::Pins},
        {"live", MainWindow::Live},         {"compare", MainWindow::Compare},     {"qnx", MainWindow::Qnx},
        {"target", MainWindow::Target},     {"learner", MainWindow::Learner}};
    return pages.value(name.trimmed().toLower(), -1);
}

QString pageName(int page) {
    static const char* names[] = {"Start", "Workspace", "Pipeline", "Filter design", "Pins",
                                  "Live", "Compare", "QNX", "Target", "Learner"};
    return page >= 0 && page < 10 ? names[page] : "";
}

QString plain(QString s) { return s.remove('&').section('\n', 0, 0).trimmed(); }

int countType(const nlohmann::json& pipeline, const std::string& type) {
    int n = 0;
    for (const auto& b : pipeline.value("blocks", nlohmann::json::array())) {
        if (b.value("type", "") == type) ++n;
    }
    return n;
}

}  // namespace

TutorialPanel::TutorialPanel(MainWindow* w) : QWidget(w), w_(w) {
    setObjectName("tutorialPanel");
    stack_ = new QStackedWidget;

    // List of tutorials
    auto* listPage = new QWidget;
    auto* ll = new QVBoxLayout(listPage);
    auto* hint = new QLabel("Step-by-step tutorials. Each step shows where to click; <b>Do it for me</b> does the "
                            "step for you. Your progress is kept.");
    hint->setWordWrap(true);
    hint->setProperty("role", "hint");
    ll->addWidget(hint);
    list_ = new QVBoxLayout;
    ll->addLayout(list_);
    ll->addStretch(1);
    stack_->addWidget(listPage);

    // Running tutorial
    auto* stepPage = new QWidget;
    auto* sl = new QVBoxLayout(stepPage);
    title_ = new QLabel;
    title_->setProperty("role", "hint");
    title_->setWordWrap(true);
    counter_ = new QLabel;
    counter_->setProperty("role", "hint");
    auto* head = new QHBoxLayout;
    head->addWidget(title_, 1);
    head->addWidget(counter_);
    stepTitle_ = new QLabel;
    stepTitle_->setFont(Theme::uiFont(12, QFont::Bold));
    stepTitle_->setWordWrap(true);
    body_ = new QTextBrowser;
    body_->setOpenExternalLinks(true);
    body_->setFrameShape(QFrame::NoFrame);
    body_->setStyleSheet(QString("background: transparent; color: %1;").arg(Theme::text().name()));
    state_ = new QLabel;
    state_->setWordWrap(true);
    back_ = new QPushButton("Back");
    doIt_ = new QPushButton("Do it for me");
    next_ = new QPushButton("Next");
    next_->setProperty("accent", true);
    auto* close = new QPushButton("Close");
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(back_);
    buttons->addWidget(doIt_);
    buttons->addStretch(1);
    buttons->addWidget(next_);
    auto* bottom = new QHBoxLayout;
    auto* all = new QPushButton("All tutorials");
    all->setFlat(true);
    bottom->addWidget(all);
    bottom->addStretch(1);
    bottom->addWidget(close);
    sl->addLayout(head);
    sl->addWidget(stepTitle_);
    sl->addWidget(body_, 1);
    sl->addWidget(state_);
    sl->addLayout(buttons);
    sl->addLayout(bottom);
    stack_->addWidget(stepPage);

    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(8, 6, 8, 8);
    lay->addWidget(stack_);
    setMinimumWidth(300);

    connect(back_, &QPushButton::clicked, this, &TutorialPanel::back);
    connect(next_, &QPushButton::clicked, this, &TutorialPanel::next);
    connect(doIt_, &QPushButton::clicked, this, [this] {
        if (!doIt()) {
            state_->setText(QString("<span style='color:%1'>%2</span>").arg(Theme::warn().name(),
                                                                            error_.isEmpty() ? "Could not do this step." : error_));
        }
    });
    connect(close, &QPushButton::clicked, this, [this] {
        stop();
        if (auto* dock = qobject_cast<QDockWidget*>(parentWidget())) dock->hide();
    });
    connect(all, &QPushButton::clicked, this, [this] {
        stop();
        showList();
    });

    // Event counters
    connect(w_->pipelinePage(), &PipelinePage::runFinished, this, [this] { ++runs_; });
    connect(w_->pipelinePage(), &PipelinePage::trainingFinished, this, [this](bool ok, const QString&) {
        if (ok) ++trainings_;
    });
    connect(w_->learnerPage(), &LearnerPage::finished, this, [this] { ++learnerRuns_; });
    connect(w_->learnerPage(), &LearnerPage::usedInPipeline, this, [this](int) { ++used_; });
    connect(w_->pipelinePage(), &PipelinePage::onnxChecked, this, [this](bool ok, const QString&) {
        if (ok) ++onnxChecks_;
    });

    overlay_ = new TutorialOverlay(w_);
    timer_ = new QTimer(this);
    timer_->setInterval(200);
    connect(timer_, &QTimer::timeout, this, &TutorialPanel::tick);
    showList();
}

void TutorialPanel::showList() {
    while (QLayoutItem* it = list_->takeAt(0)) {
        if (QWidget* old = it->widget()) {
            old->hide();  // deleted later: it may be the button whose click led here
            old->deleteLater();
        }
        delete it;
    }
    for (const tutorial::Tutorial& t : tutorial::all()) {
        if (!t.error.isEmpty()) continue;
        const int done = tutorial::progress(t.id);
        QString detail = t.summary + QString(" · %1 min").arg(t.minutes);
        if (tutorial::finished(t.id)) detail += QString::fromUtf8(" · ✓ done");
        else if (done > 0) detail += QString(" · step %1 of %2").arg(std::min(done + 1, static_cast<int>(t.steps.size()))).arg(t.steps.size());
        if (t.requires.contains("qnx")) detail += " · needs the QNX target";
        for (const QString& r : t.requires) if (r.startsWith("data:")) detail += " · needs a public data set";
        auto* b = new CardButton("learn", t.title, detail, tutorial::finished(t.id) ? Theme::ok() : Theme::signal());
        const QString id = t.id;
        connect(b, &QPushButton::clicked, this, [this, id] { start(id); });
        list_->addWidget(b);
    }
    stack_->setCurrentIndex(0);
}

const tutorial::Step* TutorialPanel::step() const {
    return index_ >= 0 && index_ < static_cast<int>(t_.steps.size()) ? &t_.steps[index_] : nullptr;
}

void TutorialPanel::start(const QString& id) {
    tutorial::Tutorial found;
    for (const tutorial::Tutorial& t : tutorial::all()) if (t.id == id) found = t;
    if (found.steps.empty()) {
        error_ = "no tutorial '" + id + "'";
        return;
    }
    t_ = found;
    if (auto* dock = qobject_cast<QDockWidget*>(parentWidget())) {
        dock->show();
        dock->raise();
    }
    stack_->setCurrentIndex(1);
    postConsole(ConsoleLevel::Info, "Tutorial: " + t_.title);
    // Resume where the user left off, unless it was finished
    const int resume = tutorial::finished(id) ? 0 : std::min(tutorial::progress(id), static_cast<int>(t_.steps.size()) - 1);
    show(resume);
    timer_->start();
}

void TutorialPanel::stop() {
    timer_->stop();
    index_ = -1;
    overlay_->hide();
    advancing_ = false;
}

void TutorialPanel::snapshot() {
    runs0_ = runs_;
    trainings0_ = trainings_;
    learnerRuns0_ = learnerRuns_;
    used0_ = used_;
    onnxChecks0_ = onnxChecks_;
    examples0_ = w_->examplesOpened();
    types0_.clear();
    for (const auto& b : w_->project()->pipeline().value("blocks", nlohmann::json::array())) {
        const std::string type = b.value("type", "");
        bool seen = false;
        for (auto& [t, n] : types0_) if (t == type) { ++n; seen = true; }
        if (!seen) types0_.emplace_back(type, 1);
    }
}

void TutorialPanel::show(int index) {
    index_ = std::clamp(index, 0, static_cast<int>(t_.steps.size()) - 1);
    advancing_ = false;
    scrollTries_ = 0;
    error_.clear();
    const tutorial::Step& s = t_.steps[index_];
    title_->setText(t_.title);
    counter_->setText(QString("Step %1 of %2").arg(index_ + 1).arg(t_.steps.size()));
    stepTitle_->setText(s.title);
    body_->setMarkdown(s.body);
    back_->setEnabled(index_ > 0);
    doIt_->setEnabled(!s.action.isEmpty());
    next_->setText(index_ + 1 == static_cast<int>(t_.steps.size()) ? "Finish" : "Next");
    QString req;
    if (index_ == 0 && t_.requires.contains("python") && !python::check().ok) {
        req = "This tutorial needs Python: PIPELINE → Python → Set up. ";
    }
    if (index_ == 0 && t_.requires.contains("qnx") && !w_->targetOk()) {
        req += "This tutorial needs the QNX target (Target page). ";
    }
    for (const QString& r : t_.requires) {  // data:<file in the data folders>
        if (index_ == 0 && r.startsWith("data:") && QFileInfo(w_->project()->resolveDataFile(r.mid(5))).isRelative()) {
            req += "This tutorial needs a public data set: python\\tools\\get_project_data.py (docs/PROJECTS.md). ";
        }
    }
    state_->setText(QString("<span style='color:%1'>%2</span><span style='color:%3'>%4</span>")
                        .arg(Theme::warn().name(), req, Theme::muted().name(),
                             s.when == "manual" ? "Read, then press Next." : "Waiting for " + tutorial::describeCondition(s.when) + "…"));
    snapshot();
    tutorial::setProgress(t_.id, index_, false);
    emit progressChanged();
    tick();
}

void TutorialPanel::next() {
    if (!active()) return;
    if (index_ + 1 >= static_cast<int>(t_.steps.size())) {
        const QString id = t_.id;
        tutorial::setProgress(id, static_cast<int>(t_.steps.size()), true);
        postConsole(ConsoleLevel::Good, "Tutorial finished: " + t_.title);
        stop();
        showList();
        emit progressChanged();
        emit finishedTutorial(id);
        return;
    }
    show(index_ + 1);
}

void TutorialPanel::back() {
    if (active() && index_ > 0) show(index_ - 1);
}

void TutorialPanel::tick() {
    const tutorial::Step* s = step();
    if (!s) return;
    // Highlight
    QRect r;
    QWidget* target = targetWidget(s->target, &r);
    if (target && r.isNull() && scrollTries_ < 5) {  // scrolled out of view: bring it in
        ++scrollTries_;
        // inner scroll areas first, then the page's: each brings the target into its view
        for (QWidget* p = target->parentWidget(); p; p = p->parentWidget()) {
            if (auto* sa = qobject_cast<QScrollArea*>(p)) sa->ensureWidgetVisible(target, 20, 20);
        }
        targetWidget(s->target, &r);
    }
    QRect panel;
    if (auto* dock = qobject_cast<QDockWidget*>(parentWidget()); dock && dock->isVisible() && !dock->isFloating()) {
        panel = QRect(w_->mapFromGlobal(dock->mapToGlobal(QPoint(0, 0))), dock->size());
    }
    overlay_->setAreas(r, panel);
    overlay_->setVisible(!r.isNull() && !advancing_);
    overlay_->raise();

    // Completion
    if (advancing_ || s->when == "manual") return;
    if (conditionMet()) {
        advancing_ = true;
        overlay_->hide();
        state_->setText(QString("<span style='color:%1'><b>%2 Done.</b></span>").arg(Theme::ok().name(), QString(QChar(0x2713))));
        tutorial::setProgress(t_.id, index_ + 1, false);
        if (autoAdvance_) {
            const int at = index_;
            QTimer::singleShot(900, this, [this, at] {
                if (index_ == at && advancing_) next();
            });
        }
    }
}

QWidget* TutorialPanel::targetWidget(const QString& spec, QRect* rect) const {
    // Candidates are visible widgets (on the current page, in open docks); one in view wins
    // over one scrolled out of view, which the panel then scrolls to.
    *rect = QRect();
    if (spec.isEmpty()) return nullptr;
    QWidget* fallback = nullptr;
    auto consider = [&](QWidget* wd, const QRect& r) -> bool {  // true: take it
        if (!r.isNull()) {
            *rect = r;
            return true;
        }
        if (!fallback) fallback = wd;
        return false;
    };
    if (spec.contains('|')) {  // alternatives, in order of preference
        for (const QString& alt : spec.split('|', Qt::SkipEmptyParts)) {
            QRect r;
            QWidget* wd = targetWidget(alt.trimmed(), &r);
            if (wd && consider(wd, r)) return wd;
        }
        return fallback;
    }
    const QString kind = spec.section(':', 0, 0).trimmed(), arg = spec.section(':', 1).trimmed();
    // The part of the widget not clipped by its parents (scroll areas, docks), in window
    // coordinates; null while it is scrolled out of view.
    auto rectOf = [this](QWidget* wd, QRect local) {
        QRect g(wd->mapToGlobal(local.topLeft()), local.size());
        for (QWidget* p = wd->parentWidget(); p; p = p->parentWidget()) {
            g &= QRect(p->mapToGlobal(QPoint(0, 0)), p->size());
            if (p->isWindow()) break;
        }
        if (g.isEmpty()) return QRect();
        return QRect(w_->mapFromGlobal(g.topLeft()), g.size()).intersected(w_->rect());
    };
    std::vector<QWidget*> found;
    if (kind == "nav") {
        const int page = pageIndex(arg);
        found.push_back(w_->findChild<QWidget*>("nav_" + (page >= 0 ? pageName(page) : arg)));
    } else if (kind == "strip") {  // the same label can be on several toolstrip tabs
        for (QWidget* wd : w_->findChildren<QWidget*>("strip_" + arg)) found.push_back(wd);
    } else if (kind == "object") {
        for (QWidget* wd : w_->findChildren<QWidget*>(arg)) found.push_back(wd);
    } else if (kind == "button") {
        for (QAbstractButton* b : w_->findChildren<QAbstractButton*>()) if (plain(b->text()) == arg) found.push_back(b);
    } else if (kind == "box") {
        for (QGroupBox* b : w_->findChildren<QGroupBox*>()) if (plain(b->title()) == arg) found.push_back(b);
    } else if (kind == "tab") {
        for (QTabBar* bar : w_->findChildren<QTabBar*>()) {
            if (!bar->isVisible()) continue;
            for (int i = 0; i < bar->count(); ++i) {
                if (plain(bar->tabText(i)) == arg && consider(bar, rectOf(bar, bar->tabRect(i)))) return bar;
            }
        }
    } else if (kind == "page") {
        switch (w_->currentPage()) {
            case MainWindow::Pipeline: found.push_back(w_->pipelinePage()); break;
            case MainWindow::Live: found.push_back(w_->livePage()); break;
            case MainWindow::Filters: found.push_back(w_->filterPage()); break;
            case MainWindow::Learner: found.push_back(w_->learnerPage()); break;
            case MainWindow::Workspace: found.push_back(w_->workspacePage()); break;
            case MainWindow::Qnx: found.push_back(w_->qnxPage()); break;
            default: break;
        }
    }
    for (QWidget* wd : found) {
        if (wd && wd->isVisible() && consider(wd, rectOf(wd, wd->rect()))) return wd;
    }
    return fallback;
}

QRect TutorialPanel::targetRect(const QString& spec) const {
    QRect r;
    targetWidget(spec, &r);
    return r;
}

bool TutorialPanel::conditionMet() {
    const tutorial::Step* s = step();
    return s && evaluate(s->when);
}

bool TutorialPanel::evaluate(const QString& condition) {
    const QString c = condition.section(' ', 0, 0), arg = condition.section(' ', 1).trimmed();
    PipelinePage* pipe = w_->pipelinePage();
    const nlohmann::json& p = w_->project()->pipeline();
    if (c == "page") return w_->currentPage() == pageIndex(arg);
    if (c == "example") return w_->examplesOpened() > examples0_ && w_->lastExample() == arg;
    if (c == "selected") {
        const int row = pipe->selectedBlock();
        return row >= 0 && row == pipe->rowOf(arg);
    }
    if (c == "added") {
        int before = 0;
        for (const auto& [t, n] : types0_) if (t == fromQ(arg)) before = n;
        return countType(p, fromQ(arg)) > before;
    }
    if (c == "learned") return !w_->project()->learned().empty() && !w_->project()->needsFit();
    if (c == "ran") return runs_ > runs0_;
    if (c == "alarm") return runs_ > runs0_ && !pipe->lastRunAlarms().empty();
    if (c == "recording") return !w_->workspacePage()->signal().empty();
    if (c == "filter") return QString::fromStdString(w_->filterPage()->spec().kind) == arg;
    if (c == "editor") return w_->pythonDock()->isVisible() && w_->pythonEditor()->row() >= 0;
    if (c == "trained") return trainings_ > trainings0_;
    if (c == "live") return w_->livePage()->running() && w_->livePage()->framesReceived() > 5;
    if (c == "livealarm") return w_->livePage()->alarmActive();
    if (c == "stopped") return !w_->livePage()->running();
    if (c == "learner") return learnerRuns_ > learnerRuns0_ && !w_->learnerPage()->results().empty();
    if (c == "used") return used_ > used0_;
    if (c == "onnxchecked") return onnxChecks_ > onnxChecks0_;
    return false;  // manual
}

bool TutorialPanel::doIt() {
    const tutorial::Step* s = step();
    if (!s || s->action.isEmpty()) return false;
    error_.clear();
    for (const QString& a : s->action.split(';', Qt::SkipEmptyParts)) {
        if (!perform(a.trimmed())) {
            if (error_.isEmpty()) error_ = "Could not do '" + a.trimmed() + "'.";
            postConsole(ConsoleLevel::Warn, "Tutorial: " + error_);
            return false;
        }
    }
    return true;
}

bool TutorialPanel::perform(const QString& action) {
    const QString a = action.section(' ', 0, 0), arg = action.section(' ', 1).trimmed();
    PipelinePage* pipe = w_->pipelinePage();
    LivePage* live = w_->livePage();
    if (a == "page") {
        const int page = pageIndex(arg);
        if (page < 0) return false;
        w_->showPage(page);
        return true;
    }
    if (a == "example") return w_->loadExample(arg);
    if (a == "recording") {
        w_->openExampleRecording();
        w_->showPage(MainWindow::Workspace);
        return !w_->workspacePage()->signal().empty();
    }
    if (a == "select") {
        const int row = pipe->rowOf(arg);
        if (row < 0) {
            error_ = "The pipeline has no block '" + arg + "'.";
            return false;
        }
        w_->selectBlock(arg);
        return true;
    }
    if (a == "add") {
        w_->showPage(MainWindow::Pipeline);
        return pipe->insertBlock(fromQ(arg), nlohmann::json::object()) >= 0;
    }
    if (a == "addpy") {
        for (const auto& f : python::blockFiles()) {
            if (f.name == arg) {
                w_->showPage(MainWindow::Pipeline);
                return pipe->addPythonBlock(f.path) >= 0;
            }
        }
        error_ = "Python block " + arg + " not found.";
        return false;
    }
    if (a == "learn") {  // learn [frames]
        w_->showPage(MainWindow::Pipeline);
        if (arg.toInt() > 1) pipe->setFitFrames(arg.toInt());
        pipe->learnBaseline();
        return true;
    }
    if (a == "run") {
        w_->showPage(MainWindow::Pipeline);
        pipe->runLocal();
        return true;
    }
    if (a == "signal") {  // signal <block.port>: shown in the Last run plot
        w_->showPage(MainWindow::Pipeline);
        return pipe->showSignal(arg);
    }
    if (a == "flow" || a == "lastrun") {
        w_->showPage(MainWindow::Pipeline);
        if (a == "flow") pipe->showDataFlow();
        else pipe->showLastRun();
        return true;
    }
    if (a == "deploy") {
        w_->showPage(MainWindow::Live);
        live->deployTo(arg != "qnx");
        return true;
    }
    if (a == "fault") {
        if (!live->running()) {
            error_ = "Nothing is running live: deploy first.";
            return false;
        }
        live->sendBoardCommand(arg);
        return true;
    }
    if (a == "stop") {
        live->stopRun();
        return true;
    }
    if (a == "filter") {
        // filter <lowpass|highpass|bandpass> <f1> [f2] [butterworth|fir]
        const QStringList v = arg.split(' ', Qt::SkipEmptyParts);
        if (v.size() < 2) return false;
        FilterSpec spec = w_->filterPage()->spec();
        spec.kind = fromQ(v[0]);
        spec.f1 = v[1].toDouble();
        if (v.size() > 2) spec.f2 = v[2].toDouble();
        if (v.size() > 3) spec.type = v[3] == "fir" ? "filter.fir" : "filter.butterworth";
        w_->showPage(MainWindow::Filters);
        w_->filterPage()->setSpec(spec);
        return true;
    }
    if (a == "filteradd") return w_->filterPage()->addToPipeline() >= 0;
    if (a == "editor") {
        const int row = pipe->selectedBlock();
        if (row < 0) return false;
        emit pipe->editPython(row);
        return true;
    }
    if (a == "train") {
        const int row = pipe->selectedBlock();
        if (row < 0) return false;
        w_->showPage(MainWindow::Pipeline);
        pipe->trainPython(row);
        return true;
    }
    if (a == "learner") {
        // learner preset <n> | frames <n> | features <ref> | models <a,b> | run | use
        LearnerPage* lp = w_->learnerPage();
        const QString sub = arg.section(' ', 0, 0), v = arg.section(' ', 1).trimmed();
        w_->showPage(MainWindow::Learner);
        if (sub == "preset") lp->usePreset(v.toInt());
        else if (sub == "frames") lp->setFramesPerSegment(v.toInt());
        else if (sub == "features") lp->setFeatureSource(v);
        else if (sub == "models") lp->selectModels(v.split(',', Qt::SkipEmptyParts));
        else if (sub == "run") {
            if (lp->running()) return true;
            lp->run();
        } else if (sub == "use") return lp->useSelectedInPipeline() >= 0;
        else return false;
        return true;
    }
    if (a == "onnx") {  // onnx <file in examples/models>
        w_->showPage(MainWindow::Pipeline);
        return pipe->addOnnxBlock(QDir(QDir(MainWindow::examplesDir()).filePath("models")).filePath(arg)) >= 0;
    }
    if (a == "onnxcheck") {
        w_->showPage(MainWindow::Pipeline);
        if (pipe->checkingOnnx()) return true;
        pipe->checkOnnx(pipe->selectedBlock());
        return pipe->checkingOnnx();
    }
    if (a == "qnx") {
        w_->showPage(MainWindow::Qnx);
        if (arg == "refresh") w_->qnxPage()->refresh();
        return true;
    }
    error_ = "Unknown action '" + a + "'.";
    return false;
}

}  // namespace studio
