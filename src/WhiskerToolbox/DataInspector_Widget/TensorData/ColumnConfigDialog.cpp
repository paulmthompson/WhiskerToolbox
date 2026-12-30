/**
 * @file ColumnConfigDialog.cpp
 * @brief Implementation of `ColumnConfigDialog` `ColumnSpec` authoring and type-chain validation
 */
#include "ColumnConfigDialog.hpp"

#include "DataManager/DataManager.hpp"
#include "DataManager/DataManagerTypes.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "EditorState/OperationContext.hpp"
#include "TensorDesign/CompiledTensorDesignPlan.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "TransformsV2_Widget/UI/PipelineLibraryDialog.hpp"

//https://stackoverflow.com/questions/72533139/libtorch-errors-when-used-with-qt-opencv-and-point-cloud-library
#undef slots
#include "Tensors/TensorData.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"
#include "TransformsV2/extension/gatherResult/GatherPipelineExecutor.hpp"
#include "TransformsV2/io/PipelineDescriptor.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"
#define slots Q_SLOTS

#include <nlohmann/json.hpp>
#include <rfl/json.hpp>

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

#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace {

using Neuralyzer::TensorDesign::ColumnSpec;
using Neuralyzer::TensorDesign::CompiledTensorDesignPlan;
using Neuralyzer::TensorDesign::RowSourceKind;
using Neuralyzer::TensorDesign::RowSourceSpec;
using Neuralyzer::Transforms::V2::ExternalSourceTypeLookupFn;
using Neuralyzer::Transforms::V2::RowInputDescriptor;
using Neuralyzer::Transforms::V2::TransformPipeline;
using Neuralyzer::Transforms::V2::Examples::PipelineDescriptor;

[[nodiscard]] std::optional<PipelineDescriptor> tryParseDescriptorJson(
        std::string const & text,
        QString * error_out) {
    if (text.empty()) {
        return PipelineDescriptor{};
    }
    auto const parsed = nlohmann::json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        if (error_out != nullptr) {
            *error_out = QStringLiteral("Pipeline JSON must be a valid JSON object.");
        }
        return std::nullopt;
    }
    auto desc = rfl::json::read<PipelineDescriptor>(parsed.dump());
    if (!desc) {
        if (error_out != nullptr) {
            *error_out = QStringLiteral("Pipeline schema error: ") +
                         QString::fromStdString(desc.error().what());
        }
        return std::nullopt;
    }
    return std::move(desc.value());
}

[[nodiscard]] QString prettyFormatPipelineJson(std::string const & raw_json) {
    auto const parsed = nlohmann::json::parse(raw_json, nullptr, /*allow_exceptions=*/false);
    if (!parsed.is_discarded()) {
        return QString::fromStdString(parsed.dump(2));
    }
    return QString::fromStdString(raw_json);
}

[[nodiscard]] QString summarizePipeline(TransformPipeline const & pipeline) {
    QString detail;
    if (!pipeline.empty()) {
        detail += QString::number(pipeline.size()) + QStringLiteral(" transform step(s)");
    }
    if (auto const & rr = pipeline.getRangeReduction(); rr.has_value()) {
        if (!detail.isEmpty()) {
            detail += QStringLiteral(", ");
        }
        detail += QStringLiteral("range reduction: ") + QString::fromStdString(rr->reduction_name);
    }
    return detail.isEmpty() ? QStringLiteral("passthrough") : detail;
}

[[nodiscard]] ExternalSourceTypeLookupFn makeSourceTypeLookup(DataManager const * const dm) {
    return [dm](std::string_view const source_key, EntityId const resolved_id)
                   -> std::optional<std::type_index> {
        if (dm == nullptr) {
            return std::nullopt;
        }
        DM_DataType const dt = resolved_id.isValid()
                                       ? dm->getType(resolved_id)
                                       : dm->getType(std::string{source_key});
        return Neuralyzer::TypeTraits::tryDmDataTypeToContainerTypeIndex(dt);
    };
}

