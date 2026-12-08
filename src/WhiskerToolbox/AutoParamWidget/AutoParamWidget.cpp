#include "AutoParamWidget.hpp"

#include "ParameterSchema/ParameterSchema.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPushButton>
#include <QSizePolicy>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <rfl/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace {

AutoParamWidget::FileDialogOpener defaultFileDialogOpener() {
    return [](QWidget * parent,
              QString const & /*dialog_id*/,
              QString const & caption,
              QString const & filter,
              QString const & fallback_dir,
              PathFieldKind kind) -> QString {
        switch (kind) {
            case PathFieldKind::DirectoryPath:
                return QFileDialog::getExistingDirectory(parent, caption, fallback_dir);
            case PathFieldKind::SaveFilePath:
                return QFileDialog::getSaveFileName(parent, caption, fallback_dir, filter);
            case PathFieldKind::FilePath:
            case PathFieldKind::None:
                return QFileDialog::getOpenFileName(parent, caption, fallback_dir, filter);
        }
        return {};
    };
}

[[nodiscard]] int clampDoubleToInt(double v) {
    constexpr auto kMin = static_cast<double>(std::numeric_limits<int>::lowest());
    constexpr auto kMax = static_cast<double>(std::numeric_limits<int>::max());
    return static_cast<int>(std::clamp(v, kMin, kMax));
}

AutoParamWidget::FileDialogOpener s_file_dialog_opener = defaultFileDialogOpener();
std::unordered_map<QString, std::function<QString()>> s_dialog_fallbacks;

[[nodiscard]] QString resolveDialogFallback(QString const & dialog_id) {
    if (dialog_id.isEmpty()) {
        return {};
    }
    auto const it = s_dialog_fallbacks.find(dialog_id);
    if (it == s_dialog_fallbacks.end() || !it->second) {
        return {};
    }
    return it->second();
}

[[nodiscard]] std::string_view trimHorizontalWhitespace(std::string_view sv) {
    auto const start = sv.find_first_not_of(" \t");
    if (start == std::string_view::npos) {
        return {};
    }
    auto const end = sv.find_last_not_of(" \t");
    return sv.substr(start, end - start + 1);
}

[[nodiscard]] std::optional<int> parseIntToken(std::string_view token) {
    int value = 0;
    auto const * const begin = token.data();
    auto const * const end = token.data() + token.size();
    auto const [ptr, ec] = std::from_chars(begin, end, value);
    if (ec != std::errc{} || ptr != end) {
        return std::nullopt;
    }
    return value;
}

[[nodiscard]] std::optional<double> parseDoubleToken(std::string_view token) {
    double value = 0.0;
    auto const * const begin = token.data();
    auto const * const end = token.data() + token.size();
    auto const [ptr, ec] = std::from_chars(begin, end, value);
    if (ec != std::errc{} || ptr != end || !std::isfinite(value)) {
        return std::nullopt;
    }
    if (value == 0.0) {
        value = 0.0;// Normalize -0.0 to 0.0 for deterministic JSON round-trip
    }
    return value;
}

[[nodiscard]] QString formatDoubleShortest(double value) {
    if (value == 0.0) {
        value = 0.0;
    }
    std::array<char, 64> buf{};
    auto const [ptr, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), value);
    if (ec == std::errc{}) {
        return QString::fromUtf8(buf.data(), static_cast<qsizetype>(ptr - buf.data()));
    }
    return QString::number(value, 'g', 17);
}

enum class CsvElementKind {
    Int,
    Float,
    String,
};

[[nodiscard]] CsvElementKind parseCsvElementKind(std::string_view element_type) {
    if (element_type == "int") {
        return CsvElementKind::Int;
    }
    if (element_type == "float" || element_type == "double") {
        return CsvElementKind::Float;
    }
    return CsvElementKind::String;
}

[[nodiscard]] std::string_view truncateAtNul(std::string_view s) noexcept {
    auto const nul = s.find('\0');
    return nul == std::string_view::npos ? s : s.substr(0, nul);
}

[[nodiscard]] QString toSafeQString(std::string_view s) {
    auto const safe = truncateAtNul(s);
    return QString::fromUtf8(safe.data(), static_cast<qsizetype>(safe.size()));
}

[[nodiscard]] rfl::Generic::Array parseCsvToGenericArray(
        std::string_view text,
        CsvElementKind kind) {
    rfl::Generic::Array arr;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        auto const comma = text.find(',', pos);
        auto const raw_token = (comma == std::string_view::npos)
                                       ? text.substr(pos)
                                       : text.substr(pos, comma - pos);
        auto const token = trimHorizontalWhitespace(truncateAtNul(raw_token));
        if (!token.empty()) {
            switch (kind) {
                case CsvElementKind::Int:
                    if (auto const parsed = parseIntToken(token)) {
                        arr.emplace_back(*parsed);
                    }
                    break;
                case CsvElementKind::Float:
                    if (auto const parsed = parseDoubleToken(token)) {
                        arr.emplace_back(*parsed);
                    }
                    break;
                case CsvElementKind::String:
                    arr.emplace_back(std::string{token});
                    break;
            }
        }
        if (comma == std::string_view::npos) {
            break;
        }
        pos = comma + 1;
    }
    return arr;
}

void populateComboItems(QComboBox * combo, ParameterFieldDescriptor const & desc) {
    if (desc.include_none_sentinel) {
        combo->addItem(QStringLiteral("(None)"), QVariant(QString{}));
    }
    for (std::size_t i = 0; i < desc.allowed_values.size(); ++i) {
        auto const & raw = desc.allowed_values[i];
        QString const raw_qstr = toSafeQString(raw);
        QString const label = (i < desc.allowed_value_labels.size() &&
                               !desc.allowed_value_labels[i].empty())
                                      ? toSafeQString(desc.allowed_value_labels[i])
                                      : raw_qstr;
        combo->addItem(label, QVariant(raw_qstr));
    }
}

void selectComboByRawValue(QComboBox * combo,
                           std::string const & raw_value,
                           bool include_none_sentinel) {
    QString const raw_qstr = toSafeQString(raw_value);
    int idx = combo->findData(QVariant(raw_qstr));
    if (idx < 0) {
        QString const target = (include_none_sentinel && raw_value.empty())
                                       ? QStringLiteral("(None)")
                                       : raw_qstr;
        idx = combo->findText(target);
    }
    if (idx >= 0) {
        combo->setCurrentIndex(idx);
    }
}

