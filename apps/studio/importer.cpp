#include "importer.h"
#include "theme.h"

#include "ui.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTextStream>
#include <QVBoxLayout>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace studio {
namespace importer {
namespace {

// ---- CSV / text --------------------------------------------------------------------------

void markTimeColumn(Table& t) {
    for (auto& c : t.channels) {
        const QString n = c.name.toLower();
        const bool named = n == "t" || n == "time" || n.startsWith("time") || n == "t_s" || n == "seconds";
        if (c.data.size() < 3) continue;
        bool increasing = true;
        for (std::size_t i = 1; i < c.data.size() && increasing; ++i) increasing = c.data[i] > c.data[i - 1];
        if (!increasing) continue;
        const double dt = (c.data.back() - c.data.front()) / static_cast<double>(c.data.size() - 1);
        bool even = true;
        for (std::size_t i = 1; i < c.data.size() && even; ++i) even = std::fabs((c.data[i] - c.data[i - 1]) - dt) <= 0.01 * dt;
        if (named || even) {
            c.time = true;
            if (t.fs <= 0 && dt > 0 && even) {
                t.fs = 1.0 / dt;
                t.notes << QString("Sample rate %1 Hz from column '%2'").arg(t.fs, 0, 'g', 8).arg(c.name);
            }
            return;
        }
    }
}

Table readText(const QString& path) {
    Table t;
    t.source = path;
    t.format = "CSV";
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        t.error = "cannot open " + path;
        return t;
    }
    QTextStream in(&f);
    QStringList header, units;
    QRegularExpression sep;
    bool sepKnown = false;
    int line = 0;
    std::vector<std::vector<double>> cols;
    while (!in.atEnd()) {
        QString s = in.readLine().trimmed();
        ++line;
        if (s.isEmpty()) continue;
        if (s.startsWith('#') || s.startsWith('%')) {
            const QString body = s.mid(1).trimmed();
            const int k = body.indexOf("fs=");
            if (k >= 0) t.fs = body.mid(k + 3).split(QRegularExpression("[^0-9.eE+-]")).value(0).toDouble();
            if (body.startsWith("units=")) units = body.mid(6).split(',');
            continue;
        }
        if (!sepKnown) {
            const QString cand = s.contains('\t') ? "\t" : s.contains(';') ? ";" : s.contains(',') ? "," : " ";
            sep = QRegularExpression(cand == " " ? "\\s+" : QRegularExpression::escape(cand));
            sepKnown = true;
        }
        const QStringList cells = s.split(sep, Qt::SkipEmptyParts);
        std::vector<double> v;
        bool numeric = true;
        for (const auto& c : cells) {
            bool ok = false;
            QString cc = c.trimmed();
            cc.remove('"');
            v.push_back(cc.toDouble(&ok));
            numeric = numeric && ok && std::isfinite(v.back());
        }
        if (!numeric) {
            if (cols.empty() && header.isEmpty()) {
                header = cells;
                for (auto& h : header) h = h.trimmed().remove('"');
                continue;
            }
            t.error = QString("line %1 is not numeric: %2").arg(line).arg(s.left(80));
            return t;
        }
        if (cols.empty()) cols.resize(v.size());
        if (v.size() != cols.size()) {
            t.error = QString("line %1 has %2 values, the first data line %3").arg(line).arg(v.size()).arg(cols.size());
            return t;
        }
        for (std::size_t i = 0; i < v.size(); ++i) cols[i].push_back(v[i]);
    }
    if (cols.empty()) {
        t.error = "no numeric data";
        return t;
    }
    for (std::size_t i = 0; i < cols.size(); ++i) {
        Channel c;
        c.name = i < static_cast<std::size_t>(header.size()) ? header[static_cast<int>(i)] : QString("column%1").arg(i + 1);
        c.unit = i < static_cast<std::size_t>(units.size()) ? units[static_cast<int>(i)].trimmed() : QString();
        c.data = std::move(cols[i]);
        t.channels.push_back(std::move(c));
    }
    markTimeColumn(t);
    return t;
}

// ---- WAV ---------------------------------------------------------------------------------

Table readWav(const QString& path) {
    Table t;
    t.source = path;
    t.format = "WAV";
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        t.error = "cannot open " + path;
        return t;
    }
    const QByteArray b = f.readAll();
    auto u16 = [&](qsizetype o) { return qFromLittleEndian<quint16>(b.constData() + o); };
    auto u32 = [&](qsizetype o) { return qFromLittleEndian<quint32>(b.constData() + o); };
    if (b.size() < 12 || std::memcmp(b.constData(), "RIFF", 4) != 0 || std::memcmp(b.constData() + 8, "WAVE", 4) != 0) {
        t.error = "not a WAV file";
        return t;
    }
    int fmt = 0, ch = 0, bits = 0;
    double fs = 0;
    qsizetype dataAt = -1, dataLen = 0;
    for (qsizetype o = 12; o + 8 <= b.size();) {
        const QByteArray id = b.mid(o, 4);
        const qsizetype len = u32(o + 4);
        if (id == "fmt " && o + 8 + 16 <= b.size()) {
            fmt = u16(o + 8);
            ch = u16(o + 10);
            fs = u32(o + 12);
            bits = u16(o + 22);
            if (fmt == 0xFFFE && len >= 40 && o + 8 + 26 <= b.size()) fmt = u16(o + 8 + 24);  // extensible: sub-format
        } else if (id == "data") {
            dataAt = o + 8;
            dataLen = std::min<qsizetype>(len, b.size() - dataAt);
        }
        o += 8 + len + (len & 1);
    }
    if (dataAt < 0 || ch <= 0 || bits <= 0 || fs <= 0) {
        t.error = "WAV without a usable fmt or data chunk";
        return t;
    }
    if (!((fmt == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) || (fmt == 3 && (bits == 32 || bits == 64)))) {
        t.error = QString("WAV format %1 with %2 bits is not supported (PCM 8/16/24/32 or float 32/64)").arg(fmt).arg(bits);
        return t;
    }
    const int bytes = bits / 8;
    const qsizetype frames = dataLen / (bytes * ch);
    t.fs = fs;
    t.channels.resize(static_cast<std::size_t>(ch));
    for (int c = 0; c < ch; ++c) {
        t.channels[static_cast<std::size_t>(c)].name = ch == 1 ? "signal" : QString("channel%1").arg(c + 1);
        t.channels[static_cast<std::size_t>(c)].unit = "FS";
        t.channels[static_cast<std::size_t>(c)].data.resize(static_cast<std::size_t>(frames));
    }
    const char* p = b.constData() + dataAt;
    for (qsizetype i = 0; i < frames; ++i) {
        for (int c = 0; c < ch; ++c, p += bytes) {
            double v = 0;
            if (fmt == 3) {
                if (bits == 32) {
                    float x;
                    std::memcpy(&x, p, 4);
                    v = x;
                } else {
                    std::memcpy(&v, p, 8);
                }
            } else if (bits == 8) {
                v = (static_cast<unsigned char>(*p) - 128) / 128.0;
            } else if (bits == 16) {
                v = qFromLittleEndian<qint16>(p) / 32768.0;
            } else if (bits == 24) {
                qint32 x = static_cast<unsigned char>(p[0]) | (static_cast<unsigned char>(p[1]) << 8) | (static_cast<qint8>(p[2]) * 65536);
                v = x / 8388608.0;
            } else {
                v = qFromLittleEndian<qint32>(p) / 2147483648.0;
            }
            t.channels[static_cast<std::size_t>(c)].data[static_cast<std::size_t>(i)] = v;
        }
    }
    t.notes << QString("%1 channel(s), %2 bit %3, %4 Hz; values in full scale (FS): set the unit and multiply "
                       "by the sensor's sensitivity if you need physical units")
                   .arg(ch).arg(bits).arg(fmt == 3 ? "float" : "PCM").arg(fs);
    return t;
}