[[nodiscard]] bool validateDirectRowColumn(
        RowInputDescriptor const & row_desc,
        TransformPipeline const & pipeline,
        ExternalSourceTypeLookupFn const & lookup,
        QString * out_msg) {
    auto const chain =
            Neuralyzer::Transforms::V2::resolveRowPipelineTypeChain(row_desc, pipeline, lookup);
    if (!chain.all_valid ||
        !Neuralyzer::Transforms::V2::rowPipelineProducesColumnBlock(row_desc, pipeline, lookup)) {
        if (out_msg != nullptr) {
            *out_msg = QStringLiteral(
                    "Row pipeline does not type-check to a scalar float or 2D TensorData column.");
        }
        return false;
    }
    if (out_msg != nullptr) {
        *out_msg = QStringLiteral("\u2713 Valid direct row pipeline: ") + summarizePipeline(pipeline);
    }
    return true;
}

[[nodiscard]] bool validateExternalSourceColumn(
        DataManager const & dm,
        std::optional<RowInputDescriptor> const & row_desc,
        std::string const & source_key,
        std::optional<TransformPipeline> const & win_pipeline,
        TransformPipeline const & pipeline,
        ExternalSourceTypeLookupFn const & lookup,
        QString * out_msg) {
    auto const target_type_opt =
            Neuralyzer::TypeTraits::tryDmDataTypeToContainerTypeIndex(dm.getType(source_key));
    if (!target_type_opt.has_value()) {
        if (out_msg != nullptr) {
            *out_msg = QStringLiteral("Source key '%1' was not found in DataManager.")
                               .arg(QString::fromStdString(source_key));
        }
        return false;
    }
    std::type_index const target_type = *target_type_opt;

    bool const has_non_empty_win = win_pipeline.has_value() && !win_pipeline->empty();
    if (has_non_empty_win && row_desc.has_value()) {
        auto const w_chain = Neuralyzer::Transforms::V2::resolveRowPipelineTypeChain(
                *row_desc, *win_pipeline, lookup);
        if (!w_chain.all_valid || win_pipeline->hasRangeReduction() ||
            w_chain.output_element_type != std::type_index(typeid(ClockTicksInterval))) {
            if (out_msg != nullptr) {
                *out_msg = QStringLiteral(
                        "Window pipeline must map each row element to ClockTicksInterval.");
            }
            return false;
        }
    }

    auto const target_chain =
            Neuralyzer::Transforms::V2::resolvePipelineTypeChain(target_type, pipeline);
    if (!target_chain.all_valid) {
        if (out_msg != nullptr) {
            *out_msg = QStringLiteral("Column pipeline steps do not match source container type.");
        }
        return false;
    }

    bool const produces_block =
            !has_non_empty_win && !pipeline.hasRangeReduction() &&
            ((pipeline.empty() && target_type == std::type_index(typeid(TensorData))) ||
             target_chain.output_container_type == std::type_index(typeid(TensorData)));
    bool const produces_float =
            Neuralyzer::Transforms::V2::pipelineProducesFloat(target_type, pipeline);
    if (!produces_block && !produces_float) {
        if (out_msg != nullptr) {
            *out_msg = QStringLiteral(
                    "External source pipeline must produce a float scalar, float series, or 2D TensorData.");
        }
        return false;
    }

    if (row_desc.has_value() && !produces_block) {
        bool const is_clock_rows =
                !has_non_empty_win && !pipeline.hasRangeReduction() &&
                row_desc->dereferenced_value_type == std::type_index(typeid(ClockTicks));
        bool const is_interval_gather =
                (has_non_empty_win ||
                 row_desc->dereferenced_value_type == std::type_index(typeid(ClockTicksInterval))) &&
                Neuralyzer::Gather::supportsIntervalGather(target_type);
        if (!is_clock_rows && !is_interval_gather) {
            if (out_msg != nullptr) {
                *out_msg = QStringLiteral(
                        "Non-interval row source requires a window_pipeline (or ClockTicks row axis for bulk float sampling).");
            }
            return false;
        }
    }

    if (out_msg != nullptr) {
        *out_msg = QStringLiteral("\u2713 Valid source pipeline: ") + summarizePipeline(pipeline);
    }
    return true;
}

}// namespace

ColumnConfigDialog::ColumnConfigDialog(
        std::shared_ptr<DataManager> data_manager,
        EditorLib::OperationContext * const operation_context,
        QString pipeline_library_dir,
        QWidget * const parent)
    : ColumnConfigDialog(
              std::move(data_manager),
              RowSourceSpec{},
              operation_context,
              std::move(pipeline_library_dir),
              parent) {}

