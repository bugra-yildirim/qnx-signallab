#pragma once

// Importing recordings: CSV / text (any of , ; tab or space as separator, optional header and
// time column), WAV (PCM 8/16/24/32 bit, float) and MATLAB .mat files (version 5 / -v7, also
// compressed; -v7.3 files are HDF5 and are refused with a hint). The chosen channels are
// written as a SignalLab recording: CSV with "# fs=" and "# units=" comment lines, which
// Studio's Workspace and the runtime's source.recording read on Windows and QNX alike.

#include <QDialog>
#include <QString>
#include <QStringList>

#include <vector>

class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QTableWidget;

namespace studio {
namespace importer {

struct Channel {
    QString name, unit;
    std::vector<double> data;
    bool time = false;  // looks like a time axis (increasing, constant step)
};

struct Table {
    QString source, format;  // file, "CSV" / "WAV" / "MAT"
    double fs = 0;           // 0 = unknown
    std::vector<Channel> channels;
    QStringList notes;       // what the reader noticed (shown to the user)
    QString error;
};

Table readFile(const QString& path);
// Writes the channels with `use` set as a recording; returns "" or the error.
QString writeRecording(const Table& t, const std::vector<bool>& use, double fs, const QString& outPath);
QString defaultOutputPath(const QString& source);  // Documents/SignalLab/data/<name>.csv
bool isRecordingFile(const QString& path);           // a file type the importer reads

}  // namespace importer

class ImportDialog : public QDialog {
    Q_OBJECT
public:
    explicit ImportDialog(const QString& path, QWidget* parent = nullptr);
    bool ok() const { return table_.error.isEmpty(); }
    QString error() const { return table_.error; }
    QString outputPath() const { return written_; }
    void accept() override;  // writes the recording

    // for the self-test
    const importer::Table& table() const { return table_; }
    void setSampleRate(double fs);
    void setOutput(const QString& path);

private:
    importer::Table table_;
    QTableWidget* channels_;
    QDoubleSpinBox* fs_;
    QLineEdit* out_;
    QLabel* info_;
    QString written_;
};

}  // namespace studio