// ---- MATLAB .mat (level 5) ---------------------------------------------------------------

struct MatReader {
    QByteArray b;
    bool swap = false;
    quint32 u32(qsizetype o) const {
        quint32 v;
        std::memcpy(&v, b.constData() + o, 4);
        return swap ? qbswap(v) : v;
    }
};

// Reads the data of one element (type, bytes) as doubles.
bool numbers(const MatReader& m, quint32 type, qsizetype at, qsizetype bytes, std::vector<double>& out) {
    const int size = type == 1 || type == 2 ? 1 : type == 3 || type == 4 ? 2 : type == 5 || type == 6 || type == 7 ? 4
                     : type == 9 || type == 12 || type == 13 ? 8 : 0;
    if (size == 0) return false;
    const qsizetype n = bytes / size;
    out.resize(static_cast<std::size_t>(n));
    const char* p = m.b.constData() + at;
    for (qsizetype i = 0; i < n; ++i, p += size) {
        char tmp[8];
        std::memcpy(tmp, p, static_cast<std::size_t>(size));
        if (m.swap) std::reverse(tmp, tmp + size);
        double v = 0;
        switch (type) {
        case 1: v = static_cast<qint8>(tmp[0]); break;
        case 2: v = static_cast<quint8>(tmp[0]); break;
        case 3: { qint16 x; std::memcpy(&x, tmp, 2); v = x; break; }
        case 4: { quint16 x; std::memcpy(&x, tmp, 2); v = x; break; }
        case 5: { qint32 x; std::memcpy(&x, tmp, 4); v = x; break; }
        case 6: { quint32 x; std::memcpy(&x, tmp, 4); v = x; break; }
        case 7: { float x; std::memcpy(&x, tmp, 4); v = x; break; }
        case 9: std::memcpy(&v, tmp, 8); break;
        case 12: { qint64 x; std::memcpy(&x, tmp, 8); v = static_cast<double>(x); break; }
        case 13: { quint64 x; std::memcpy(&x, tmp, 8); v = static_cast<double>(x); break; }
        }
        out[static_cast<std::size_t>(i)] = v;
    }
    return true;
}