ColumnConfigDialog::ColumnConfigDialog(
        std::shared_ptr<DataManager> data_manager,
        RowSourceSpec const & row_source,
        EditorLib::OperationContext * const operation_context,
        QString pipeline_library_dir,
        QWidget * const parent)
    : QDialog(parent),
      _data_manager(std::move(data_manager)),
      _row_source(std::make_unique<RowSourceSpec>(row_source)),
      _operation_context(operation_context),
      _requester_id(EditorLib::EditorInstanceId::generate().toString()),
      _pipeline_library_dir(std::move(pipeline_library_dir)) {
    _setupUi();
    _connectSignals();
    _populateSourceKeys();
}

ColumnConfigDialog::ColumnConfigDialog(
        std::shared_ptr<DataManager> data_manager,
        RowSourceSpec const & row_source,
        ColumnSpec const & column,
        EditorLib::OperationContext * const operation_context,
        QString pipeline_library_dir,
        QWidget * const parent)
    : ColumnConfigDialog(
              std::move(data_manager),
              row_source,
              operation_context,
              std::move(pipeline_library_dir),
              parent) {
    _applyColumnSpec(column);
}

ColumnConfigDialog::~ColumnConfigDialog() {
    _cleanupPendingOperation();
}

ColumnSpec ColumnConfigDialog::getColumnSpec() const {
    ColumnSpec spec;
    spec.name = _name_edit->text().trimmed().toStdString();
    if (_source_combo->currentIndex() >= 0) {
        spec.source_key = _source_combo->currentData().toString().toStdString();
    }
    spec.half_open = !spec.source_key.empty() && _half_open_check->isChecked();

    if (!spec.source_key.empty()) {
        std::string const win_text = _window_pipeline_edit->toPlainText().trimmed().toStdString();
        if (!win_text.empty()) {
            if (auto win_desc = tryParseDescriptorJson(win_text, nullptr);
                win_desc.has_value() && !win_desc->steps.empty()) {
                spec.window_pipeline = std::move(*win_desc);
            }
        }
    }

    std::string const pipe_text = _pipeline_json_edit->toPlainText().trimmed().toStdString();
    if (auto pipe_desc = tryParseDescriptorJson(pipe_text, nullptr); pipe_desc.has_value()) {
        spec.pipeline = std::move(*pipe_desc);
    }
    return spec;
}

bool ColumnConfigDialog::validateCurrentSpec(QString * const diagnostic_out) const {
    std::string const source_key =
            _source_combo->currentIndex() >= 0
                    ? _source_combo->currentData().toString().toStdString()
                    : std::string{};

    QString parse_err;
    std::string const pipe_text = _pipeline_json_edit->toPlainText().trimmed().toStdString();
    auto const pipe_desc = tryParseDescriptorJson(pipe_text, &parse_err);
    if (!pipe_desc.has_value()) {
        if (diagnostic_out != nullptr) {
            *diagnostic_out = parse_err;
        }
        return false;
    }
    auto loaded_pipe = Neuralyzer::Transforms::V2::Examples::loadPipelineFromDescriptor(
            *pipe_desc, /*allow_empty=*/true);
    if (!loaded_pipe) {
        if (diagnostic_out != nullptr) {
            *diagnostic_out = QStringLiteral("Pipeline load error: ") +
                              QString::fromStdString(loaded_pipe.error().what());
        }
        return false;
    }

    std::optional<TransformPipeline> loaded_win;
    std::string const win_text = _window_pipeline_edit->toPlainText().trimmed().toStdString();
    if (!win_text.empty()) {
        if (source_key.empty()) {
            if (diagnostic_out != nullptr) {
                *diagnostic_out = QStringLiteral(
                        "Window pipeline requires selecting an external Data Source.");
            }
            return false;
        }
        auto const win_desc = tryParseDescriptorJson(win_text, &parse_err);
        if (!win_desc.has_value()) {
            if (diagnostic_out != nullptr) {
                *diagnostic_out = QStringLiteral("Window pipeline: ") + parse_err;
            }
            return false;
        }
        auto win_res = Neuralyzer::Transforms::V2::Examples::loadPipelineFromDescriptor(
                *win_desc, /*allow_empty=*/true);
        if (!win_res) {
            if (diagnostic_out != nullptr) {
                *diagnostic_out = QStringLiteral("Window pipeline load error: ") +
                                  QString::fromStdString(win_res.error().what());
            }
            return false;
        }
        loaded_win = std::move(win_res.value());
    }

    std::optional<RowInputDescriptor> row_desc;
    if (_data_manager && _row_source && _row_source->kind != RowSourceKind::None) {
        auto desc_res = CompiledTensorDesignPlan::describeRowSource(*_data_manager, *_row_source);
        if (!desc_res.has_value()) {
            if (diagnostic_out != nullptr) {
                *diagnostic_out = QStringLiteral("Row source error: ") +
                                  QString::fromStdString(desc_res.error().message);
            }
            return false;
        }
        row_desc = *desc_res;
    }

    auto const lookup = makeSourceTypeLookup(_data_manager.get());
    if (source_key.empty()) {
        if (!row_desc.has_value()) {
            if (diagnostic_out != nullptr) {
                *diagnostic_out =
                        QStringLiteral("\u2713 Valid pipeline syntax: ") +
                        summarizePipeline(loaded_pipe.value());
            }
            return true;
        }
        return validateDirectRowColumn(*row_desc, loaded_pipe.value(), lookup, diagnostic_out);
    }

    if (!_data_manager) {
        if (diagnostic_out != nullptr) {
            *diagnostic_out =
                    QStringLiteral("\u2713 Valid pipeline syntax: ") +
                    summarizePipeline(loaded_pipe.value());
        }
        return true;
    }
    return validateExternalSourceColumn(
            *_data_manager, row_desc, source_key, loaded_win,
            loaded_pipe.value(), lookup, diagnostic_out);
}