[[nodiscard]] std::string readComboRawValue(QComboBox const * combo,
                                            bool include_none_sentinel) {
    if (combo->currentIndex() < 0) {
        return {};
    }
    auto const data = combo->currentData();
    if (data.isValid() && data.typeId() == QMetaType::QString) {
        return data.toString().toStdString();
    }
    auto text = combo->currentText().toStdString();
    if (include_none_sentinel && text == "(None)") {
        return {};
    }
    return text;
}

}// namespace

void AutoParamWidget::setFileDialogOpener(FileDialogOpener opener) {
    s_file_dialog_opener = opener ? std::move(opener) : defaultFileDialogOpener();
}

void AutoParamWidget::registerDialogFallback(QString const & dialog_id,
                                             std::function<QString()> resolver) {
    if (dialog_id.isEmpty()) {
        return;
    }
    s_dialog_fallbacks[dialog_id] = std::move(resolver);
}

// ============================================================================
// Construction / Destruction
// ============================================================================

AutoParamWidget::AutoParamWidget(QWidget * parent)
    : QWidget(parent) {
    _main_layout = new QVBoxLayout(this);
    _main_layout->setContentsMargins(0, 0, 0, 0);
    _main_layout->setSpacing(4);

    _form_layout = new QFormLayout();
    _form_layout->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    _main_layout->addLayout(_form_layout);

    // Advanced section (initially hidden)
    _advanced_group = new QGroupBox(tr("Advanced"), this);
    _advanced_group->setCheckable(true);
    _advanced_group->setChecked(false);
    _advanced_group->setVisible(false);
    _advanced_layout = new QFormLayout();
    _advanced_group->setLayout(_advanced_layout);
    _main_layout->addWidget(_advanced_group);

    _main_layout->addStretch();
}

AutoParamWidget::~AutoParamWidget() = default;

// ============================================================================
// setSchema — Rebuild form from ParameterSchema
// ============================================================================

void AutoParamWidget::setSchema(ParameterSchema const & schema) {
    clearLayout();

    bool has_advanced = false;

    for (auto const & desc: schema.fields) {
        if (desc.is_advanced) {
            if (!desc.is_hidden) {
                has_advanced = true;
            }
            buildFieldRow(desc, _advanced_layout, _field_rows);
        } else {
            buildFieldRow(desc, _form_layout, _field_rows);
        }
    }

    _advanced_group->setVisible(has_advanced);
}

// ============================================================================
// buildFieldRow — Create widgets for a single field descriptor
// ============================================================================

void AutoParamWidget::buildFieldRow(ParameterFieldDescriptor const & desc,
                                    QFormLayout * layout,
                                    std::vector<FieldRow> & target_rows) {
    // Plain nested struct fields get a grouped sub-form
    if (desc.type_name == "struct" && desc.nested_schema) {
        buildNestedStructRow(desc, layout, target_rows);
        return;
    }

    // Variant (TaggedUnion) fields get a specialized layout
    if (desc.is_variant) {
        buildVariantRow(desc, layout, target_rows);
        return;
    }

    // Vector fields get a specialized layout (multi-select list or CSV input)
    if (desc.is_vector) {
        buildVectorFieldRow(desc, layout, target_rows);
        return;
    }

    FieldRow row;
    row.field_name = desc.name;
    row.type_name = desc.type_name;
    row.is_optional = desc.is_optional;

    // Create the value widget based on type
    QWidget * value_widget = nullptr;

    if (desc.type_name == "float" || desc.type_name == "double") {
        auto * spin = new QDoubleSpinBox(this);
        spin->setDecimals(6);
        spin->setSingleStep(0.1);

        // Set range from constraints (or use very wide defaults)
        double min_val = desc.min_value.value_or(-1e9);
        double max_val = desc.max_value.value_or(1e9);

        // Nudge bounds for exclusive constraints
        if (desc.is_exclusive_min && desc.min_value.has_value()) {
            min_val = desc.min_value.value() + std::numeric_limits<double>::epsilon() * 100;
        }
        if (desc.is_exclusive_max && desc.max_value.has_value()) {
            max_val = desc.max_value.value() - std::numeric_limits<double>::epsilon() * 100;
        }

        spin->setRange(min_val, max_val);

        // Apply default value if available, otherwise 0.0
        if (desc.default_value_json.has_value()) {
            auto def_result = rfl::json::read<rfl::Generic>(desc.default_value_json.value());
            if (def_result) {
                auto const & val = def_result.value().get();
                if (auto const * d = std::get_if<double>(&val)) {
                    spin->setValue(*d);
                } else if (auto const * i = std::get_if<int64_t>(&val)) {
                    spin->setValue(static_cast<double>(*i));
                }
            }
        } else {
            spin->setValue(0.0);
        }

        connect(spin, &QDoubleSpinBox::valueChanged, this, &AutoParamWidget::onFieldChanged);

        row.double_spin = spin;
        value_widget = spin;

    } else if (desc.type_name == "int") {
        auto * spin = new QSpinBox(this);

        int min_val = desc.min_value.has_value()
                              ? clampDoubleToInt(desc.min_value.value())
                              : std::numeric_limits<int>::lowest();
        int max_val = desc.max_value.has_value()
                              ? clampDoubleToInt(desc.max_value.value())
                              : std::numeric_limits<int>::max();

        if (desc.is_exclusive_min && desc.min_value.has_value() &&
            min_val < std::numeric_limits<int>::max()) {
            ++min_val;
        }
        if (desc.is_exclusive_max && desc.max_value.has_value() &&
            max_val > std::numeric_limits<int>::lowest()) {
            --max_val;
        }

        spin->setRange(min_val, max_val);

        // Apply default value if available, otherwise 0
        if (desc.default_value_json.has_value()) {
            auto def_result = rfl::json::read<rfl::Generic>(desc.default_value_json.value());
            if (def_result) {
                auto const & val = def_result.value().get();
                if (auto const * i = std::get_if<int64_t>(&val)) {
                    spin->setValue(static_cast<int>(*i));
                } else if (auto const * d = std::get_if<double>(&val)) {
                    spin->setValue(static_cast<int>(*d));
                }
            }
        } else {
            spin->setValue(0);
        }

        connect(spin, &QSpinBox::valueChanged, this, &AutoParamWidget::onFieldChanged);

        row.int_spin = spin;
        value_widget = spin;

    } else if (desc.type_name == "bool") {
        auto * check = new QCheckBox(this);

        // Apply default value if available, otherwise false
        if (desc.default_value_json.has_value()) {
            auto def_result = rfl::json::read<rfl::Generic>(desc.default_value_json.value());
            if (def_result) {
                auto const & val = def_result.value().get();
                if (auto const * b = std::get_if<bool>(&val)) {
                    check->setChecked(*b);
                }
            }
        } else {
            check->setChecked(false);
        }

        connect(check, &QCheckBox::toggled, this, &AutoParamWidget::onFieldChanged);

        row.bool_check = check;
        value_widget = check;

    } else if ((desc.type_name == "std::string" || desc.type_name == "enum") &&
               (!desc.allowed_values.empty() || desc.dynamic_combo)) {
        auto * combo = new QComboBox(this);
        populateComboItems(combo, desc);

        // Apply default value if available
        if (desc.default_value_json.has_value()) {
            auto def_result = rfl::json::read<rfl::Generic>(desc.default_value_json.value());
            if (def_result) {
                auto const & val = def_result.value().get();
                if (auto const * s = std::get_if<std::string>(&val)) {
                    selectComboByRawValue(combo, *s, desc.include_none_sentinel);
                }
            }
        }

        connect(combo, &QComboBox::currentIndexChanged, this, &AutoParamWidget::onFieldChanged);

        row.combo_box = combo;
        row.include_none_sentinel = desc.include_none_sentinel;
        value_widget = combo;

    } else {
        // Default to QLineEdit for std::string and unknown types
        auto * edit = new QLineEdit(this);

        // Apply default value if available
        if (desc.default_value_json.has_value()) {
            auto def_result = rfl::json::read<rfl::Generic>(desc.default_value_json.value());
            if (def_result) {
                auto const & val = def_result.value().get();
                if (auto const * s = std::get_if<std::string>(&val)) {
                    edit->setText(QString::fromStdString(*s));
                }
            }
        }

        connect(edit, &QLineEdit::textChanged, this, &AutoParamWidget::onFieldChanged);

        row.line_edit = edit;
        value_widget = edit;
    }

    if (!desc.is_hidden && desc.path_field_kind != PathFieldKind::None && row.line_edit != nullptr) {
        value_widget = buildPathFieldWidget(desc, row, value_widget);
    }

    // For optional fields, wrap with a checkbox gate
    if (desc.is_optional && value_widget) {
        auto * container = new QWidget(this);
        auto * h_layout = new QHBoxLayout(container);
        h_layout->setContentsMargins(0, 0, 0, 0);
        h_layout->setSpacing(4);

        auto * gate = new QCheckBox(this);
        gate->setToolTip(tr("Enable this parameter (unchecked = use default)"));
        gate->setChecked(false);

        h_layout->addWidget(gate);
        h_layout->addWidget(value_widget, 1);

        // Disable the value widget when unchecked
        value_widget->setEnabled(false);
        connect(gate, &QCheckBox::toggled, value_widget, &QWidget::setEnabled);
        connect(gate, &QCheckBox::toggled, this, &AutoParamWidget::onFieldChanged);

        row.optional_gate = gate;

        attachRowWidget(desc, layout, container);
    } else if (value_widget) {
        attachRowWidget(desc, layout, value_widget);
    }

    // Set tooltip if available
    if (!desc.tooltip.empty() && value_widget) {
        value_widget->setToolTip(QString::fromStdString(desc.tooltip));
    }

    target_rows.push_back(std::move(row));
}