// Sub-element header at o: returns type, bytes, data offset and the offset after it.
bool subElement(const MatReader& m, qsizetype o, qsizetype end, quint32& type, qsizetype& bytes, qsizetype& data, qsizetype& next) {
    if (o + 8 > end) return false;
    const quint32 first = m.u32(o);
    if ((first >> 16) != 0) {  // small data element: type and size packed in 4 bytes
        type = first & 0xFFFF;
        bytes = first >> 16;
        data = o + 4;
        next = o + 8;
    } else {
        type = first;
        bytes = m.u32(o + 4);
        data = o + 8;
        next = data + ((bytes + 7) / 8) * 8;
    }
    return data + bytes <= end;
}

void matrix(const MatReader& m, qsizetype at, qsizetype end, Table& t) {
    quint32 type;
    qsizetype bytes, data, next;
    if (!subElement(m, at, end, type, bytes, data, next)) return;  // array flags
    const quint32 cls = m.u32(data) & 0xFF;
    const bool complex = (m.u32(data) >> 8) & 0x08;
    qsizetype o = next;
    if (!subElement(m, o, end, type, bytes, data, next)) return;  // dimensions
    std::vector<qint64> dims;
    for (qsizetype k = 0; k + 4 <= bytes; k += 4) dims.push_back(static_cast<qint32>(m.u32(data + k)));
    o = next;
    if (!subElement(m, o, end, type, bytes, data, next)) return;  // name
    const QString name = QString::fromLatin1(m.b.constData() + data, static_cast<qsizetype>(bytes));
    o = next;
    if (cls < 6 || cls > 15) {
        t.notes << QString("'%1' skipped (%2)").arg(name, cls == 2 ? "struct: save its fields as separate variables" : cls == 1 ? "cell array" : cls == 4 ? "text" : "not numeric");
        return;
    }
    if (!subElement(m, o, end, type, bytes, data, next)) return;  // real part
    std::vector<double> v;
    if (!numbers(m, type, data, bytes, v)) return;
    if (complex) t.notes << QString("'%1': complex, the real part is used").arg(name);
    if (dims.size() != 2) {
        t.notes << QString("'%1' skipped (%2 dimensions)").arg(name).arg(dims.size());
        return;
    }
    const qint64 rows = dims[0], cols = dims[1];
    if (rows * cols == 1) {
        const QString n = name.toLower();
        if ((n == "fs" || n.contains("sample_rate") || n.contains("samplerate") || n == "sr") && v[0] > 0) {
            t.fs = v[0];
            t.notes << QString("Sample rate %1 Hz from '%2'").arg(v[0], 0, 'g', 8).arg(name);
        } else {
            t.notes << QString("%1 = %2").arg(name).arg(v[0], 0, 'g', 8);
        }
        return;
    }
    // Column-major: a vector is one channel; a matrix's columns are channels (or its rows if it is wide)
    const bool byCols = rows >= cols;
    const qint64 channels = byCols ? cols : rows, length = byCols ? rows : cols;
    if (channels > 64) {
        t.notes << QString("'%1' skipped (%2 x %3)").arg(name).arg(rows).arg(cols);
        return;
    }
    for (qint64 c = 0; c < channels; ++c) {
        Channel ch;
        ch.name = channels == 1 ? name : QString("%1_%2").arg(name).arg(c + 1);
        ch.data.resize(static_cast<std::size_t>(length));
        for (qint64 i = 0; i < length; ++i) {
            ch.data[static_cast<std::size_t>(i)] = byCols ? v[static_cast<std::size_t>(c * rows + i)] : v[static_cast<std::size_t>(i * rows + c)];
        }
        t.channels.push_back(std::move(ch));
    }
}