void ColumnConfigDialog::_onSourceKeyChanged(int /*index*/) {
    std::string const source_key =
            _source_combo->currentIndex() >= 0
                    ? _source_combo->currentData().toString().toStdString()
                    : std::string{};
    if (!source_key.empty() && _data_manager) {
        DM_DataType const dt = _data_manager->getType(source_key);
        _source_type_label->setText(
                QString::fromUtf8(dataTypeDisplayName(dt).data(),
                                  static_cast<qsizetype>(dataTypeDisplayName(dt).size())));
    } else {
        _source_type_label->setText(QStringLiteral("Direct row pipeline (no external container)"));
    }
    _updateSourceDependentControls();
    _updateAutoName();
}

void ColumnConfigDialog::_onColumnNameEdited(QString const & /*text*/) {
    _auto_name = false;
}

void ColumnConfigDialog::_updateAutoName() {
    if (!_auto_name) {
        return;
    }
    QString name;
    if (_source_combo->currentIndex() >= 0) {
        name = _source_combo->currentData().toString();
    }
    if (name.isEmpty() && _row_source) {
        if (_row_source->kind == RowSourceKind::DataContainer) {
            name = QString::fromStdString(_row_source->data_key);
        } else if (_row_source->kind == RowSourceKind::TimeFrame) {
            name = QString::fromStdString(_row_source->time_key);
        } else if (_row_source->kind == RowSourceKind::EntityGroup) {
            name = QStringLiteral("group_%1").arg(_row_source->group_id);
        }
    }
    name.replace(QStringLiteral(" "), QStringLiteral("_"));

    _name_edit->blockSignals(true);
    _name_edit->setText(name);
    _name_edit->blockSignals(false);
}

void ColumnConfigDialog::_updateSourceDependentControls() {
    bool const has_external_source =
            _source_combo->currentIndex() >= 0 &&
            !_source_combo->currentData().toString().isEmpty();
    _half_open_check->setEnabled(has_external_source);
    _window_group->setEnabled(has_external_source);
}