// ============================================================================
// buildPathFieldWidget — QLineEdit + Browse for file/directory path fields
// ============================================================================

QWidget * AutoParamWidget::buildPathFieldWidget(ParameterFieldDescriptor const & desc,
                                                FieldRow & row,
                                                QWidget * value_widget) {
    auto * container = new QWidget(this);
    auto * h_layout = new QHBoxLayout(container);
    h_layout->setContentsMargins(0, 0, 0, 0);
    h_layout->setSpacing(4);

    h_layout->addWidget(value_widget, 1);

    auto * browse = new QPushButton(tr("Browse…"), this);
    h_layout->addWidget(browse);

    PathFieldKind const kind = desc.path_field_kind;
    QString const dialog_id = QString::fromStdString(desc.file_dialog_id);
    QString const custom_filter = QString::fromStdString(desc.file_filter);
    QString caption;
    switch (kind) {
        case PathFieldKind::DirectoryPath:
            caption = tr("Select Directory");
            break;
        case PathFieldKind::SaveFilePath:
            caption = tr("Save File");
            break;
        case PathFieldKind::FilePath:
        case PathFieldKind::None:
            caption = tr("Select File");
            break;
    }

    connect(browse, &QPushButton::clicked, this,
            [this, line_edit = row.line_edit, kind, dialog_id, caption, custom_filter]() {
                if (line_edit == nullptr || !s_file_dialog_opener) {
                    return;
                }

                QString const fallback = resolveDialogFallback(dialog_id);
                QString filter;
                if (kind != PathFieldKind::DirectoryPath) {
                    filter = custom_filter.isEmpty()
                                     ? QStringLiteral("JSON Files (*.json);;All Files (*)")
                                     : custom_filter;
                }

                QString const selected = s_file_dialog_opener(
                        this,
                        dialog_id,
                        caption,
                        filter,
                        fallback,
                        kind);

                if (!selected.isEmpty()) {
                    line_edit->setText(selected);
                }
            });

    if (!desc.tooltip.empty()) {
        value_widget->setToolTip(QString::fromStdString(desc.tooltip));
        browse->setToolTip(QString::fromStdString(desc.tooltip));
    }

    return container;
}

// ============================================================================
// buildVectorFieldRow — Create multi-select list or CSV input for vector fields
// ============================================================================

namespace {

/// Maximum visible height for the multi-select QListWidget (pixels)
constexpr int kMaxListWidgetHeight = 200;

}// anonymous namespace

