#pragma once

// Settings panel generated from a block's parameter descriptions (catalogue JSON).

#include <nlohmann/json.hpp>

#include <QWidget>

class QFormLayout;

namespace studio {

// Removes all rows. Widgets are deleted later, so this is safe even when called from a
// signal of one of them.
void clearForm(QFormLayout* form);

class ParamForm : public QWidget {
    Q_OBJECT
public:
    explicit ParamForm(QWidget* parent = nullptr);

    // `specs`: the block's "params" array from the catalogue; `values`: current params.
    void build(const nlohmann::json& specs, const nlohmann::json& values);

signals:
    void changed(const nlohmann::json& params);

private:
    void emitValue(const std::string& key, const nlohmann::json& v);

    QFormLayout* form_;
    nlohmann::json values_ = nlohmann::json::object();
    nlohmann::json defaults_ = nlohmann::json::object();
};

}  // namespace studio
