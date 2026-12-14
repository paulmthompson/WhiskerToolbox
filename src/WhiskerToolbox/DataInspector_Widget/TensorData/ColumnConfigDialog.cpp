#include "ColumnConfigDialog.hpp"

#include "TensorDesigner.hpp"// For DesignerRowType

#include "DataManager/DataManager.hpp"

//https://stackoverflow.com/questions/72533139/libtorch-errors-when-used-with-qt-opencv-and-point-cloud-library
#undef slots
#include "TransformsV2/core/TensorColumnBuilders.hpp"
#define slots Q_SLOTS

#include <nlohmann/json.hpp>

//https://stackoverflow.com/questions/72533139/libtorch-errors-when-used-with-qt-opencv-and-point-cloud-library
#undef slots
#include "TransformsV2/io/PipelineLoader.hpp"
#define slots Q_SLOTS

#include "AutoParamWidget/AutoParamWidget.hpp"
#include "EditorState/OperationContext.hpp"
#include "TransformsV2_Widget/UI/PipelineLibraryDialog.hpp"
#include <QCheckBox>


#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTextEdit>
#include <QVBoxLayout>

using namespace Neuralyzer::TensorBuilders;

// =============================================================================
// Construction
// =============================================================================

ColumnConfigDialog::ColumnConfigDialog(
        std::shared_ptr<DataManager> data_manager,
        DesignerRowType row_type,
        EditorLib::OperationContext * operation_context,
        QString pipeline_library_dir,
        std::string row_source_key,
        QWidget * parent)
    : QDialog(parent),
      _data_manager(std::move(data_manager)),
      _row_type(row_type),
      _row_source_key(std::move(row_source_key)),
      _operation_context(operation_context),
      _requester_id(EditorLib::EditorInstanceId::generate().toString()),
      _pipeline_library_dir(std::move(pipeline_library_dir)) {
    _modifier_registry = Neuralyzer::TensorDesign::createBuiltInRowModifierRegistry();
    _aggregator_registry = Neuralyzer::TensorDesign::createBuiltInColumnAggregatorRegistry();
    _setupUi();
    _connectSignals();
    _populateSourceKeys();
}

ColumnConfigDialog::ColumnConfigDialog(
        std::shared_ptr<DataManager> data_manager,
        DesignerRowType row_type,
        ColumnRecipe const & recipe,
        EditorLib::OperationContext * operation_context,
        QString pipeline_library_dir,
        std::string row_source_key,
        QWidget * parent)
    : QDialog(parent),
      _data_manager(std::move(data_manager)),
      _row_type(row_type),
      _row_source_key(std::move(row_source_key)),
      _operation_context(operation_context),
      _requester_id(EditorLib::EditorInstanceId::generate().toString()),
      _pipeline_library_dir(std::move(pipeline_library_dir)) {
    _modifier_registry = Neuralyzer::TensorDesign::createBuiltInRowModifierRegistry();
    _aggregator_registry = Neuralyzer::TensorDesign::createBuiltInColumnAggregatorRegistry();
    _setupUi();
    _connectSignals();
    _populateSourceKeys();
    _applyRecipe(recipe);
}

ColumnConfigDialog::~ColumnConfigDialog() {
    _cleanupPendingOperation();
}

// =============================================================================
// Public API
// =============================================================================