void ColumnConfigDialog::_setupUi() {
    setWindowTitle(QStringLiteral("Configure Column"));
    setMinimumWidth(460);

    _layout = new QVBoxLayout(this);

    auto * source_group = new QGroupBox(QStringLiteral("Data Source"), this);
    auto * source_layout = new QFormLayout(source_group);

    _source_combo = new QComboBox(source_group);
    _source_combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    source_layout->addRow(QStringLiteral("Source Key:"), _source_combo);

    _source_type_label = new QLabel(source_group);
    _source_type_label->setStyleSheet(QStringLiteral("color: gray;"));
    source_layout->addRow(QStringLiteral("Type:"), _source_type_label);

    _half_open_check = new QCheckBox(
            QStringLiteral("Half-open gather window [start, end)"), source_group);
    source_layout->addRow(QString(), _half_open_check);
    _layout->addWidget(source_group);

    _window_group = new QGroupBox(QStringLiteral("Window Pipeline (Optional)"), this);
    auto * win_layout = new QVBoxLayout(_window_group);
    _window_pipeline_edit = new QTextEdit(_window_group);
    _window_pipeline_edit->setPlaceholderText(
            QStringLiteral("Optional element pipeline mapping each row -> ClockTicksInterval.\n"
                           "Leave empty to gather over each row interval directly or sample at row ClockTicks."));
    _window_pipeline_edit->setAcceptRichText(false);
    _window_pipeline_edit->setTabChangesFocus(false);
    auto mono_font = _window_pipeline_edit->font();
    mono_font.setFamily(QStringLiteral("monospace"));
    mono_font.setPointSize(9);
    _window_pipeline_edit->setFont(mono_font);
    _window_pipeline_edit->setMaximumHeight(110);
    win_layout->addWidget(_window_pipeline_edit);
    _layout->addWidget(_window_group);

    _pipeline_group = new QGroupBox(QStringLiteral("Column Pipeline"), this);
    auto * pipeline_layout = new QVBoxLayout(_pipeline_group);

    _pipeline_json_edit = new QTextEdit(_pipeline_group);
    _pipeline_json_edit->setPlaceholderText(
            QStringLiteral("PipelineDescriptor JSON (empty = passthrough).\n"
                           "Use 'Request from Transforms V2' or 'Load from Library...', or edit JSON directly."));
    _pipeline_json_edit->setAcceptRichText(false);
    _pipeline_json_edit->setTabChangesFocus(false);
    _pipeline_json_edit->setFont(mono_font);
    _pipeline_json_edit->setMaximumHeight(190);
    pipeline_layout->addWidget(_pipeline_json_edit);

    auto * btn_layout = new QHBoxLayout();

    _load_from_library_btn = new QPushButton(QStringLiteral("Load from Library..."), _pipeline_group);
    _load_from_library_btn->setToolTip(
            QStringLiteral("Choose a saved TransformsV2 pipeline from the library folder."));
    _load_from_library_btn->setEnabled(!_pipeline_library_dir.isEmpty());
    btn_layout->addWidget(_load_from_library_btn);

    _request_tv2_btn = new QPushButton(
            QStringLiteral("Request from Transforms V2"), _pipeline_group);
    _request_tv2_btn->setEnabled(_operation_context != nullptr);
    btn_layout->addWidget(_request_tv2_btn);

    _edit_in_tv2_btn = new QPushButton(
            QStringLiteral("Edit in Transforms V2"), _pipeline_group);
    _edit_in_tv2_btn->setEnabled(false);
    btn_layout->addWidget(_edit_in_tv2_btn);

    _validate_btn = new QPushButton(QStringLiteral("Validate"), _pipeline_group);
    btn_layout->addWidget(_validate_btn);
    pipeline_layout->addLayout(btn_layout);

    _validation_label = new QLabel(_pipeline_group);
    _validation_label->setWordWrap(true);
    pipeline_layout->addWidget(_validation_label);

    _layout->addWidget(_pipeline_group);

    auto * name_group = new QGroupBox(QStringLiteral("Column Name"), this);
    auto * name_layout = new QFormLayout(name_group);
    _name_edit = new QLineEdit(name_group);
    _name_edit->setPlaceholderText(QStringLiteral("Auto-generated from source key"));
    name_layout->addRow(QStringLiteral("Name:"), _name_edit);
    _layout->addWidget(name_group);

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

    connect(_pipeline_json_edit, &QTextEdit::textChanged, this, [this]() {
        bool const has_text = !_pipeline_json_edit->toPlainText().trimmed().isEmpty();
        bool const no_pending = _pending_operation_id.isEmpty();
        _edit_in_tv2_btn->setEnabled(has_text && no_pending && _operation_context != nullptr);
    });

    if (_operation_context != nullptr) {
        connect(_operation_context, &EditorLib::OperationContext::operationDelivered,
                this, &ColumnConfigDialog::_onOperationDelivered);
        connect(_operation_context, &EditorLib::OperationContext::operationClosed,
                this, &ColumnConfigDialog::_onOperationClosed);
    }
}