Table readMat(const QString& path) {
    Table t;
    t.source = path;
    t.format = "MAT";
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        t.error = "cannot open " + path;
        return t;
    }
    MatReader m;
    m.b = f.readAll();
    if (m.b.size() < 128) {
        t.error = "not a MATLAB file";
        return t;
    }
    if (m.b.startsWith("MATLAB 7.3")) {
        t.error = "MATLAB -v7.3 files are HDF5; save the data with  save(file, ..., '-v7')  and import again";
        return t;
    }
    if (!m.b.startsWith("MATLAB 5.0")) {
        t.error = "not a MATLAB level-5 file (MATLAB 5.0 MAT-file header missing)";
        return t;
    }
    m.swap = m.b.at(126) == 'M' && m.b.at(127) == 'I';  // written by a machine of the other byte order
    for (qsizetype o = 128; o + 8 <= m.b.size();) {
        const quint32 type = m.u32(o);
        const qsizetype bytes = m.u32(o + 4);
        if (o + 8 + bytes > m.b.size()) break;
        if (type == 14) {
            matrix(m, o + 8, o + 8 + bytes, t);
        } else if (type == 15) {
            // zlib stream of one element; qUncompress needs the expected size in front
            QByteArray z;
            z.reserve(bytes + 4);
            const quint32 guess = qToBigEndian<quint32>(static_cast<quint32>(std::min<qint64>(qint64(bytes) * 8 + 1024, 0x7FFFFFF0)));
            z.append(reinterpret_cast<const char*>(&guess), 4);
            z.append(m.b.constData() + o + 8, bytes);
            MatReader inner;
            inner.b = qUncompress(z);
            inner.swap = m.swap;
            if (inner.b.size() >= 8 && inner.u32(0) == 14) {
                const qsizetype len = inner.u32(4);
                matrix(inner, 8, std::min<qsizetype>(8 + len, inner.b.size()), t);
            } else if (inner.b.isEmpty()) {
                t.notes << "a compressed variable could not be decompressed";
            }
        }
        o += 8 + bytes;
    }
    if (t.channels.empty() && t.error.isEmpty()) t.error = "no numeric vectors or matrices in the file" + (t.notes.isEmpty() ? QString() : ": " + t.notes.join("; "));
    return t;
}

}  // namespace

bool isRecordingFile(const QString& path) {
    const QString e = QFileInfo(path).suffix().toLower();
    return e == "csv" || e == "txt" || e == "tsv" || e == "dat" || e == "wav" || e == "mat";
}

Table readFile(const QString& path) {
    const QString e = QFileInfo(path).suffix().toLower();
    if (e == "wav") return readWav(path);
    if (e == "mat") return readMat(path);
    return readText(path);
}

QString defaultOutputPath(const QString& source) {
    const QString dir = QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath("SignalLab/data");
    QString base = QFileInfo(source).completeBaseName();
    base.replace(QRegularExpression("[^A-Za-z0-9_.-]+"), "_");
    QString p = QDir(dir).filePath(base + ".csv");
    for (int n = 2; QFileInfo::exists(p) && QFileInfo(p).absoluteFilePath() != QFileInfo(source).absoluteFilePath(); ++n) {
        p = QDir(dir).filePath(QString("%1_%2.csv").arg(base).arg(n));
    }
    return p;
}

QString writeRecording(const Table& t, const std::vector<bool>& use, double fs, const QString& outPath) {
    std::vector<const Channel*> ch;
    for (std::size_t i = 0; i < t.channels.size(); ++i) {
        if (i < use.size() && use[i]) ch.push_back(&t.channels[i]);
    }
    if (ch.empty()) return "choose at least one channel";
    if (!(fs > 0)) return "the sample rate is not set";
    std::size_t rows = ch.front()->data.size();
    for (const auto* c : ch) rows = std::min(rows, c->data.size());
    QDir().mkpath(QFileInfo(outPath).absolutePath());
    QFile f(outPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) return "cannot write " + outPath;
    QTextStream o(&f);
    QStringList names, units;
    for (const auto* c : ch) {
        names << QString(c->name).replace(QRegularExpression("[,;\\s]+"), "_");
        units << QString(c->unit).replace(',', ' ');
    }
    o << "# fs=" << QString::number(fs, 'g', 12) << "\n";
    o << "# units=" << units.join(',') << "\n";
    o << "# imported from " << QFileInfo(t.source).fileName() << " (" << t.format << ")\n";
    o << names.join(',') << "\n";
    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t k = 0; k < ch.size(); ++k) {
            if (k) o << ',';
            o << QString::number(ch[k]->data[r], 'g', 10);
        }
        o << '\n';
    }
    return f.error() == QFile::NoError ? QString() : "write error: " + f.errorString();
}

}  // namespace importer

