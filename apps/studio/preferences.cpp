#include "preferences.h"
#include <QSettings>
#include <QComboBox>

#include "applog.h"
#include "pythonblocks.h"
#include "targetlink.h"

#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

namespace studio {
namespace {

QWidget* withBrowse(QLineEdit* edit, QWidget* parent, bool folder, const QString& filter = QString()) {
    auto* w = new QWidget(parent);
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(0, 0, 0, 0);
    h->addWidget(edit, 1);
    auto* b = new QPushButton("Browse…", w);
    h->addWidget(b);
    QObject::connect(b, &QPushButton::clicked, w, [edit, parent, folder, filter] {
        const QString start = edit->text().isEmpty() ? QDir::homePath() : expandHome(edit->text());
        const QString p = folder ? QFileDialog::getExistingDirectory(parent, "Choose a folder", start)
                                 : QFileDialog::getOpenFileName(parent, "Choose a file", start, filter);
        if (!p.isEmpty()) edit->setText(QDir::toNativeSeparators(p));
    });
    return w;
}

}  // namespace

PreferencesDialog::PreferencesDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle("Preferences");
    setObjectName("preferences");
    setMinimumWidth(620);
    auto* v = new QVBoxLayout(this);

    auto* py = new QGroupBox("Python (training AI blocks; not needed on the target)");
    auto* pf = new QFormLayout(py);
    python_ = new QLineEdit(python::configuredInterpreter());
    python_->setPlaceholderText("automatic");
    pythonFound_ = new QLabel;
    pythonFound_->setProperty("role", "hint");
    pythonFound_->setWordWrap(true);
    const QString found = python::interpreter();
    pythonFound_->setText(found.isEmpty() ? "No Python found. Use Set up Python on the Pipeline page, or choose a python.exe."
                                          : "In use: " + QDir::toNativeSeparators(found));
    pf->addRow("Interpreter", withBrowse(python_, this, false, "Python (python.exe py.exe)"));
    pf->addRow("", pythonFound_);
    v->addWidget(py);

    const TargetSettings t = TargetSettings::load();
    auto* tg = new QGroupBox("QNX target (also on the Target page)");
    auto* tf = new QFormLayout(tg);
    host_ = new QLineEdit(t.host);
    key_ = new QLineEdit(t.key);
    vm_ = new QLineEdit(t.vm);
    vbox_ = new QLineEdit(t.vboxManage);
    bins_ = new QLineEdit(t.qnxBinDir);
    tf->addRow("Target address", host_);
    tf->addRow("SSH key", withBrowse(key_, this, false));
    tf->addRow("VirtualBox VM", vm_);
    tf->addRow("VBoxManage.exe", withBrowse(vbox_, this, false, "VBoxManage (VBoxManage.exe)"));
    tf->addRow("QNX programs", withBrowse(bins_, this, true));
    v->addWidget(tg);

    auto* lg = new QGroupBox("Log and layout");
    auto* lf = new QFormLayout(lg);
    auto* logPath = new QLabel(QDir::toNativeSeparators(applog::directory()));
    logPath->setTextInteractionFlags(Qt::TextSelectableByMouse);
    logPath->setWordWrap(true);
    auto* openLogs = new QPushButton("Open log folder");
    connect(openLogs, &QPushButton::clicked, this, [] { QDesktopServices::openUrl(QUrl::fromLocalFile(applog::directory())); });
    auto* reset = new QPushButton("Reset window layout");
    connect(reset, &QPushButton::clicked, this, [this] { emit layoutResetRequested(); });
    auto* row = new QWidget;
    auto* rh = new QHBoxLayout(row);
    rh->setContentsMargins(0, 0, 0, 0);
    rh->addWidget(openLogs);
    rh->addWidget(reset);
    rh->addStretch(1);
    appearance_ = new QComboBox;
    appearance_->addItem("Dark", "dark");
    appearance_->addItem("Light", "light");
    appearance_->setCurrentIndex(appearance() == "light" ? 1 : 0);
    appearance_->setAccessibleName("Appearance");
    auto* appearanceNote = new QLabel("Applies at the next start of Studio.");
    appearanceNote->setProperty("role", "hint");
    lf->addRow("Appearance", appearance_);
    lf->addRow("", appearanceNote);
    lf->addRow("Log files", logPath);
    lf->addRow("", row);
    v->addWidget(lg);

    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    v->addWidget(bb);
}

void PreferencesDialog::save() {
    python::setInterpreter(python_->text().trimmed());
    TargetSettings t = TargetSettings::load();
    t.host = host_->text().trimmed();
    t.key = key_->text().trimmed();
    t.vm = vm_->text().trimmed();
    t.vboxManage = vbox_->text().trimmed();
    t.qnxBinDir = bins_->text().trimmed();
    t.save();
    QSettings().setValue("appearance", appearance_->currentData().toString());
    applog::write("info", "preferences saved");
    emit targetSettingsChanged();
}

QString PreferencesDialog::appearance() { return QSettings().value("appearance", "dark").toString(); }

void PreferencesDialog::accept() {
    save();
    QDialog::accept();
}

}  // namespace studio