std::vector<ColumnRecipe> ColumnConfigDialog::getRecipes() const {
    // Interval property takes priority — no pipeline needed
    if (_interval_property_group && _interval_property_group->isChecked()) {
        ColumnRecipe recipe;
        recipe.column_name = _name_edit->text().toStdString();
        // Source key is optional for interval property, but we can set it if selected
        int const source_idx = _source_combo->currentIndex();
        if (source_idx >= 0) {
            recipe.source_key = _source_combo->currentData().toString().toStdString();
        }

        int const prop_idx = _interval_property_combo->currentIndex();
        switch (prop_idx) {
            case 0:
                recipe.interval_property = IntervalProperty::Start;
                break;
            case 1:
                recipe.interval_property = IntervalProperty::End;
                break;
            case 2:
                recipe.interval_property = IntervalProperty::Duration;
                break;
            default:
                break;
        }
        recipe.pipeline_json.clear();
        return {recipe};
    }

    if (_advanced_mode_check && !_advanced_mode_check->isChecked()) {
        // Preset mode
        Neuralyzer::TensorDesign::ColumnRecipePresetArgs args;
        args.source_key = _source_combo->currentIndex() >= 0 ? _source_combo->currentData().toString().toStdString() : "";
        args.output_name = _name_edit->text().toStdString();

        std::string row_pipeline_json;
        std::vector<Neuralyzer::TensorBuilders::PipelineValueBindingRecipe> bindings;

        if (_row_modifier_check->isChecked()) {
            auto const mod_id = _row_modifier_combo->currentData().toString().toStdString();
            if (auto const * mod_desc = _modifier_registry.find(mod_id)) {
                auto params_json = _row_modifier_params->toJson();
                auto parsed_params = nlohmann::json::parse(params_json);
                auto mod_args_opt = Neuralyzer::TensorDesign::parseColumnRecipePresetArgs(parsed_params);
                if (mod_args_opt) {
                    mod_args_opt->source_key = args.source_key;
                    mod_args_opt->output_name = args.output_name;
                    if (mod_id == "bind_interval_start" && !_row_source_key.empty()) {
                        mod_args_opt->binding_source_key = _row_source_key;
                    }
                    if (auto mod_exp = mod_desc->expand(*mod_args_opt)) {
                        row_pipeline_json = mod_exp->row_pipeline_json;
                        bindings = mod_exp->pipeline_value_bindings;
                    }
                }
            }
        }

        auto const agg_id = _aggregator_combo->currentData().toString().toStdString();
        if (auto const * agg_desc = _aggregator_registry.find(agg_id)) {
            auto params_json = _aggregator_params->toJson();
            auto parsed_params = nlohmann::json::parse(params_json);
            auto agg_args_opt = Neuralyzer::TensorDesign::parseColumnRecipePresetArgs(parsed_params);
            if (agg_args_opt) {
                agg_args_opt->source_key = args.source_key;
                agg_args_opt->output_name = args.output_name;
                if (!_row_source_key.empty() && agg_args_opt->binding_source_key.empty()) {
                    agg_args_opt->binding_source_key = _row_source_key;
                }
                if (auto agg_exp = agg_desc->expand(*agg_args_opt)) {
                    auto cols = std::move(agg_exp->columns);
                    for (auto & col: cols) {
                        col.row_pipeline_json = row_pipeline_json;
                        col.pipeline_value_bindings = bindings;
                    }
                    return cols;
                }
            }
        }

        return {};
    }

    // Advanced mode
    ColumnRecipe recipe;
    recipe.column_name = _name_edit->text().toStdString();

    // Source key
    int const source_idx = _source_combo->currentIndex();
    if (source_idx >= 0) {
        recipe.source_key = _source_combo->currentData().toString().toStdString();
    }

    // Pipeline JSON
    recipe.pipeline_json = _pipeline_json_edit->toPlainText().trimmed().toStdString();

    return {recipe};

    return {recipe};
}

// =============================================================================
// Slots
// =============================================================================

void ColumnConfigDialog::_onSourceKeyChanged(int /*index*/) {
    // Update the source type label
    int const source_idx = _source_combo->currentIndex();
    if (source_idx >= 0 && _data_manager) {
        auto const source_key = _source_combo->currentData().toString().toStdString();
        auto const source_type = _data_manager->getType(source_key);
        _source_type_label->setText(
                QString::fromStdString(convert_data_type_to_string(source_type)));
    } else {
        _source_type_label->clear();
    }
    _updateAutoName();
    _updateAggregatorOptions();
}

void ColumnConfigDialog::_onColumnNameEdited(QString const & /*text*/) {
    _auto_name = false;// User typed a custom name
}

void ColumnConfigDialog::_updateAutoName() {
    if (!_auto_name) {
        return;
    }

    QString name;
    if (_interval_property_group && _interval_property_group->isChecked()) {
        name = QString::fromStdString(_row_source_key);
    } else {
        int const source_idx = _source_combo->currentIndex();
        if (source_idx >= 0) {
            name = _source_combo->currentData().toString();
        }
    }

    // If interval property is active, append property name
    if (_interval_property_group && _interval_property_group->isChecked()) {
        if (!name.isEmpty()) name += QStringLiteral("_");
        name += _interval_property_combo->currentText();
    }

    name.replace(QStringLiteral(" "), QStringLiteral("_"));

    _name_edit->blockSignals(true);
    _name_edit->setText(name);
    _name_edit->blockSignals(false);
}


Neuralyzer::TensorDesign::EffectiveRowType ColumnConfigDialog::_getBaseEffectiveRowType() const {
    if (_row_type == DesignerRowType::Interval) return Neuralyzer::TensorDesign::EffectiveRowType::Interval;
    if (_row_type == DesignerRowType::Timestamp || _row_type == DesignerRowType::DerivedFromSource || _row_type == DesignerRowType::TimeFrame) return Neuralyzer::TensorDesign::EffectiveRowType::Timestamp;
    return Neuralyzer::TensorDesign::EffectiveRowType::Unchanged;
}

