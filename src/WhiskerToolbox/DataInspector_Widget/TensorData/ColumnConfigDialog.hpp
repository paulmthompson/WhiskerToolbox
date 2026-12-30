/**
 * @file ColumnConfigDialog.hpp
 * @brief Modal/modeless Qt dialog for authoring and type-checking a single `ColumnSpec`
 *
 * Edits one declarative `Neuralyzer::TensorDesign::ColumnSpec` against the hosting designer's
 * active `RowSourceSpec`: an optional external `DataManager` `source_key` (or direct row-pipeline
 * mode when omitted), an optional `window_pipeline` mapping each row to a `ClockTicksInterval`,
 * a `half_open` window boundary toggle, a `TransformsV2` `pipeline` JSON editor (with library
 * loading and `OperationContext` round-trips to `TransformsV2Widget`), and a column name.
 * Validation queries `CompiledTensorDesignPlan::describeRowSource` alongside `TypeChainResolver`
 * so domain and terminal-type mismatches surface before building the tensor.
 *
 * @note Owns Qt form widgets and `OperationContext` request lifetime for one column; does not
 *       compile or register `TensorData` objects in `DataManager`.
 */
#ifndef COLUMN_CONFIG_DIALOG_HPP
#define COLUMN_CONFIG_DIALOG_HPP

#include <QDialog>
#include <QString>

#include <memory>

class DataManager;
class QCheckBox;
class QComboBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTextEdit;
class QVBoxLayout;
class QWidget;

namespace EditorLib {
class OperationContext;
struct PendingOperation;
class OperationResult;
struct EditorInstanceId;
struct OperationId;
}// namespace EditorLib

namespace Neuralyzer::TensorDesign {
struct ColumnSpec;
struct RowSourceSpec;
}// namespace Neuralyzer::TensorDesign

/**
 * @brief Dialog for configuring and validating a single `Neuralyzer::TensorDesign::ColumnSpec`.
 */
class ColumnConfigDialog : public QDialog {
    Q_OBJECT

public:
    /**
     * @brief Construct a blank column configuration dialog without a row-source constraint.
     *
     * @param data_manager Workspace `DataManager` used for source enumeration and type lookup (nullable).
     * @param operation_context Optional `OperationContext` for `TransformsV2Widget` pipeline requests.
     * @param pipeline_library_dir Directory containing saved `TransformsV2` JSON pipelines (empty disables library button).
     * @param parent Optional parent widget.
     */
    explicit ColumnConfigDialog(
            std::shared_ptr<DataManager> data_manager,
            EditorLib::OperationContext * operation_context = nullptr,
            QString pipeline_library_dir = {},
            QWidget * parent = nullptr);

    /**
     * @brief Construct a column configuration dialog bound to @p row_source.
     *
     * @param data_manager Workspace `DataManager` used for row-domain and source type lookup (nullable).
     * @param row_source Active row-source selector from `TensorDesigner`.
     * @param operation_context Optional `OperationContext` for `TransformsV2Widget` pipeline requests.
     * @param pipeline_library_dir Directory containing saved `TransformsV2` JSON pipelines.
     * @param parent Optional parent widget.
     */
    ColumnConfigDialog(
            std::shared_ptr<DataManager> data_manager,
            Neuralyzer::TensorDesign::RowSourceSpec const & row_source,
            EditorLib::OperationContext * operation_context = nullptr,
            QString pipeline_library_dir = {},
            QWidget * parent = nullptr);

    /**
     * @brief Construct a column configuration dialog pre-populated with an existing @p column.
     *
     * @param data_manager Workspace `DataManager` used for row-domain and source type lookup (nullable).
     * @param row_source Active row-source selector from `TensorDesigner`.
     * @param column Existing `ColumnSpec` to display and edit.
     * @param operation_context Optional `OperationContext` for `TransformsV2Widget` pipeline requests.
     * @param pipeline_library_dir Directory containing saved `TransformsV2` JSON pipelines.
     * @param parent Optional parent widget.
     */
    ColumnConfigDialog(
            std::shared_ptr<DataManager> data_manager,
            Neuralyzer::TensorDesign::RowSourceSpec const & row_source,
            Neuralyzer::TensorDesign::ColumnSpec const & column,
            EditorLib::OperationContext * operation_context = nullptr,
            QString pipeline_library_dir = {},
            QWidget * parent = nullptr);

    ~ColumnConfigDialog() override;

    /**
     * @brief Build a `ColumnSpec` from the current dialog widget values.
     *
     * @post Invalid or empty JSON text leaves the corresponding `PipelineDescriptor` default-empty;
     *       call `validateCurrentSpec()` to inspect parse and type-chain diagnostics.
     */
    [[nodiscard]] Neuralyzer::TensorDesign::ColumnSpec getColumnSpec() const;

    /**
     * @brief Validate JSON syntax and static `TypeChainResolver` compatibility for the current form state.
     *
     * @param diagnostic_out Optional string populated with human-readable validation feedback.
     * @return `true` when the column's `window_pipeline` (if any) and `pipeline` parse cleanly and
     *         type-check against the active `RowSourceSpec` and `DataManager` containers.
     */
    [[nodiscard]] bool validateCurrentSpec(QString * diagnostic_out = nullptr) const;

private slots:
    void _onSourceKeyChanged(int index);
    void _onColumnNameEdited(QString const & text);
    void _updateAutoName();
    void _onValidateClicked();
    void _onRequestTV2Clicked();
    void _onEditInTV2Clicked();
    void _onLoadFromLibraryClicked();
    void _onOperationDelivered(
            EditorLib::PendingOperation const & op,
            EditorLib::OperationResult const & result);
    void _onOperationClosed(EditorLib::OperationId const & id);

private:
    void _setupUi();
    void _connectSignals();
    void _populateSourceKeys();
    void _applyColumnSpec(Neuralyzer::TensorDesign::ColumnSpec const & column);
    void _updateSourceDependentControls();
    void _cleanupPendingOperation();
    void _resetRequestButton();

    std::shared_ptr<DataManager> _data_manager;
    std::unique_ptr<Neuralyzer::TensorDesign::RowSourceSpec> _row_source;
    EditorLib::OperationContext * _operation_context{nullptr};
    QString _requester_id;
    QString _pending_operation_id;
    QString _pipeline_library_dir;
    bool _auto_name{true};

    QVBoxLayout * _layout{nullptr};
    QComboBox * _source_combo{nullptr};
    QLabel * _source_type_label{nullptr};
    QCheckBox * _half_open_check{nullptr};

    QGroupBox * _window_group{nullptr};
    QTextEdit * _window_pipeline_edit{nullptr};

    QGroupBox * _pipeline_group{nullptr};
    QTextEdit * _pipeline_json_edit{nullptr};
    QPushButton * _validate_btn{nullptr};
    QPushButton * _load_from_library_btn{nullptr};
    QPushButton * _request_tv2_btn{nullptr};
    QPushButton * _edit_in_tv2_btn{nullptr};
    QLabel * _validation_label{nullptr};

    QLineEdit * _name_edit{nullptr};
};

#endif// COLUMN_CONFIG_DIALOG_HPP