void AutoParamWidget::buildVectorFieldRow(ParameterFieldDescriptor const & desc,
                                          QFormLayout * layout,
                                          std::vector<FieldRow> & target_rows) {
    FieldRow row;
    row.field_name = desc.name;
    row.type_name = desc.type_name;
    row.is_optional = false;// per user preference: no optional vector support
    row.is_vector_field = true;
    row.vector_element_type = desc.vector_element_type;

    QWidget * value_widget = nullptr;

    bool const use_multi_select = (desc.vector_element_type == "std::string") && desc.dynamic_combo;

    if (use_multi_select) {
        // Multi-select QListWidget with checkable items
        auto * list = new QListWidget(this);
        list->setSelectionMode(QAbstractItemView::NoSelection);
        list->setMaximumHeight(kMaxListWidgetHeight);

        // Populate with static allowed_values if any (items start checked by default)
        for (auto const & val: desc.allowed_values) {
            auto * item = new QListWidgetItem(QString::fromStdString(val), list);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(Qt::Checked);
        }

        // Apply defaults from JSON array: uncheck items not in the default list
        if (desc.default_value_json.has_value()) {
            auto def_result = rfl::json::read<rfl::Generic>(desc.default_value_json.value());
            if (def_result) {
                auto const * arr = std::get_if<rfl::Generic::Array>(&def_result.value().get());
                if (arr) {
                    std::vector<std::string> defaults;
                    for (auto const & elem: *arr) {
                        if (auto const * s = std::get_if<std::string>(&elem.get())) {
                            defaults.push_back(*s);
                        }
                    }
                    for (int i = 0; i < list->count(); ++i) {
                        auto * item = list->item(i);
                        auto text = item->text().toStdString();
                        bool const in_defaults = std::ranges::find(defaults, text) != defaults.end();
                        item->setCheckState(in_defaults ? Qt::Checked : Qt::Unchecked);
                    }
                }
            }
        }

        connect(list, &QListWidget::itemChanged, this, &AutoParamWidget::onFieldChanged);

        row.multi_select_list = list;
        value_widget = list;

    } else {
        // CSV line edit for vector<int>, vector<float>, or free-form vector<string>
        auto * edit = new QLineEdit(this);

        if (desc.vector_element_type == "int") {
            edit->setPlaceholderText(tr("e.g., 1, 2, 3, 10"));
        } else if (desc.vector_element_type == "float" || desc.vector_element_type == "double") {
            edit->setPlaceholderText(tr("e.g., 0.5, 1.0, 2.5"));
        } else {
            edit->setPlaceholderText(tr("e.g., key1, key2, key3"));
        }

        // Apply default from JSON array
        if (desc.default_value_json.has_value()) {
            auto def_result = rfl::json::read<rfl::Generic>(desc.default_value_json.value());
            if (def_result) {
                auto const * arr = std::get_if<rfl::Generic::Array>(&def_result.value().get());
                if (arr) {
                    QStringList parts;
                    for (auto const & elem: *arr) {
                        if (auto const * s = std::get_if<std::string>(&elem.get())) {
                            parts.append(QString::fromStdString(*s));
                        } else if (auto const * d = std::get_if<double>(&elem.get())) {
                            parts.append(QString::number(*d));
                        } else if (auto const * i = std::get_if<int64_t>(&elem.get())) {
                            parts.append(QString::number(*i));
                        }
                    }
                    edit->setText(parts.join(QStringLiteral(", ")));
                }
            }
        }

        connect(edit, &QLineEdit::editingFinished, this, &AutoParamWidget::onFieldChanged);

        row.csv_input = edit;
        value_widget = edit;
    }

    if (value_widget) {
        attachRowWidget(desc, layout, value_widget);
        if (!desc.tooltip.empty()) {
            value_widget->setToolTip(QString::fromStdString(desc.tooltip));
        }
    }

    target_rows.push_back(std::move(row));
}

// ============================================================================
// buildVariantRow — Create combo box + stacked sub-forms for a variant field
// ============================================================================