void ColumnConfigDialog::_populateSourceKeys() {
    _source_combo->blockSignals(true);
    _source_combo->clear();
    _source_combo->addItem(
            QStringLiteral("(Row source — direct row pipeline)"), QString{});

    if (_data_manager) {
        for (auto const & key: _data_manager->getAllKeys()) {
            DM_DataType const dt = _data_manager->getType(key);
            if (dt == DM_DataType::Unknown || dt == DM_DataType::Time || dt == DM_DataType::Media) {
                continue;
            }
            auto const label_sv = dataTypeDisplayName(dt);
            QString const type_label = QString::fromUtf8(
                    label_sv.data(), static_cast<qsizetype>(label_sv.size()));
            QString const display = QString::fromStdString(key) +
                                    QStringLiteral(" [") + type_label + QStringLiteral("]");
            _source_combo->addItem(display, QString::fromStdString(key));
        }
    }

    _source_combo->blockSignals(false);
    int const initial_idx = (_source_combo->count() > 1) ? 1 : 0;
    _source_combo->setCurrentIndex(initial_idx);
    _onSourceKeyChanged(initial_idx);
}

void ColumnConfigDialog::_applyColumnSpec(ColumnSpec const & column) {
    _auto_name = false;

    int matched_idx = 0;
    for (int i = 0; i < _source_combo->count(); ++i) {
        if (_source_combo->itemData(i).toString().toStdString() == column.source_key) {
            matched_idx = i;
            break;
        }
    }
    _source_combo->setCurrentIndex(matched_idx);
    _onSourceKeyChanged(matched_idx);

    _half_open_check->setChecked(column.half_open);

    if (column.window_pipeline.has_value() && !column.window_pipeline->steps.empty()) {
        _window_pipeline_edit->setPlainText(
                prettyFormatPipelineJson(rfl::json::write(*column.window_pipeline)));
    } else {
        _window_pipeline_edit->clear();
    }

    bool const has_pipe =
            !column.pipeline.steps.empty() || column.pipeline.range_reduction.has_value();
    if (has_pipe) {
        _pipeline_json_edit->setPlainText(
                prettyFormatPipelineJson(rfl::json::write(column.pipeline)));
    } else {
        _pipeline_json_edit->clear();
    }

    _name_edit->setText(QString::fromStdString(column.name));
}

void ColumnConfigDialog::_onValidateClicked() {
    QString msg;
    bool const ok = validateCurrentSpec(&msg);
    _validation_label->setStyleSheet(
            ok ? QStringLiteral("color: green;") : QStringLiteral("color: red;"));
    _validation_label->setText(msg);
}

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
    _edit_in_tv2_btn->setEnabled(_operation_context != nullptr && _pending_operation_id.isEmpty());
    _onValidateClicked();
    _updateAutoName();
}

void ColumnConfigDialog::_onRequestTV2Clicked() {
    if (_operation_context == nullptr) {
        _validation_label->setStyleSheet(QStringLiteral("color: red;"));
        _validation_label->setText(
                QStringLiteral("OperationContext not available. Cannot request pipeline."));
        return;
    }

    _cleanupPendingOperation();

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
    if (_operation_context == nullptr) {
        _validation_label->setStyleSheet(QStringLiteral("color: red;"));
        _validation_label->setText(
                QStringLiteral("OperationContext not available. Cannot edit pipeline."));
        return;
    }

    std::string const pipeline_text = _pipeline_json_edit->toPlainText().trimmed().toStdString();
    if (pipeline_text.empty()) {
        _validation_label->setStyleSheet(QStringLiteral("color: red;"));
        _validation_label->setText(
                QStringLiteral("No pipeline to edit. Use 'Request from Transforms V2' first."));
        return;
    }

    _cleanupPendingOperation();

    nlohmann::json envelope;
    auto const parsed = nlohmann::json::parse(pipeline_text, nullptr, /*allow_exceptions=*/false);
    envelope["pipeline"] = parsed.is_discarded() ? nlohmann::json(pipeline_text) : parsed;

    std::string source_key =
            _source_combo->currentIndex() >= 0
                    ? _source_combo->currentData().toString().toStdString()
                    : std::string{};
    if (source_key.empty() && _row_source && _row_source->kind == RowSourceKind::DataContainer) {
        source_key = _row_source->data_key;
    }
    if (!source_key.empty()) {
        envelope["input_key"] = source_key;
        if (_data_manager) {
            DM_DataType const dt = _data_manager->getType(source_key);
            if (dt != DM_DataType::Unknown && dt != DM_DataType::Time) {
                envelope["input_type"] = std::string{dataTypeClassName(dt)};
            }
        }
    }

    auto seed = EditorLib::OperationResult::create(
            EditorLib::DataChannels::TransformPipeline,
            envelope.dump());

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
                               "Modify the pipeline there, then click 'Send Pipeline'."));
    } else {
        _validation_label->setStyleSheet(QStringLiteral("color: red;"));
        _validation_label->setText(
                QStringLiteral("Failed to open Transforms V2 for editing."));
    }
}