ImportDialog::ImportDialog(const QString& path, QWidget* parent) : QDialog(parent), table_(importer::readFile(path)) {
    setWindowTitle("Import recording");
    setObjectName("importDialog");
    setMinimumWidth(720);
    auto* v = new QVBoxLayout(this);
    info_ = new QLabel;
    info_->setWordWrap(true);
    info_->setProperty("role", "hint");
    v->addWidget(new QLabel(QString("<b>%1</b> (%2)").arg(QFileInfo(path).fileName().toHtmlEscaped(), table_.format)));
    channels_ = new QTableWidget(0, 5);
    channels_->setHorizontalHeaderLabels({"Use", "Channel", "Unit", "Samples", "Range"});
    channels_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    channels_->verticalHeader()->hide();
    if (table_.error.isEmpty()) {
        channels_->setRowCount(static_cast<int>(table_.channels.size()));
        for (int i = 0; i < channels_->rowCount(); ++i) {
            const auto& c = table_.channels[static_cast<std::size_t>(i)];
            auto* use = new QTableWidgetItem;
            use->setCheckState(c.time ? Qt::Unchecked : Qt::Checked);
            use->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
            channels_->setItem(i, 0, use);
            channels_->setItem(i, 1, new QTableWidgetItem(c.name + (c.time ? "  (time)" : "")));
            channels_->setItem(i, 2, new QTableWidgetItem(c.unit));
            auto ro = [](const QString& s) {
                auto* it = new QTableWidgetItem(s);
                it->setFlags(Qt::ItemIsEnabled);
                return it;
            };
            double mn = 0, mx = 0;
            if (!c.data.empty()) {
                const auto mm = std::minmax_element(c.data.begin(), c.data.end());
                mn = *mm.first;
                mx = *mm.second;
            }
            channels_->setItem(i, 3, ro(QString::number(c.data.size())));
            channels_->setItem(i, 4, ro(QString("%1 … %2").arg(mn, 0, 'g', 4).arg(mx, 0, 'g', 4)));
        }
    }
    v->addWidget(channels_, 1);
    auto* form = new QFormLayout;
    fs_ = new QDoubleSpinBox;
    fs_->setRange(0, 1e8);
    fs_->setDecimals(3);
    fs_->setSuffix(" Hz");
    fs_->setValue(table_.fs);
    out_ = new QLineEdit(importer::defaultOutputPath(path));
    auto* outRow = new QWidget;
    auto* oh = new QHBoxLayout(outRow);
    oh->setContentsMargins(0, 0, 0, 0);
    oh->addWidget(out_, 1);
    auto* browse = new QPushButton("Browse…");
    oh->addWidget(browse);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString p = QFileDialog::getSaveFileName(this, "Save recording as", out_->text(), "CSV recording (*.csv)");
        if (!p.isEmpty()) out_->setText(QDir::toNativeSeparators(p));
    });
    form->addRow("Sample rate", fs_);
    form->addRow("Save as", outRow);
    v->addLayout(form);
    QStringList notes = table_.notes;
    if (!table_.error.isEmpty()) notes.prepend("<span style='color:" + Theme::alarm().name() + "'>" + table_.error.toHtmlEscaped() + "</span>");
    if (table_.fs <= 0 && table_.error.isEmpty()) notes << "The file does not say its sample rate: enter it above.";
    info_->setText(notes.join("<br>"));
    v->addWidget(info_);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    bb->button(QDialogButtonBox::Ok)->setText("Import");
    bb->button(QDialogButtonBox::Ok)->setEnabled(table_.error.isEmpty());
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    v->addWidget(bb);
}

void ImportDialog::setSampleRate(double fs) { fs_->setValue(fs); }
void ImportDialog::setOutput(const QString& path) { out_->setText(path); }

void ImportDialog::accept() {
    std::vector<bool> use(table_.channels.size(), false);
    for (int i = 0; i < channels_->rowCount(); ++i) {
        auto& c = table_.channels[static_cast<std::size_t>(i)];
        use[static_cast<std::size_t>(i)] = channels_->item(i, 0)->checkState() == Qt::Checked;
        c.name = channels_->item(i, 1)->text().remove("  (time)").trimmed();
        c.unit = channels_->item(i, 2)->text().trimmed();
    }
    const QString err = importer::writeRecording(table_, use, fs_->value(), out_->text());
    if (!err.isEmpty()) {
        info_->setText("<span style='color:" + Theme::alarm().name() + "'>" + err.toHtmlEscaped() + "</span>");
        return;
    }
    written_ = out_->text();
    QDialog::accept();
}

}  // namespace studio