void AutoParamWidget::buildVariantRow(ParameterFieldDescriptor const & desc,
                                      QFormLayout * layout,
                                      std::vector<FieldRow> & target_rows) {
    FieldRow row;
    row.field_name = desc.name;
    row.type_name = "variant";
    row.is_variant = true;
    row.variant_discriminator = desc.variant_discriminator;

    // Container widget holds combo + stacked widget vertically
    auto * container = new QWidget(this);
    auto * v_layout = new QVBoxLayout(container);
    v_layout->setContentsMargins(0, 0, 0, 0);
    v_layout->setSpacing(4);

    // Combo box for selecting the active alternative
    // Each item stores its stack index as user-data so updateVariantAlternatives
    // can filter alternatives without breaking the combo→stack mapping.
    auto * combo = new QComboBox(this);
    for (size_t i = 0; i < desc.variant_alternatives.size(); ++i) {
        auto const & alt = desc.variant_alternatives[i];
        combo->addItem(QString::fromStdString(alt.tag), QVariant(static_cast<int>(i)));
        row.variant_all_tags.push_back(alt.tag);
    }
    v_layout->addWidget(combo);
    row.variant_combo = combo;

    // Stacked widget: one page per alternative, each with its own form layout
    auto * stack = new QStackedWidget(this);
    row.variant_sub_rows.resize(desc.variant_alternatives.size());

    for (size_t i = 0; i < desc.variant_alternatives.size(); ++i) {
        auto const & alt = desc.variant_alternatives[i];
        auto * page = new QWidget(this);
        auto * page_layout = new QFormLayout(page);
        page_layout->setContentsMargins(4, 4, 4, 4);
        page_layout->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

        // Build sub-field rows for this alternative's schema
        for (auto const & sub_desc: alt.schema->fields) {
            FieldRow sub_row;
            sub_row.field_name = sub_desc.name;
            sub_row.type_name = sub_desc.type_name;
            sub_row.is_optional = sub_desc.is_optional;

            QWidget * value_widget = nullptr;

            if (sub_desc.type_name == "float" || sub_desc.type_name == "double") {
                auto * spin = new QDoubleSpinBox(page);
                spin->setDecimals(6);
                spin->setSingleStep(0.1);
                double min_val = sub_desc.min_value.value_or(-1e9);
                double max_val = sub_desc.max_value.value_or(1e9);
                if (sub_desc.is_exclusive_min && sub_desc.min_value.has_value()) {
                    min_val = sub_desc.min_value.value() + std::numeric_limits<double>::epsilon() * 100;
                }
                if (sub_desc.is_exclusive_max && sub_desc.max_value.has_value()) {
                    max_val = sub_desc.max_value.value() - std::numeric_limits<double>::epsilon() * 100;
                }
                spin->setRange(min_val, max_val);
                if (sub_desc.default_value_json.has_value()) {
                    auto def_result = rfl::json::read<rfl::Generic>(sub_desc.default_value_json.value());
                    if (def_result) {
                        auto const & val = def_result.value().get();
                        if (auto const * d = std::get_if<double>(&val)) {
                            spin->setValue(*d);
                        } else if (auto const * ii = std::get_if<int64_t>(&val)) {
                            spin->setValue(static_cast<double>(*ii));
                        }
                    }
                }
                connect(spin, &QDoubleSpinBox::valueChanged, this, &AutoParamWidget::onFieldChanged);
                sub_row.double_spin = spin;
                value_widget = spin;
            } else if (sub_desc.type_name == "int") {
                auto * spin = new QSpinBox(page);
                int const min_val = sub_desc.min_value.has_value()
                                            ? clampDoubleToInt(sub_desc.min_value.value())
                                            : std::numeric_limits<int>::lowest();
                int const max_val = sub_desc.max_value.has_value()
                                            ? clampDoubleToInt(sub_desc.max_value.value())
                                            : std::numeric_limits<int>::max();
                spin->setRange(min_val, max_val);
                if (sub_desc.default_value_json.has_value()) {
                    auto def_result = rfl::json::read<rfl::Generic>(sub_desc.default_value_json.value());
                    if (def_result) {
                        auto const & val = def_result.value().get();
                        if (auto const * ii = std::get_if<int64_t>(&val)) {
                            spin->setValue(static_cast<int>(*ii));
                        } else if (auto const * d = std::get_if<double>(&val)) {
                            spin->setValue(static_cast<int>(*d));
                        }
                    }
                }
                connect(spin, &QSpinBox::valueChanged, this, &AutoParamWidget::onFieldChanged);
                sub_row.int_spin = spin;
                value_widget = spin;
            } else if (sub_desc.type_name == "bool") {
                auto * check = new QCheckBox(page);
                if (sub_desc.default_value_json.has_value()) {
                    auto def_result = rfl::json::read<rfl::Generic>(sub_desc.default_value_json.value());
                    if (def_result) {
                        auto const & val = def_result.value().get();
                        if (auto const * b = std::get_if<bool>(&val)) {
                            check->setChecked(*b);
                        }
                    }
                }
                connect(check, &QCheckBox::toggled, this, &AutoParamWidget::onFieldChanged);
                sub_row.bool_check = check;
                value_widget = check;
            } else if ((sub_desc.type_name == "std::string" || sub_desc.type_name == "enum") &&
                       (!sub_desc.allowed_values.empty() || sub_desc.dynamic_combo)) {
                auto * sub_combo = new QComboBox(page);
                populateComboItems(sub_combo, sub_desc);
                if (sub_desc.default_value_json.has_value()) {
                    auto def_result = rfl::json::read<rfl::Generic>(sub_desc.default_value_json.value());
                    if (def_result) {
                        auto const & val = def_result.value().get();
                        if (auto const * s = std::get_if<std::string>(&val)) {
                            selectComboByRawValue(sub_combo, *s, sub_desc.include_none_sentinel);
                        }
                    }
                }
                connect(sub_combo, &QComboBox::currentIndexChanged, this, &AutoParamWidget::onFieldChanged);
                sub_row.combo_box = sub_combo;
                sub_row.include_none_sentinel = sub_desc.include_none_sentinel;
                value_widget = sub_combo;
            } else {
                auto * edit = new QLineEdit(page);
                if (sub_desc.default_value_json.has_value()) {
                    auto def_result = rfl::json::read<rfl::Generic>(sub_desc.default_value_json.value());
                    if (def_result) {
                        auto const & val = def_result.value().get();
                        if (auto const * s = std::get_if<std::string>(&val)) {
                            edit->setText(QString::fromStdString(*s));
                        }
                    }
                }
                connect(edit, &QLineEdit::textChanged, this, &AutoParamWidget::onFieldChanged);
                sub_row.line_edit = edit;
                value_widget = edit;
            }

            if (value_widget) {
                if (!sub_desc.is_hidden) {
                    QString const label = QString::fromStdString(sub_desc.display_name);
                    page_layout->addRow(label, value_widget);
                    if (!sub_desc.tooltip.empty()) {
                        value_widget->setToolTip(QString::fromStdString(sub_desc.tooltip));
                    }
                } else {
                    value_widget->setParent(page);
                    value_widget->hide();
                }
            }

            row.variant_sub_rows[i].push_back(std::move(sub_row));
        }

        stack->addWidget(page);
    }
    v_layout->addWidget(stack);
    row.variant_stack = stack;

    // Set initial size policies: only the first (default) page should contribute
    // to the stacked widget's size hint. All others are set to Ignored so the
    // widget doesn't reserve space for the tallest alternative.
    for (int i = 0; i < stack->count(); ++i) {
        QWidget * page_widget = stack->widget(i);
        QSizePolicy sp = page_widget->sizePolicy();
        sp.setVerticalPolicy(i == 0 ? QSizePolicy::Preferred : QSizePolicy::Ignored);
        page_widget->setSizePolicy(sp);
    }

    // Connect combo to switch stacked widget pages using item-data stack index.
    // This supports updateVariantAlternatives() which may filter visible alternatives.
    connect(combo, &QComboBox::currentIndexChanged, this, [combo, stack, this](int) {
        if (combo->currentIndex() < 0) return;
        int const stack_idx = combo->currentData().toInt();
        stack->setCurrentIndex(stack_idx);
        for (int i = 0; i < stack->count(); ++i) {
            auto * page = stack->widget(i);
            auto sp = page->sizePolicy();
            sp.setVerticalPolicy(i == stack_idx ? QSizePolicy::Preferred : QSizePolicy::Ignored);
            page->setSizePolicy(sp);
        }
        stack->adjustSize();
        adjustSize();
    });
    connect(combo, &QComboBox::currentIndexChanged, this, &AutoParamWidget::onFieldChanged);

    // Set default if available: parse the discriminator from the default JSON
    if (desc.default_value_json.has_value()) {
        auto def_result = rfl::json::read<rfl::Generic>(desc.default_value_json.value());
        if (def_result) {
            auto const * obj = std::get_if<rfl::Generic::Object>(&def_result.value().get());
            if (obj) {
                auto disc_val = obj->get(desc.variant_discriminator);
                if (disc_val) {
                    if (auto const * s = std::get_if<std::string>(&disc_val.value().get())) {
                        int const idx = combo->findText(QString::fromStdString(*s));
                        if (idx >= 0) {
                            combo->setCurrentIndex(idx);
                        }
                    }
                }
            }
        }
    }

    attachRowWidget(desc, layout, container);

    target_rows.push_back(std::move(row));
}