void ColumnConfigDialog::_updateAggregatorOptions() {
    _aggregator_combo->blockSignals(true);
    _aggregator_combo->clear();

    auto eff_row_type = _getBaseEffectiveRowType();
    Neuralyzer::TensorDesign::IRowModifier const * selected_modifier = nullptr;
    if (_row_modifier_check->isChecked()) {
        auto const mod_id = _row_modifier_combo->currentData().toString().toStdString();
        selected_modifier = _modifier_registry.find(mod_id);
        if (selected_modifier != nullptr &&
            selected_modifier->output_row_type() != Neuralyzer::TensorDesign::EffectiveRowType::Unchanged) {
            eff_row_type = selected_modifier->output_row_type();
        }
    }

    DM_DataType source_type = DM_DataType::Unknown;
    int const source_idx = _source_combo->currentIndex();
    if (source_idx >= 0 && _data_manager) {
        source_type = _data_manager->getType(_source_combo->currentData().toString().toStdString());
    }

    Neuralyzer::TensorDesign::AggregatorQueryContext const query_ctx{
            .effective_row_type = eff_row_type,
            .selected_modifier = selected_modifier,
            .tensor_column_only = true,
            .source_type = source_type};
    auto aggregators = _aggregator_registry.getAggregatorsFor(query_ctx);
    for (auto const * agg: aggregators) {
        _aggregator_combo->addItem(QString::fromStdString(agg->display_name()), QString::fromStdString(agg->id()));
        _aggregator_combo->setItemData(_aggregator_combo->count() - 1, QString::fromStdString(agg->description()), Qt::ToolTipRole);
    }
    _aggregator_combo->blockSignals(false);

    if (_aggregator_combo->count() > 0) {
        _aggregator_combo->setCurrentIndex(0);
        _onAggregatorChanged(0);
    } else {
        _aggregator_params->clear();
    }
}

void ColumnConfigDialog::_onAdvancedModeToggled(bool checked) {
    _preset_group->setVisible(!checked);
    _pipeline_group->setVisible(checked);
}

void ColumnConfigDialog::_onRowModifierToggled(bool checked) {
    _row_modifier_combo->setEnabled(checked);
    _row_modifier_params->setEnabled(checked);
    _updateAggregatorOptions();
}

void ColumnConfigDialog::_onRowModifierChanged(int index) {
    if (index >= 0) {
        auto const mod_id = _row_modifier_combo->currentData().toString().toStdString();
        if (auto const * mod_desc = _modifier_registry.find(mod_id)) {
            auto filtered_schema = mod_desc->parameters();
            std::erase_if(filtered_schema.fields, [](auto const & field) {
                return field.name == "source_key" || field.name == "output_name";
            });
            _row_modifier_params->setSchema(filtered_schema);
            if (_data_manager) {
                auto const keys = _data_manager->getAllKeys();
                for (auto const & field: filtered_schema.fields) {
                    if (field.type_name == "data_key") {
                        _row_modifier_params->updateAllowedValues(field.name, keys);
                    } else if (field.dynamic_combo) {
                        _row_modifier_params->updateAllowedValues(field.name, mod_desc->getDynamicOptions(field.name, _data_manager.get()));
                    }
                }
            }
        }
    }
    _updateAggregatorOptions();
}

void ColumnConfigDialog::_onAggregatorChanged(int index) {
    if (index >= 0) {
        auto const agg_id = _aggregator_combo->currentData().toString().toStdString();
        if (auto const * agg_desc = _aggregator_registry.find(agg_id)) {
            auto filtered_schema = agg_desc->parameters();
            std::erase_if(filtered_schema.fields, [](auto const & field) {
                return field.name == "source_key" || field.name == "output_name";
            });
            _aggregator_params->setSchema(filtered_schema);
            if (_data_manager) {
                auto const keys = _data_manager->getAllKeys();
                for (auto const & field: filtered_schema.fields) {
                    if (field.type_name == "data_key") {
                        _aggregator_params->updateAllowedValues(field.name, keys);
                    } else if (field.dynamic_combo) {
                        _aggregator_params->updateAllowedValues(field.name, agg_desc->getDynamicOptions(field.name, _data_manager.get()));
                    }
                }
            }
        }
    }
}

void ColumnConfigDialog::_onIntervalPropertyToggled(bool checked) {
    // When interval property is checked, the source/pipeline sections
    // become irrelevant (but remain visible for context)
    _source_combo->setEnabled(!checked);
    _preset_group->setEnabled(!checked);
    _advanced_mode_check->setEnabled(!checked);
    _pipeline_json_edit->setEnabled(!checked);
    _validate_btn->setEnabled(!checked);
    if (_load_from_library_btn) {
        _load_from_library_btn->setEnabled(!checked && !_pipeline_library_dir.isEmpty());
    }
    _request_tv2_btn->setEnabled(!checked && _operation_context != nullptr);
    _edit_in_tv2_btn->setEnabled(
            !checked && _operation_context != nullptr &&
            !_pipeline_json_edit->toPlainText().trimmed().isEmpty());
    _updateAutoName();
}

