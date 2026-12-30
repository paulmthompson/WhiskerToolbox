/**
 * @file TensorDesigner.hpp
 * @brief Interactive Qt panel for authoring, serializing, and building lazy-column `TensorData` tables
 *
 * Presents a three-mode workspace row-source selector (`DataContainer`, `TimeFrame`, or
 * `EntityGroup` mapped to `Neuralyzer::TensorDesign::RowSourceSpec`) alongside an editable list of
 * `ColumnSpec` column recipes, preset expansion helpers, JSON save/load, and deferred `DataManager`
 * registration via `CompiledTensorDesignPlan` and `TensorDesignBuilder`. Output row-axis metadata
 * (`RowType::EntityId`, `RowType::TimeFrameIndex`, or `RowType::Ordinal`) is derived automatically
 * from the chosen row source at build time rather than authored manually in the UI.
 *
 * @note Owns interactive form state and dialog orchestration for `TensorInspector`; compilation,
 *       provenance `OpNode` commitment, and dirty-row caching live in `TensorDesign`.
 */
#ifndef TENSOR_DESIGNER_HPP
#define TENSOR_DESIGNER_HPP

#include <QPointer>
#include <QWidget>

#include <memory>
#include <string>
#include <vector>

class ColumnConfigDialog;
class DataInspectorState;
class DataManager;
class QHBoxLayout;
class QComboBox;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QVBoxLayout;
class SelectionContext;

namespace EditorLib {
class OperationContext;
}// namespace EditorLib

namespace Neuralyzer::TensorDesign {
struct ColumnSpec;
struct RowSourceSpec;
}// namespace Neuralyzer::TensorDesign

/**
 * @brief Interactive design-mode panel embedded inside `TensorInspector` for building `TensorData`.
 */
class TensorDesigner : public QWidget {
    Q_OBJECT

public:
    explicit TensorDesigner(
            std::shared_ptr<DataManager> data_manager,
            QWidget * parent = nullptr);
    ~TensorDesigner() override;

    /**
     * @brief Bind a `SelectionContext` for `dataFocusChanged` status hints (nullable).
     */
    void setSelectionContext(SelectionContext * context);

    /**
     * @brief Bind an `OperationContext` forwarded to `ColumnConfigDialog` for `TransformsV2Widget` requests.
     */
    void setOperationContext(EditorLib::OperationContext * context);

    /**
     * @brief Configure the `TransformsV2` pipeline library directory forwarded to `ColumnConfigDialog`.
     */
    void setPipelineLibraryDir(QString const & library_dir);

    /**
     * @brief Bind `DataInspectorState` so the inspector is auto-pinned while modal/modeless dialogs or builds run.
     */
    void setInspectorState(std::shared_ptr<DataInspectorState> state);

    /**
     * @brief Return the `DataManager` key assigned to the designed tensor (empty until set or built).
     */
    [[nodiscard]] std::string tensorKey() const { return _tensor_key; }

    /**
     * @brief Set the target `DataManager` key for subsequent builds.
     */
    void setTensorKey(std::string const & key);

    /**
     * @brief Serialize the current `DesignSpec` (`tensor_key`, `row_source`, `columns`) to JSON.
     */
    [[nodiscard]] std::string toJson() const;

    /**
     * @brief Parse and expand a `DesignSpec` JSON document (including table and column presets) into the UI.
     *
     * @return `true` when @p json parses into a valid `DesignSpec`.
     */
    bool fromJson(std::string const & json);

signals:
    /**
     * @brief Emitted after a designed `TensorData` has been registered in `DataManager`.
     */
    void tensorCreated(QString const & key);

    /**
     * @brief Emitted when the designer requests inspecting @p key.
     */
    void dataFocusRequested(QString const & key);

private slots:
    void _onRowSourceTypeChanged(int index);
    void _onRowSourceKeyChanged(int index);
    void _onAddColumnClicked();
    void _onApplyDesignPresetClicked();
    void _onAddPresetClicked();
    void _onRemoveColumnClicked();
    void _onEditColumnClicked();
    void _onColumnDoubleClicked(QListWidgetItem * item);
    void _onBuildClicked();
    void _onSaveJsonClicked();
    void _onLoadJsonClicked();
    void _onDataFocusChanged(QString const & data_key, QString const & data_type);

private:
    void _setupUi();
    void _connectSignals();
    void _populateRowSourceKeys();
    void _selectCurrentRowSourceItem();
    void _refreshColumnList();
    void _buildTensor();
    void _updateStatus(QString const & message);
    void _updateRowTypeDescription(int combo_index);
    void _pinInspectorForDialog();
    void _unpinInspectorAfterDialog();
    void _onDialogAcceptedAdd();
    void _onDialogAcceptedEdit(int row);

    std::shared_ptr<DataManager> _data_manager;
    SelectionContext * _selection_context{nullptr};
    EditorLib::OperationContext * _operation_context{nullptr};
    QString _pipeline_library_dir;
    std::shared_ptr<DataInspectorState> _inspector_state;
    std::string _tensor_key;

    QPointer<ColumnConfigDialog> _active_dialog;
    bool _was_pinned_before_dialog{false};

    std::unique_ptr<Neuralyzer::TensorDesign::RowSourceSpec> _row_source;
    std::vector<Neuralyzer::TensorDesign::ColumnSpec> _columns;

    QVBoxLayout * _main_layout{nullptr};
    QLabel * _row_section_label{nullptr};
    QComboBox * _row_type_combo{nullptr};
    QComboBox * _row_source_combo{nullptr};
    QLabel * _row_type_description_label{nullptr};
    QLabel * _row_info_label{nullptr};

    QLabel * _col_section_label{nullptr};
    QListWidget * _column_list{nullptr};
    QHBoxLayout * _col_button_layout{nullptr};
    QPushButton * _add_col_btn{nullptr};
    QPushButton * _apply_design_preset_btn{nullptr};
    QPushButton * _add_preset_btn{nullptr};
    QPushButton * _edit_col_btn{nullptr};
    QPushButton * _remove_col_btn{nullptr};

    QHBoxLayout * _action_layout{nullptr};
    QPushButton * _build_btn{nullptr};
    QPushButton * _save_json_btn{nullptr};
    QPushButton * _load_json_btn{nullptr};

    QLabel * _status_label{nullptr};
};

#endif// TENSOR_DESIGNER_HPP