// ============================================================================
// buildNestedStructRow — Create a grouped sub-form for a plain nested struct
// ============================================================================

void AutoParamWidget::buildNestedStructRow(ParameterFieldDescriptor const & desc,
                                           QFormLayout * layout,
                                           std::vector<FieldRow> & target_rows) {
    FieldRow row;
    row.field_name = desc.name;
    row.type_name = "struct";
    row.is_optional = desc.is_optional;
    row.is_nested_struct = true;

    auto * group = new QGroupBox(QString::fromStdString(desc.display_name), this);
    auto * sub_layout = new QFormLayout(group);
    sub_layout->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

    if (desc.is_optional) {
        group->setCheckable(true);
        group->setChecked(false);
        connect(group, &QGroupBox::toggled, this, &AutoParamWidget::onFieldChanged);
    }

    if (!desc.tooltip.empty()) {
        group->setToolTip(QString::fromStdString(desc.tooltip));
    }

    if (desc.nested_schema) {
        for (auto const & sub_desc: desc.nested_schema->fields) {
            buildFieldRow(sub_desc, sub_layout, row.nested_sub_rows);
        }
    }

    // Apply outer struct's default values if present (overrides inner struct defaults)
    if (desc.default_value_json.has_value()) {
        if (desc.is_optional) {
            group->setChecked(true);
        }
        rowsFromJsonObject(row.nested_sub_rows, desc.default_value_json.value());
    }

    row.nested_group = group;

    if (desc.is_hidden) {
        group->hide();
        _hidden_widgets.push_back(group);
    } else {
        // Span both columns since the QGroupBox title already shows display_name
        layout->addRow(group);
    }

    target_rows.push_back(std::move(row));
}

void AutoParamWidget::attachRowWidget(ParameterFieldDescriptor const & desc,
                                      QFormLayout * layout,
                                      QWidget * row_widget) {
    if (desc.is_hidden) {
        row_widget->hide();
        _hidden_widgets.push_back(row_widget);
    } else {
        QString const label = QString::fromStdString(desc.display_name);
        layout->addRow(label, row_widget);
    }
}

// ============================================================================
// variantSubRowsFromJson — Populate variant widgets from a JSON object string
// ============================================================================

void AutoParamWidget::variantSubRowsFromJson(FieldRow & row, std::string const & json_obj_str) {
    auto result = rfl::json::read<rfl::Generic>(json_obj_str);
    if (!result) return;

    auto const * obj = std::get_if<rfl::Generic::Object>(&result.value().get());
    if (!obj) return;

    // Set the discriminator combo box
    auto disc_val = obj->get(row.variant_discriminator);
    if (disc_val) {
        if (auto const * s = std::get_if<std::string>(&disc_val.value().get())) {
            int const idx = row.variant_combo->findText(QString::fromStdString(*s));
            if (idx >= 0) {
                row.variant_combo->setCurrentIndex(idx);
            }
        }
    }

    // Populate sub-row widgets from the JSON fields
    int const stack_idx = row.variant_combo->currentData().toInt();
    if (stack_idx < 0 || std::cmp_greater_equal(stack_idx, row.variant_sub_rows.size())) return;

    for (auto & sub: row.variant_sub_rows[static_cast<size_t>(stack_idx)]) {
        auto field_result = obj->get(sub.field_name);
        if (!field_result) continue;

        auto const & value = field_result.value().get();
        if (sub.double_spin) {
            if (auto const * num = std::get_if<double>(&value)) {
                sub.double_spin->setValue(*num);
            } else if (auto const * inum = std::get_if<int64_t>(&value)) {
                sub.double_spin->setValue(static_cast<double>(*inum));
            }
        } else if (sub.int_spin) {
            if (auto const * num = std::get_if<int64_t>(&value)) {
                sub.int_spin->setValue(static_cast<int>(*num));
            } else if (auto const * dnum = std::get_if<double>(&value)) {
                sub.int_spin->setValue(static_cast<int>(*dnum));
            }
        } else if (sub.bool_check) {
            if (auto const * b = std::get_if<bool>(&value)) {
                sub.bool_check->setChecked(*b);
            }
        } else if (sub.combo_box) {
            if (auto const * s = std::get_if<std::string>(&value)) {
                selectComboByRawValue(sub.combo_box, *s, sub.include_none_sentinel);
            }
        } else if (sub.line_edit) {
            if (auto const * s = std::get_if<std::string>(&value)) {
                sub.line_edit->setText(QString::fromStdString(*s));
            }
        }
    }
}

// ============================================================================
// toJson — Serialize current widget values to JSON
// ============================================================================

std::string AutoParamWidget::toJson() const {
    auto scalarRowToGeneric = [](FieldRow const & r) -> std::optional<rfl::Generic> {
        if (r.double_spin) {
            return rfl::Generic{r.double_spin->value()};
        }
        if (r.int_spin) {
            return rfl::Generic{r.int_spin->value()};
        }
        if (r.bool_check) {
            return rfl::Generic{r.bool_check->isChecked()};
        }
        if (r.combo_box) {
            return rfl::Generic{readComboRawValue(r.combo_box, r.include_none_sentinel)};
        }
        if (r.line_edit) {
            auto const raw = r.line_edit->text().toStdString();
            return rfl::Generic{std::string{truncateAtNul(raw)}};
        }
        return std::nullopt;
    };

    auto rowsToGenericObject =
            [&scalarRowToGeneric](auto & self,
                                  std::vector<FieldRow> const & rows) -> rfl::Generic::Object {
        rfl::Generic::Object obj;

        for (auto const & row: rows) {
            // For optional fields, skip if the gate checkbox / checkable group is unchecked
            if (row.is_optional) {
                if (row.optional_gate && !row.optional_gate->isChecked()) {
                    continue;
                }
                if (row.is_nested_struct && row.nested_group && !row.nested_group->isChecked()) {
                    continue;
                }
            }

            if (row.is_nested_struct) {
                obj[row.field_name] = self(self, row.nested_sub_rows);
            } else if (row.is_variant && row.variant_combo) {
                rfl::Generic::Object variant_obj;
                variant_obj[row.variant_discriminator] =
                        row.variant_combo->currentText().toStdString();

                int const stack_idx = row.variant_combo->currentData().toInt();
                if (stack_idx >= 0 &&
                    std::cmp_less(stack_idx, row.variant_sub_rows.size())) {
                    for (auto const & sub:
                         row.variant_sub_rows[static_cast<size_t>(stack_idx)]) {
                        if (auto val = scalarRowToGeneric(sub)) {
                            variant_obj[sub.field_name] = std::move(*val);
                        }
                    }
                }
                obj[row.field_name] = variant_obj;
            } else if (row.is_vector_field && row.multi_select_list) {
                // Multi-select list → JSON array of checked item strings
                rfl::Generic::Array arr;
                for (int i = 0; i < row.multi_select_list->count(); ++i) {
                    auto const * item = row.multi_select_list->item(i);
                    if (item->checkState() == Qt::Checked) {
                        arr.emplace_back(item->text().toStdString());
                    }
                }
                obj[row.field_name] = arr;
            } else if (row.is_vector_field && row.csv_input) {
                // CSV line edit → typed JSON array (malformed numeric tokens skipped)
                auto const text = row.csv_input->text().toStdString();
                obj[row.field_name] = parseCsvToGenericArray(
                        text, parseCsvElementKind(row.vector_element_type));
            } else if (auto val = scalarRowToGeneric(row)) {
                obj[row.field_name] = std::move(*val);
            }
        }

        return obj;
    };

    return rfl::json::write(rowsToGenericObject(rowsToGenericObject, _field_rows));
}