// =============================================================================
// Setup
// =============================================================================

void ColumnConfigDialog::_setupUi() {
    setWindowTitle(QStringLiteral("Configure Column"));
    setMinimumWidth(450);

    _layout = new QVBoxLayout(this);

    // --- Source selection ---
    auto * source_group = new QGroupBox(QStringLiteral("Data Source"), this);
    auto * source_layout = new QFormLayout(source_group);

    _source_combo = new QComboBox(source_group);
    _source_combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    source_layout->addRow(QStringLiteral("Source Key:"), _source_combo);

    _source_type_label = new QLabel(source_group);
    _source_type_label->setStyleSheet(QStringLiteral("color: gray;"));
    source_layout->addRow(QStringLiteral("Type:"), _source_type_label);

    _layout->addWidget(source_group);

    // --- Preset Mode (Two-Step Builder) ---
    _preset_group = new QGroupBox(QStringLiteral("Presets (Recommended)"), this);
    auto * preset_layout = new QVBoxLayout(_preset_group);

    auto * modifier_layout = new QHBoxLayout();
    _row_modifier_check = new QCheckBox(QStringLiteral("Row Modifier (Optional)"));
    _row_modifier_combo = new QComboBox();
    auto const base_type = _getBaseEffectiveRowType();
    auto const valid_modifiers = _modifier_registry.getModifiersFor(base_type);
    for (auto const * mod: valid_modifiers) {
        _row_modifier_combo->addItem(QString::fromStdString(mod->display_name()), QString::fromStdString(mod->id()));
        _row_modifier_combo->setItemData(_row_modifier_combo->count() - 1, QString::fromStdString(mod->description()), Qt::ToolTipRole);
    }
    if (valid_modifiers.empty()) {
        _row_modifier_check->setEnabled(false);
    }
    modifier_layout->addWidget(_row_modifier_check);
    modifier_layout->addWidget(_row_modifier_combo);
    preset_layout->addLayout(modifier_layout);

    _row_modifier_params = new AutoParamWidget();
    preset_layout->addWidget(_row_modifier_params);

    auto * agg_layout = new QHBoxLayout();
    agg_layout->addWidget(new QLabel(QStringLiteral("Data Aggregator:")));
    _aggregator_combo = new QComboBox();
    agg_layout->addWidget(_aggregator_combo);
    preset_layout->addLayout(agg_layout);

    _aggregator_params = new AutoParamWidget();
    preset_layout->addWidget(_aggregator_params);

    _layout->addWidget(_preset_group);

    // --- Advanced Mode Toggle ---
    _advanced_mode_check = new QCheckBox(QStringLiteral("Advanced Mode (Raw Pipeline JSON)"), this);
    _layout->addWidget(_advanced_mode_check);

    // --- Pipeline JSON (primary column configuration) ---
    auto * pipeline_group = new QGroupBox(QStringLiteral("Advanced Pipeline"), this);
    _pipeline_group = pipeline_group;
    auto * pipeline_layout = new QVBoxLayout(pipeline_group);

    _pipeline_json_edit = new QTextEdit(pipeline_group);
    _pipeline_json_edit->setPlaceholderText(
            QStringLiteral("Pipeline JSON (empty = passthrough).\n"
                           "Use 'Request from Transforms V2' to build a pipeline,\n"
                           "or type JSON directly.\n\n"
                           "Example:\n"
                           "{\n"
                           "  \"range_reduction\": {\n"
                           "    \"name\": \"MeanValue\",\n"
                           "    \"parameters\": {}\n"
                           "  }\n"
                           "}"));
    _pipeline_json_edit->setAcceptRichText(false);
    _pipeline_json_edit->setTabChangesFocus(false);
    auto font = _pipeline_json_edit->font();
    font.setFamily(QStringLiteral("monospace"));
    font.setPointSize(9);
    _pipeline_json_edit->setFont(font);
    _pipeline_json_edit->setMaximumHeight(200);
    pipeline_layout->addWidget(_pipeline_json_edit);

    auto * btn_layout = new QHBoxLayout();

    _load_from_library_btn = new QPushButton(QStringLiteral("Load from Library..."), pipeline_group);
    _load_from_library_btn->setToolTip(
            QStringLiteral("Choose a saved TransformsV2 pipeline from the library folder."));
    _load_from_library_btn->setEnabled(!_pipeline_library_dir.isEmpty());
    btn_layout->addWidget(_load_from_library_btn);

    _request_tv2_btn = new QPushButton(
            QStringLiteral("Request from Transforms V2"), pipeline_group);
    _request_tv2_btn->setToolTip(
            QStringLiteral("Open the Transforms V2 widget and request a pipeline. "
                           "Configure your pipeline there, then click 'Send Pipeline' "
                           "to deliver it here."));
    _request_tv2_btn->setEnabled(_operation_context != nullptr);
    btn_layout->addWidget(_request_tv2_btn);

    _edit_in_tv2_btn = new QPushButton(
            QStringLiteral("Edit in Transforms V2"), pipeline_group);
    _edit_in_tv2_btn->setToolTip(
            QStringLiteral("Send the current pipeline JSON to Transforms V2 for editing. "
                           "Modify the pipeline there, then click 'Send Pipeline' to "
                           "deliver the updated version back."));
    _edit_in_tv2_btn->setEnabled(false);
    btn_layout->addWidget(_edit_in_tv2_btn);

    _validate_btn = new QPushButton(QStringLiteral("Validate"), pipeline_group);
    btn_layout->addWidget(_validate_btn);
    pipeline_layout->addLayout(btn_layout);

    _validation_label = new QLabel(pipeline_group);
    _validation_label->setWordWrap(true);
    pipeline_layout->addWidget(_validation_label);

    _layout->addWidget(pipeline_group);

    // --- Interval property section (only for interval row type) ---
    if (_row_type == DesignerRowType::Interval) {
        _interval_property_group = new QGroupBox(
                QStringLiteral("Interval Property Column"), this);
        _interval_property_group->setCheckable(true);
        _interval_property_group->setChecked(false);
        _interval_property_group->setToolTip(
                QStringLiteral("Extract a property from the row intervals themselves "
                               "(start time, end time, or duration). No data source or "
                               "pipeline is needed for interval property columns."));
        auto * ip_layout = new QFormLayout(_interval_property_group);

        _interval_property_combo = new QComboBox(_interval_property_group);
        _interval_property_combo->addItem(QStringLiteral("Start"));
        _interval_property_combo->addItem(QStringLiteral("End"));
        _interval_property_combo->addItem(QStringLiteral("Duration"));
        ip_layout->addRow(QStringLiteral("Property:"), _interval_property_combo);

        _layout->addWidget(_interval_property_group);
    }

    // --- Column name ---
    auto * name_group = new QGroupBox(QStringLiteral("Column Name"), this);
    auto * name_layout = new QFormLayout(name_group);

    _name_edit = new QLineEdit(name_group);
    _name_edit->setPlaceholderText(QStringLiteral("Auto-generated from source key"));
    name_layout->addRow(QStringLiteral("Name:"), _name_edit);

    _layout->addWidget(name_group);

    // --- Dialog buttons ---
    auto * button_box = new QDialogButtonBox(
            QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(button_box, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(button_box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    _layout->addWidget(button_box);
}

void ColumnConfigDialog::_connectSignals() {
    connect(_source_combo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ColumnConfigDialog::_onSourceKeyChanged);
    connect(_name_edit, &QLineEdit::textEdited,
            this, &ColumnConfigDialog::_onColumnNameEdited);
    connect(_validate_btn, &QPushButton::clicked,
            this, &ColumnConfigDialog::_onValidateClicked);
    connect(_load_from_library_btn, &QPushButton::clicked,
            this, &ColumnConfigDialog::_onLoadFromLibraryClicked);
    connect(_request_tv2_btn, &QPushButton::clicked,
            this, &ColumnConfigDialog::_onRequestTV2Clicked);
    connect(_edit_in_tv2_btn, &QPushButton::clicked,
            this, &ColumnConfigDialog::_onEditInTV2Clicked);

    // Update "Edit in Transforms V2" enabled state when pipeline text changes
    connect(_pipeline_json_edit, &QTextEdit::textChanged, this, [this]() {
        bool const has_text = !_pipeline_json_edit->toPlainText().trimmed().isEmpty();
        bool const no_pending = _pending_operation_id.isEmpty();
        _edit_in_tv2_btn->setEnabled(
                has_text && no_pending && _operation_context != nullptr);
    });

    connect(_advanced_mode_check, &QCheckBox::toggled, this, &ColumnConfigDialog::_onAdvancedModeToggled);
    connect(_row_modifier_check, &QCheckBox::toggled, this, &ColumnConfigDialog::_onRowModifierToggled);
    connect(_row_modifier_combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &ColumnConfigDialog::_onRowModifierChanged);
    connect(_aggregator_combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &ColumnConfigDialog::_onAggregatorChanged);

    // Initial state
    _advanced_mode_check->setChecked(false);
    _onAdvancedModeToggled(false);
    _row_modifier_check->setChecked(false);
    _onRowModifierToggled(false);

    if (_row_modifier_combo->count() > 0) {
        _row_modifier_combo->setCurrentIndex(0);
        _onRowModifierChanged(0);
    }

    // Interval property
    if (_interval_property_group) {
        connect(_interval_property_group, &QGroupBox::toggled,
                this, &ColumnConfigDialog::_onIntervalPropertyToggled);
        connect(_interval_property_combo, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, &ColumnConfigDialog::_updateAutoName);
    }

    // OperationContext delivery and close signals
    if (_operation_context) {
        connect(_operation_context, &EditorLib::OperationContext::operationDelivered,
                this, &ColumnConfigDialog::_onOperationDelivered);
        connect(_operation_context, &EditorLib::OperationContext::operationClosed,
                this, &ColumnConfigDialog::_onOperationClosed);
    }
}

void ColumnConfigDialog::_populateSourceKeys() {
    _source_combo->blockSignals(true);
    _source_combo->clear();

    if (!_data_manager) {
        _source_combo->blockSignals(false);
        return;
    }

    auto all_keys = _data_manager->getAllKeys();
    for (auto const & key: all_keys) {
        auto const type = _data_manager->getType(key);

        // Show all concrete data types that are valid column sources.
        bool const compatible = (type != DM_DataType::Unknown &&
                                 type != DM_DataType::Time &&
                                 type != DM_DataType::Tensor);

        if (compatible) {
            auto type_str = QString::fromStdString(convert_data_type_to_string(type));
            auto display = QString::fromStdString(key) +
                           QStringLiteral(" [") + type_str + QStringLiteral("]");
            _source_combo->addItem(display, QString::fromStdString(key));
        }
    }

    _source_combo->blockSignals(false);

    if (_source_combo->count() > 0) {
        _onSourceKeyChanged(0);
    }
}

void ColumnConfigDialog::_applyRecipe(ColumnRecipe const & recipe) {
    _auto_name = false;

    // Set source key
    for (int i = 0; i < _source_combo->count(); ++i) {
        if (_source_combo->itemData(i).toString().toStdString() == recipe.source_key) {
            _source_combo->setCurrentIndex(i);
            break;
        }
    }

    // Set pipeline JSON
    if (!recipe.pipeline_json.empty()) {
        try {
            auto j = nlohmann::json::parse(recipe.pipeline_json);
            _pipeline_json_edit->setPlainText(
                    QString::fromStdString(j.dump(2)));
        } catch (...) {
            _pipeline_json_edit->setPlainText(
                    QString::fromStdString(recipe.pipeline_json));
        }
    }


    if (!recipe.pipeline_json.empty() || !recipe.row_pipeline_json.empty()) {
        _advanced_mode_check->setChecked(true);
    }

    // Set interval property
    if (recipe.interval_property.has_value() && _interval_property_group) {
        _interval_property_group->setChecked(true);
        switch (recipe.interval_property.value()) {
            case IntervalProperty::Start:
                _interval_property_combo->setCurrentIndex(0);
                break;
            case IntervalProperty::End:
                _interval_property_combo->setCurrentIndex(1);
                break;
            case IntervalProperty::Duration:
                _interval_property_combo->setCurrentIndex(2);
                break;
        }
    }

    // Set column name
    _name_edit->setText(QString::fromStdString(recipe.column_name));
}

// =============================================================================
// Pipeline Validation
// =============================================================================

void ColumnConfigDialog::_onValidateClicked() {
    auto const json_text = _pipeline_json_edit->toPlainText().trimmed().toStdString();
    if (json_text.empty()) {
        _validation_label->setStyleSheet(QStringLiteral("color: green;"));
        _validation_label->setText(
                QStringLiteral("\u2713 Empty pipeline (passthrough / direct value)"));
        return;
    }

    // Check if it's valid JSON
    try {
        [[maybe_unused]] auto const parsed = nlohmann::json::parse(json_text);
    } catch (nlohmann::json::parse_error const & e) {
        _validation_label->setStyleSheet(QStringLiteral("color: red;"));
        _validation_label->setText(
                QStringLiteral("JSON parse error: ") +
                QString::fromStdString(e.what()));
        return;
    }

    // Try to load as a TransformPipeline
    auto result = Neuralyzer::Transforms::V2::Examples::loadPipelineFromJson(json_text);
    if (result) {
        auto const & pipeline = result.value();
        QString detail;
        auto const step_count = pipeline.size();
        auto const & rr = pipeline.getRangeReduction();
        if (step_count > 0) {
            detail += QString::number(step_count) +
                      QStringLiteral(" transform step(s)");
        }
        if (rr.has_value()) {
            if (!detail.isEmpty()) detail += QStringLiteral(", ");
            detail += QStringLiteral("range reduction: ") +
                      QString::fromStdString(rr->reduction_name);
        }
        if (detail.isEmpty()) {
            detail = QStringLiteral("empty pipeline (passthrough)");
        }
        _validation_label->setStyleSheet(QStringLiteral("color: green;"));
        _validation_label->setText(
                QStringLiteral("\u2713 Valid pipeline: ") + detail);
    } else {
        _validation_label->setStyleSheet(QStringLiteral("color: red;"));
        _validation_label->setText(
                QStringLiteral("Pipeline load error: ") +
                QString::fromStdString(result.error().what()));
    }
}

// =============================================================================
// Pipeline library
// =============================================================================

void ColumnConfigDialog::_onLoadFromLibraryClicked() {
    if (_pipeline_library_dir.isEmpty()) {
        _validation_label->setStyleSheet(QStringLiteral("color: red;"));
        _validation_label->setText(
                QStringLiteral("Pipeline library directory is not configured."));
        return;
    }

    PipelineLibraryDialog dialog(_pipeline_library_dir, this);
    if (dialog.exec() != QDialog::Accepted || !dialog.hasLoadedPipeline()) {
        return;
    }

    _pipeline_json_edit->setPlainText(QString::fromStdString(dialog.loadedPipelineJson()));
    _edit_in_tv2_btn->setEnabled(true);
    _onValidateClicked();
    _updateAutoName();
}

// =============================================================================
// TransformsV2 Integration
// =============================================================================

void ColumnConfigDialog::_onRequestTV2Clicked() {
    if (!_operation_context) {
        _validation_label->setStyleSheet(QStringLiteral("color: red;"));
        _validation_label->setText(
                QStringLiteral("OperationContext not available. Cannot request pipeline."));
        return;
    }

    // Clean up any previous request
    _cleanupPendingOperation();

    // Request a pipeline from TransformsV2Widget
    auto result = _operation_context->requestOperation(
            EditorLib::EditorInstanceId(_requester_id),
            EditorLib::EditorTypeId(QStringLiteral("TransformsV2Widget")),
            EditorLib::OperationRequestOptions{
                    .channel = EditorLib::DataChannels::TransformPipeline,
                    .close_on_selection_change = false,
                    .close_after_delivery = true,
                    .keep_open_for_iteration = false,
                    .seed = std::nullopt});

    if (result.has_value()) {
        _pending_operation_id = result->id.toString();
        _request_tv2_btn->setText(QStringLiteral("Waiting for pipeline..."));
        _request_tv2_btn->setEnabled(false);
        _validation_label->setStyleSheet(QStringLiteral("color: #0066cc;"));
        _validation_label->setText(
                QStringLiteral("Requested pipeline from Transforms V2 widget. "
                               "Configure your pipeline there, then click 'Send Pipeline'."));
    } else {
        _validation_label->setStyleSheet(QStringLiteral("color: red;"));
        _validation_label->setText(
                QStringLiteral("Failed to request pipeline from Transforms V2 widget."));
    }
}

void ColumnConfigDialog::_onEditInTV2Clicked() {
    if (!_operation_context) {
        _validation_label->setStyleSheet(QStringLiteral("color: red;"));
        _validation_label->setText(
                QStringLiteral("OperationContext not available. Cannot edit pipeline."));
        return;
    }

    auto const pipeline_text = _pipeline_json_edit->toPlainText().trimmed().toStdString();
    if (pipeline_text.empty()) {
        _validation_label->setStyleSheet(QStringLiteral("color: red;"));
        _validation_label->setText(
                QStringLiteral("No pipeline to edit. Use 'Request from Transforms V2' first."));
        return;
    }

    // Clean up any previous request
    _cleanupPendingOperation();

    // Build the seed envelope with the current pipeline JSON and source key
    nlohmann::json envelope;
    try {
        envelope["pipeline"] = nlohmann::json::parse(pipeline_text);
    } catch (...) {
        envelope["pipeline"] = pipeline_text;
    }

    // Include source key and type for context
    int const source_idx = _source_combo->currentIndex();
    if (source_idx >= 0) {
        auto const source_key = _source_combo->currentData().toString().toStdString();
        envelope["input_key"] = source_key;
        if (_data_manager) {
            auto const source_type = _data_manager->getType(source_key);
            envelope["input_type"] = convert_data_type_to_string(source_type);
        }
    }

    auto seed = EditorLib::OperationResult::create(
            EditorLib::DataChannels::TransformPipeline,
            envelope.dump());

    // Request with seed, keep open for iteration
    auto result = _operation_context->requestOperation(
            EditorLib::EditorInstanceId(_requester_id),
            EditorLib::EditorTypeId(QStringLiteral("TransformsV2Widget")),
            EditorLib::OperationRequestOptions{
                    .channel = EditorLib::DataChannels::TransformPipeline,
                    .close_on_selection_change = false,
                    .close_after_delivery = false,
                    .keep_open_for_iteration = true,
                    .seed = std::move(seed)});

    if (result.has_value()) {
        _pending_operation_id = result->id.toString();
        _request_tv2_btn->setText(QStringLiteral("Waiting for pipeline..."));
        _request_tv2_btn->setEnabled(false);
        _edit_in_tv2_btn->setEnabled(false);
        _validation_label->setStyleSheet(QStringLiteral("color: #0066cc;"));
        _validation_label->setText(
                QStringLiteral("Pipeline sent to Transforms V2 for editing. "
                               "Modify the pipeline there, then click 'Send Pipeline' "
                               "to deliver the updated version."));
    } else {
        _validation_label->setStyleSheet(QStringLiteral("color: red;"));
        _validation_label->setText(
                QStringLiteral("Failed to open Transforms V2 for editing."));
    }
}

void ColumnConfigDialog::_onOperationDelivered(
        EditorLib::PendingOperation const & op,
        EditorLib::OperationResult const & result) {

    // Check if this delivery is for our request
    if (op.requester.toString() != _requester_id) {
        return;
    }

    // Extract the envelope JSON from the result
    auto const * json_ptr = result.peek<std::string>();
    if (!json_ptr) {
        _validation_label->setStyleSheet(QStringLiteral("color: red;"));
        _validation_label->setText(
                QStringLiteral("Received result but could not extract pipeline JSON."));
        _resetRequestButton();
        return;
    }

    // Parse the envelope — it may contain { pipeline, input_key, input_type }
    std::string pipeline_json_str;
    std::string input_key;
    std::string input_type;
    try {
        auto envelope = nlohmann::json::parse(*json_ptr);
        if (envelope.contains("pipeline")) {
            auto const & pipe = envelope["pipeline"];
            pipeline_json_str = pipe.is_string()
                                        ? pipe.get<std::string>()
                                        : pipe.dump();
        } else {
            // Fallback: treat entire string as pipeline JSON
            pipeline_json_str = *json_ptr;
        }
        if (envelope.contains("input_key")) {
            input_key = envelope["input_key"].get<std::string>();
        }
        if (envelope.contains("input_type")) {
            input_type = envelope["input_type"].get<std::string>();
        }
    } catch (...) {
        // If envelope parsing fails, treat entire string as pipeline JSON
        pipeline_json_str = *json_ptr;
    }

    // Auto-select the source key from the delivered metadata
    if (!input_key.empty()) {
        bool found = false;
        for (int i = 0; i < _source_combo->count(); ++i) {
            if (_source_combo->itemData(i).toString().toStdString() == input_key) {
                _source_combo->setCurrentIndex(i);
                found = true;
                break;
            }
        }
        if (!found) {
            // Key not in combo — add it dynamically
            QString display_type;
            if (!input_type.empty()) {
                display_type = QString::fromStdString(input_type);
            } else if (_data_manager) {
                display_type = QString::fromStdString(
                        convert_data_type_to_string(_data_manager->getType(input_key)));
            }
            auto display = QString::fromStdString(input_key) +
                           QStringLiteral(" [") + display_type + QStringLiteral("]");
            _source_combo->addItem(display, QString::fromStdString(input_key));
            _source_combo->setCurrentIndex(_source_combo->count() - 1);
        }
    }

    // Populate the pipeline text edit
    try {
        auto j = nlohmann::json::parse(pipeline_json_str);
        _pipeline_json_edit->setPlainText(
                QString::fromStdString(j.dump(2)));
    } catch (...) {
        _pipeline_json_edit->setPlainText(
                QString::fromStdString(pipeline_json_str));
    }

    // Auto-validate the received pipeline
    _onValidateClicked();

    // If operation stays open for iteration, keep the pending state active
    if (op.keep_open_for_iteration) {
        _request_tv2_btn->setText(QStringLiteral("Editing in Transforms V2..."));
        _request_tv2_btn->setEnabled(false);
        _edit_in_tv2_btn->setEnabled(false);
    } else {
        // Reset the button and clear the pending operation ID
        _pending_operation_id.clear();
        _resetRequestButton();
    }
}

void ColumnConfigDialog::_onOperationClosed(EditorLib::OperationId const & id) {
    if (id.toString() != _pending_operation_id) {
        return;
    }
    _pending_operation_id.clear();
    _resetRequestButton();
}

void ColumnConfigDialog::_cleanupPendingOperation() {
    if (!_pending_operation_id.isEmpty() && _operation_context) {
        _operation_context->closeOperation(
                EditorLib::OperationId(_pending_operation_id),
                EditorLib::OperationCloseReason::RequesterClosed);
        _pending_operation_id.clear();
    }
}

void ColumnConfigDialog::_resetRequestButton() {
    if (_request_tv2_btn) {
        _request_tv2_btn->setText(QStringLiteral("Request from Transforms V2"));
        _request_tv2_btn->setEnabled(_operation_context != nullptr);
    }
    if (_edit_in_tv2_btn) {
        bool const has_text = !_pipeline_json_edit->toPlainText().trimmed().isEmpty();
        _edit_in_tv2_btn->setEnabled(
                has_text && _operation_context != nullptr);
    }
}