void ColumnConfigDialog::_onOperationDelivered(
        EditorLib::PendingOperation const & op,
        EditorLib::OperationResult const & result) {
    if (op.requester.toString() != _requester_id) {
        return;
    }

    auto const * json_ptr = result.peek<std::string>();
    if (json_ptr == nullptr) {
        _validation_label->setStyleSheet(QStringLiteral("color: red;"));
        _validation_label->setText(
                QStringLiteral("Received result but could not extract pipeline JSON."));
        _resetRequestButton();
        return;
    }

    std::string pipeline_json_str = *json_ptr;
    std::string input_key;
    std::string input_type;
    auto const envelope = nlohmann::json::parse(*json_ptr, nullptr, /*allow_exceptions=*/false);
    if (!envelope.is_discarded() && envelope.is_object()) {
        if (envelope.contains("pipeline")) {
            auto const & pipe = envelope["pipeline"];
            pipeline_json_str = pipe.is_string() ? pipe.get<std::string>() : pipe.dump();
        }
        if (envelope.contains("input_key") && envelope["input_key"].is_string()) {
            input_key = envelope["input_key"].get<std::string>();
        }
        if (envelope.contains("input_type") && envelope["input_type"].is_string()) {
            input_type = envelope["input_type"].get<std::string>();
        }
    }

    if (!input_key.empty() &&
        !(_row_source && _row_source->kind == RowSourceKind::DataContainer &&
          _row_source->data_key == input_key &&
          _source_combo->currentData().toString().isEmpty())) {
        bool found = false;
        for (int i = 0; i < _source_combo->count(); ++i) {
            if (_source_combo->itemData(i).toString().toStdString() == input_key) {
                _source_combo->setCurrentIndex(i);
                found = true;
                break;
            }
        }
        if (!found) {
            QString display_type = QString::fromStdString(input_type);
            if (display_type.isEmpty() && _data_manager) {
                auto const label_sv = dataTypeDisplayName(_data_manager->getType(input_key));
                display_type = QString::fromUtf8(
                        label_sv.data(), static_cast<qsizetype>(label_sv.size()));
            }
            QString const display = QString::fromStdString(input_key) +
                                    QStringLiteral(" [") + display_type + QStringLiteral("]");
            _source_combo->addItem(display, QString::fromStdString(input_key));
            _source_combo->setCurrentIndex(_source_combo->count() - 1);
        }
    }

    _pipeline_json_edit->setPlainText(prettyFormatPipelineJson(pipeline_json_str));
    _onValidateClicked();

    if (op.keep_open_for_iteration) {
        _request_tv2_btn->setText(QStringLiteral("Editing in Transforms V2..."));
        _request_tv2_btn->setEnabled(false);
        _edit_in_tv2_btn->setEnabled(false);
    } else {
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
    if (!_pending_operation_id.isEmpty() && _operation_context != nullptr) {
        _operation_context->closeOperation(
                EditorLib::OperationId(_pending_operation_id),
                EditorLib::OperationCloseReason::RequesterClosed);
        _pending_operation_id.clear();
    }
}

void ColumnConfigDialog::_resetRequestButton() {
    if (_request_tv2_btn != nullptr) {
        _request_tv2_btn->setText(QStringLiteral("Request from Transforms V2"));
        _request_tv2_btn->setEnabled(_operation_context != nullptr);
    }
    if (_edit_in_tv2_btn != nullptr) {
        bool const has_text = !_pipeline_json_edit->toPlainText().trimmed().isEmpty();
        _edit_in_tv2_btn->setEnabled(has_text && _operation_context != nullptr);
    }
}