// ============================================================================
// rowsFromJsonObject — Populate a list of FieldRows from a JSON object string
// ============================================================================

void AutoParamWidget::rowsFromJsonObject(std::vector<FieldRow> & rows,
                                         std::string const & json_obj_str) {
    auto result = rfl::json::read<rfl::Generic>(json_obj_str);
    if (!result) {
        return;
    }

    auto const * obj = std::get_if<rfl::Generic::Object>(&result.value().get());
    if (!obj) {
        return;
    }

    for (auto & row: rows) {
        auto field_result = obj->get(row.field_name);
        bool const has_value = static_cast<bool>(field_result);

        if (row.optional_gate) {
            row.optional_gate->setChecked(has_value);
        }
        if (row.is_optional && row.is_nested_struct && row.nested_group) {
            row.nested_group->setChecked(has_value);
        }

        if (!has_value) {
            continue;
        }

        auto const & value = field_result.value().get();

        if (row.is_nested_struct) {
            if (std::holds_alternative<rfl::Generic::Object>(value)) {
                auto const nested_json = rfl::json::write(field_result.value());
                rowsFromJsonObject(row.nested_sub_rows, nested_json);
            }
        } else if (row.is_variant && row.variant_combo) {
            auto variant_json = rfl::json::write(field_result.value());
            variantSubRowsFromJson(row, variant_json);
        } else if (row.is_vector_field && row.multi_select_list) {
            auto const * arr = std::get_if<rfl::Generic::Array>(&value);
            if (arr) {
                std::vector<std::string> checked_values;
                for (auto const & elem: *arr) {
                    if (auto const * s = std::get_if<std::string>(&elem.get())) {
                        checked_values.push_back(*s);
                    }
                }
                for (int i = 0; i < row.multi_select_list->count(); ++i) {
                    auto * item = row.multi_select_list->item(i);
                    auto text = item->text().toStdString();
                    bool const should_check = std::ranges::find(checked_values, text) != checked_values.end();
                    item->setCheckState(should_check ? Qt::Checked : Qt::Unchecked);
                }
            }
        } else if (row.is_vector_field && row.csv_input) {
            auto const * arr = std::get_if<rfl::Generic::Array>(&value);
            if (arr) {
                QStringList parts;
                for (auto const & elem: *arr) {
                    if (auto const * s = std::get_if<std::string>(&elem.get())) {
                        parts.append(QString::fromStdString(*s));
                    } else if (auto const * d = std::get_if<double>(&elem.get())) {
                        parts.append(formatDoubleShortest(*d));
                    } else if (auto const * i_val = std::get_if<int64_t>(&elem.get())) {
                        parts.append(QString::number(*i_val));
                    }
                }
                row.csv_input->setText(parts.join(QStringLiteral(", ")));
            }
        } else if (row.double_spin) {
            if (auto const * num = std::get_if<double>(&value)) {
                row.double_spin->setValue(*num);
            } else if (auto const * inum = std::get_if<int64_t>(&value)) {
                row.double_spin->setValue(static_cast<double>(*inum));
            }
        } else if (row.int_spin) {
            if (auto const * num = std::get_if<int64_t>(&value)) {
                row.int_spin->setValue(static_cast<int>(*num));
            } else if (auto const * dnum = std::get_if<double>(&value)) {
                row.int_spin->setValue(clampDoubleToInt(*dnum));
            }
        } else if (row.bool_check) {
            if (auto const * b = std::get_if<bool>(&value)) {
                row.bool_check->setChecked(*b);
            }
        } else if (row.combo_box) {
            if (auto const * s = std::get_if<std::string>(&value)) {
                selectComboByRawValue(row.combo_box, *s, row.include_none_sentinel);
            }
        } else if (row.line_edit) {
            if (auto const * s = std::get_if<std::string>(&value)) {
                row.line_edit->setText(QString::fromStdString(*s));
            }
        }
    }
}

// ============================================================================
// fromJson — Populate widget values from JSON
// ============================================================================

bool AutoParamWidget::fromJson(std::string const & json) {
    auto result = rfl::json::read<rfl::Generic>(json);
    if (!result) {
        return false;
    }

    if (!std::holds_alternative<rfl::Generic::Object>(result.value().get())) {
        return false;
    }

    bool const prev_updating = _updating;
    _updating = true;

    rowsFromJsonObject(_field_rows, json);

    _updating = prev_updating;
    return true;
}

// ============================================================================
// clear — Remove all field rows
// ============================================================================

void AutoParamWidget::clear() {
    clearLayout();
}

void AutoParamWidget::setPostEditHook(PostEditHook hook) {
    _post_edit_hook = std::move(hook);
}

// ============================================================================
// Private helpers
// ============================================================================

