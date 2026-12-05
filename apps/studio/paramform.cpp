#include "paramform.h"
#include "theme.h"

#include "project.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>

#include <cmath>
#include <limits>

namespace studio {

void clearForm(QFormLayout* form) {
    while (form->rowCount() > 0) {
        const QFormLayout::TakeRowResult row = form->takeRow(0);
        for (QLayoutItem* item : {row.labelItem, row.fieldItem}) {
            if (!item) continue;
            if (QWidget* w = item->widget()) {
                w->blockSignals(true);  // a widget on its way out must not edit the next block
                for (auto* c : w->findChildren<QWidget*>()) c->blockSignals(true);
                w->hide();
                w->deleteLater();
            }
            delete item;
        }
    }
}

ParamForm::ParamForm(QWidget* parent) : QWidget(parent) {
    form_ = new QFormLayout(this);
    form_->setContentsMargins(0, 0, 0, 0);
    form_->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
}

void ParamForm::emitValue(const std::string& key, const nlohmann::json& v) {
    // Only values that differ from the default are stored, so the pipeline file lists exactly
    // what the user changed (and changing a value back restores the original file).
    if (defaults_.contains(key) && defaults_[key] == v) values_.erase(key);
    else values_[key] = v;
    emit changed(values_);
}

void ParamForm::build(const nlohmann::json& specs, const nlohmann::json& values) {
    clearForm(form_);
    values_ = values.is_object() ? values : nlohmann::json::object();
    values_.erase("learned");
    defaults_ = nlohmann::json::object();
    if (specs.is_array()) {
        for (const auto& s : specs) {
            if (s.contains("default") && !s["default"].is_null()) defaults_[s.value("key", "")] = s["default"];
        }
    }

    if (!specs.is_array() || specs.empty()) {
        auto* none = new QLabel("This block has no settings.");
        none->setProperty("role", "hint");
        form_->addRow(none);
        return;
    }

    for (const auto& s : specs) {
        const std::string key = s.value("key", "");
        const std::string type = s.value("type", "");
        const QString unit = toQ(s.value("unit", ""));
        const QString tip = toQ(s.value("description", ""));
        const nlohmann::json current = values_.contains(key) ? values_[key] : s.value("default", nlohmann::json());
        QWidget* w = nullptr;

        if (type == "number") {
            auto* sb = new QDoubleSpinBox;
            const double lo = s.contains("min") ? s["min"].get<double>() : -1e12;
            const double hi = s.contains("max") ? s["max"].get<double>() : 1e12;
            sb->setRange(std::max(lo, -1e12), std::min(hi, 1e12));
            sb->setDecimals(4);
            const double v = current.is_number() ? current.get<double>() : 0.0;
            sb->setSingleStep(v != 0 ? std::pow(10.0, std::floor(std::log10(std::fabs(v))) - 1) : 0.1);
            sb->setValue(v);
            if (!unit.isEmpty()) sb->setSuffix(" " + unit);
            sb->setKeyboardTracking(false);
            connect(sb, &QDoubleSpinBox::valueChanged, this, [this, key](double x) { emitValue(key, x); });
            w = sb;
        } else if (type == "integer") {
            auto* sb = new QSpinBox;
            const double lo = s.contains("min") ? s["min"].get<double>() : -1e9;
            const double hi = s.contains("max") ? s["max"].get<double>() : 1e9;
            sb->setRange(static_cast<int>(std::max(lo, -2e9)), static_cast<int>(std::min(hi, 2e9)));
            sb->setValue(current.is_number() ? static_cast<int>(current.get<double>()) : 0);
            if (!unit.isEmpty()) sb->setSuffix(" " + unit);
            sb->setKeyboardTracking(false);
            connect(sb, &QSpinBox::valueChanged, this, [this, key](int x) { emitValue(key, x); });
            w = sb;
        } else if (type == "bool") {
            auto* cb = new QCheckBox;
            cb->setChecked(current.is_boolean() && current.get<bool>());
            connect(cb, &QCheckBox::toggled, this, [this, key](bool x) { emitValue(key, x); });
            w = cb;
        } else if (type == "enum") {
            auto* cb = new QComboBox;
            for (const auto& o : s.value("options", nlohmann::json::array())) cb->addItem(toQ(o.get<std::string>()));
            cb->setCurrentText(current.is_string() ? toQ(current.get<std::string>()) : QString());
            connect(cb, &QComboBox::currentTextChanged, this, [this, key](const QString& x) { emitValue(key, fromQ(x)); });
            w = cb;
        } else if (type == "string") {
            auto* le = new QLineEdit(current.is_string() ? toQ(current.get<std::string>()) : QString());
            connect(le, &QLineEdit::editingFinished, this, [this, key, le] { emitValue(key, fromQ(le->text())); });
            w = le;
        } else if (type == "number_list") {
            QStringList parts;
            if (current.is_array()) for (const auto& v : current) parts << QString::number(v.get<double>(), 'g', 10);
            auto* le = new QLineEdit(parts.join(", "));
            le->setPlaceholderText("comma-separated numbers");
            connect(le, &QLineEdit::editingFinished, this, [this, key, le] {
                nlohmann::json arr = nlohmann::json::array();
                bool ok = true;
                for (const auto& p : le->text().split(',', Qt::SkipEmptyParts)) {
                    bool good = false;
                    const double v = p.trimmed().toDouble(&good);
                    ok = ok && good;
                    arr.push_back(v);
                }
                le->setStyleSheet(ok ? QString() : "border: 1px solid " + Theme::alarm().name() + ";");
                if (ok) emitValue(key, arr);
            });
            w = le;
        }
        if (!w) continue;
        w->setToolTip(tip);
        auto* label = new QLabel(toQ(s.value("label", key)));
        label->setToolTip(tip);
        form_->addRow(label, w);
    }
}

}  // namespace studio

// Compiled here rather than in the AUTOMOC bundle: with the bundle's other headers in front,
// checking QDebug << nlohmann::json tries json's implicit conversion to the incomplete Windows MSG.
#include "moc_paramform.cpp"