void AutoParamWidget::clearLayout() {
    _field_rows.clear();

    for (auto * widget: _hidden_widgets) {
        widget->deleteLater();
    }
    _hidden_widgets.clear();

    // Remove all rows from form layout
    while (_form_layout->count() > 0) {
        auto * item = _form_layout->takeAt(0);
        if (auto * widget = item->widget()) {
            widget->deleteLater();
        }
        delete item;
    }

    // Remove all rows from advanced layout
    while (_advanced_layout->count() > 0) {
        auto * item = _advanced_layout->takeAt(0);
        if (auto * widget = item->widget()) {
            widget->deleteLater();
        }
        delete item;
    }

    _advanced_group->setVisible(false);
}

void AutoParamWidget::onFieldChanged() {
    if (!_updating) {
        if (_post_edit_hook) {
            auto const current = toJson();
            auto const modified = _post_edit_hook(current);
            if (modified != current) {
                // Re-populate without re-triggering the hook
                _updating = true;
                fromJson(modified);
                _updating = false;
            }
        }
        emit parametersChanged();
    }
}

// ============================================================================
// updateAllowedValues — Dynamically populate combo items for a field
// ============================================================================

void AutoParamWidget::updateAllowedValues(std::string const & field_name,
                                          std::vector<std::string> const & values) {
    bool selection_changed = false;

    auto const updateCombo = [&](QComboBox * combo, bool sentinel) {
        auto const previous_raw = readComboRawValue(combo, sentinel);
        int const previous_index = combo->currentIndex();

        // Block signals so intermediate changes don't fire parametersChanged
        bool const was_blocked = combo->signalsBlocked();
        combo->blockSignals(true);
        combo->clear();

        if (sentinel) {
            combo->addItem(QStringLiteral("(None)"), QVariant(QString{}));
        }
        for (auto const & val: values) {
            QString const qval = toSafeQString(val);
            combo->addItem(qval, QVariant(qval));
        }

        // Restore previous selection if still available
        if (previous_index >= 0) {
            int const idx = combo->findData(QVariant(toSafeQString(previous_raw)));
            if (idx >= 0) {
                combo->setCurrentIndex(idx);
            } else if (combo->count() > 0) {
                combo->setCurrentIndex(0);
            }
        } else if (combo->count() > 0) {
            combo->setCurrentIndex(0);
        }

        combo->blockSignals(was_blocked);

        if (readComboRawValue(combo, sentinel) != previous_raw ||
            (previous_index < 0 && combo->currentIndex() >= 0)) {
            selection_changed = true;
        }
    };

    auto const updateMultiSelectList = [&](QListWidget * list) {
        // Collect currently checked items to preserve selection
        std::vector<std::string> previously_checked;
        for (int i = 0; i < list->count(); ++i) {
            auto const * item = list->item(i);
            if (item->checkState() == Qt::Checked) {
                previously_checked.push_back(item->text().toStdString());
            }
        }

        bool const was_blocked = list->signalsBlocked();
        list->blockSignals(true);
        list->clear();

        bool const is_initial = previously_checked.empty();

        for (auto const & val: values) {
            QString const qval = toSafeQString(val);
            auto const normalized = qval.toStdString();
            auto * item = new QListWidgetItem(qval, list);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            if (is_initial) {
                // First population: all items checked by default
                item->setCheckState(Qt::Checked);
            } else {
                // Subsequent updates: preserve checked state
                bool const was_checked =
                        std::ranges::find(previously_checked, normalized) != previously_checked.end();
                item->setCheckState(was_checked ? Qt::Checked : Qt::Unchecked);
            }
        }

        list->blockSignals(was_blocked);
        selection_changed = true;// always re-emit since list contents changed
    };

    auto updateRows = [&](auto & self, std::vector<FieldRow> & rows) -> void {
        for (auto & row: rows) {
            if (row.field_name == field_name && row.multi_select_list) {
                updateMultiSelectList(row.multi_select_list);
            } else if (row.field_name == field_name && row.combo_box) {
                updateCombo(row.combo_box, row.include_none_sentinel);
            }

            if (row.is_nested_struct) {
                self(self, row.nested_sub_rows);
            }

            // Also search variant sub-rows (same field name may appear in multiple alternatives)
            if (row.is_variant) {
                for (auto & alt_rows: row.variant_sub_rows) {
                    for (auto & sub_row: alt_rows) {
                        if (sub_row.field_name == field_name && sub_row.combo_box) {
                            updateCombo(sub_row.combo_box, sub_row.include_none_sentinel);
                        }
                    }
                }
            }
        }
    };

    updateRows(updateRows, _field_rows);

    if (selection_changed) {
        emit parametersChanged();
    }
}

// ============================================================================
// updateVariantAlternatives — Filter visible variant alternatives by tag
// ============================================================================

void AutoParamWidget::updateVariantAlternatives(std::string const & field_name,
                                                std::vector<std::string> const & allowed_tags) {
    for (auto & row: _field_rows) {
        if (row.field_name != field_name || !row.is_variant || !row.variant_combo) {
            continue;
        }

        auto const previous_tag = row.variant_combo->currentText().toStdString();

        bool const was_blocked = row.variant_combo->signalsBlocked();
        row.variant_combo->blockSignals(true);
        row.variant_combo->clear();

        for (size_t i = 0; i < row.variant_all_tags.size(); ++i) {
            auto const & tag = row.variant_all_tags[i];
            if (std::ranges::find(allowed_tags, tag) != allowed_tags.end()) {
                row.variant_combo->addItem(
                        QString::fromStdString(tag),
                        QVariant(static_cast<int>(i)));
            }
        }

        // Restore previous selection if still allowed
        int new_idx = row.variant_combo->findText(QString::fromStdString(previous_tag));
        if (new_idx < 0 && row.variant_combo->count() > 0) {
            new_idx = 0;
        }
        if (new_idx >= 0) {
            row.variant_combo->setCurrentIndex(new_idx);
        }

        row.variant_combo->blockSignals(was_blocked);

        // Update stack to show the correct page
        if (row.variant_combo->currentIndex() >= 0 && row.variant_stack) {
            int const stack_idx = row.variant_combo->currentData().toInt();
            row.variant_stack->setCurrentIndex(stack_idx);
            for (int i = 0; i < row.variant_stack->count(); ++i) {
                auto * page = row.variant_stack->widget(i);
                auto sp = page->sizePolicy();
                sp.setVerticalPolicy(i == stack_idx ? QSizePolicy::Preferred : QSizePolicy::Ignored);
                page->setSizePolicy(sp);
            }
            row.variant_stack->adjustSize();
        }

        if (previous_tag != row.variant_combo->currentText().toStdString()) {
            emit parametersChanged();
        }
        return;
    }
}
