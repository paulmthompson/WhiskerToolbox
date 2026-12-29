#ifndef TRANSFORMS_V2_PROPERTIES_WIDGET_HPP
#define TRANSFORMS_V2_PROPERTIES_WIDGET_HPP

/**
 * @file TransformsV2Properties_Widget.hpp
 * @brief Properties panel widget for TransformsV2 transform pipelines
 *
 * This widget provides the UI for configuring and executing TransformsV2
 * transform pipelines. It is placed in the Right (properties) zone.
 *
 * Implements DataFocusAware to respond to data selection in DataManager_Widget.
 * When data is focused, the widget updates the input display and filters
 * available transforms to those compatible with the focused data type.
 */

#include "EditorState/DataFocusAware.hpp"
#include "EditorState/StrongTypes.hpp"
#include "UI/MultiInputStepContext.hpp"
#include "UI/PipelineStepListWidget.hpp"

#include <QWidget>

#include <memory>
#include <optional>
#include <string>
#include <typeindex>
#include <vector>

namespace EditorLib {
class OperationContext;
struct PendingOperation;
}// namespace EditorLib

class TransformsV2State;
class SelectionContext;
class DataManager;
class StepConfigPanel;
class QLabel;
class QGroupBox;
class QComboBox;
class Section;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QTextEdit;
class QVBoxLayout;

namespace Ui {
class TransformsV2Properties_Widget;
}

namespace Neuralyzer::Transforms::V2::Examples {
struct PipelineDescriptor;
struct PipelineStepDescriptor;
}// namespace Neuralyzer::Transforms::V2::Examples

/**
 * @brief Main properties widget for TransformsV2 pipeline builder
 *
 * Integrates:
 * - Input Selector (DataFocusAware) — responds to data selection
 * - Pipeline Step List — add/remove transform steps with inline transform browser
 * - Step Configuration — auto-generated parameter forms
 * - Type Chain Validation — inline validation of the pipeline
 */
class TransformsV2Properties_Widget : public QWidget, public DataFocusAware {
    Q_OBJECT

public:
    /**
     * @brief Construct the properties widget
     * @param state Shared TransformsV2 editor state
     * @param selection_context Selection context for DataFocusAware (may be nullptr)
     * @param pipeline_config_dir Application config directory for the pipeline library
     *        (StateManager::configDir()); empty skips library directory setup
     * @param parent Parent widget
     */
    explicit TransformsV2Properties_Widget(std::shared_ptr<TransformsV2State> state,
                                           SelectionContext * selection_context,
                                           QString pipeline_config_dir = {},
                                           QWidget * parent = nullptr);
    ~TransformsV2Properties_Widget() override;

    // === DataFocusAware ===
    void onDataFocusChanged(EditorLib::SelectedDataKey const & data_key,
                            QString const & data_type) override;

    /**
     * @brief Set the OperationContext for inter-widget pipeline delivery
     *
     * When set, the widget shows a "Send Pipeline" button whenever
     * there is a pending operation from a consumer (e.g., TensorDesigner's
     * ColumnConfigDialog). Clicking the button delivers the current
     * pipeline JSON to the requester.
     *
     * @param context OperationContext instance (can be nullptr)
     */
    void setOperationContext(EditorLib::OperationContext * context);

signals:
    /**
     * @brief Emitted whenever the pipeline descriptor changes
     *
     * This signal fires on any change to the pipeline (UI edits or JSON edits).
     * External consumers can connect to this for real-time updates.
     * @param pipeline_json The current pipeline descriptor as a JSON string
     */
    void pipelineDescriptorChanged(std::string const & pipeline_json);

private slots:
    void onStepSelected(int step_index);
    void onPipelineChanged();
    void onStepParametersChanged(std::string const & params_json);
    void onStepAdditionalInputChanged(std::string const & additional_input_key);
    void onValidationChanged(bool all_valid);
    void onJsonPanelEdited();
    void onCopyJsonClicked();
    void onLoadJsonClicked();
    void onSaveJsonClicked();
    void onLibraryClicked();
    void onSaveToLibraryClicked();
    void onApplyJsonClicked();

    // Execution slots
    void onExecuteClicked();
    void onOutputKeyEdited(QString const & text);

    // OperationContext delivery
    void onDeliverPipelineClicked();
    void onPendingOperationChanged(EditorLib::EditorTypeId const & producer_type);

private:
    void setupUI();
    void updateInputDisplay();
    void resolveInputTypes();

    /**
     * @brief Resolve the container type name from DataManager using the data key
     *
     * Looks up the DM_DataType for the given key via DataManager::getType()
     * and converts it to the container class name string expected by
     * TypeIndexMapper::tryStringToContainer (e.g. "MaskData", "LineData").
     *
     * @param key The data key in DataManager
     * @return Container type name string, or empty string if unresolvable
     */
    [[nodiscard]] std::string resolveDataTypeFromManager(std::string const & key) const;

    /**
     * @brief Build transform step descriptors from the step list widget
     * @return Step descriptors for the current UI pipeline list
     */
    [[nodiscard]] std::vector<Neuralyzer::Transforms::V2::Examples::PipelineStepDescriptor>
    buildStepDescriptorsFromUI() const;

    /**
     * @brief Parse the JSON panel into a PipelineDescriptor when valid
     * @return Parsed descriptor, or empty if the panel text is invalid
     */
    [[nodiscard]] std::optional<Neuralyzer::Transforms::V2::Examples::PipelineDescriptor>
    parseJsonPanelDescriptor() const;

    /**
     * @brief Merge UI step list into a base descriptor, preserving non-UI fields
     * @param base Descriptor supplying metadata, pre_reductions, and range_reduction
     * @return Descriptor with steps replaced from the UI
     */
    [[nodiscard]] Neuralyzer::Transforms::V2::Examples::PipelineDescriptor mergeStepsIntoDescriptor(
            Neuralyzer::Transforms::V2::Examples::PipelineDescriptor base) const;

    /**
     * @brief Build the full PipelineDescriptor from JSON panel plus UI steps
     */
    [[nodiscard]] Neuralyzer::Transforms::V2::Examples::PipelineDescriptor currentPipelineDescriptor() const;

    /**
     * @brief Serialize the current pipeline descriptor to JSON
     * @return JSON string representing the PipelineDescriptor
     */
    [[nodiscard]] std::string buildJsonFromUI() const;

    /**
     * @brief Default directory for pipeline file dialogs
     */
    [[nodiscard]] QString pipelineLibraryFallbackDir() const;

    /**
     * @brief Sync the JSON panel text from the current UI state
     *
     * Called after any UI change (add/remove/reorder steps, parameter changes, etc.).
     * Suppresses feedback loops with _syncing_json guard.
     */
    void syncJsonFromUI();

    /**
     * @brief Rebuild the UI from a JSON string
     * @param json_str The PipelineDescriptor JSON to load
     * @return true if the JSON was valid and loaded successfully
     */
    bool loadUIFromJson(std::string const & json_str);

    /**
     * @brief Generate an output key name from the input key and last transform
     * @return Auto-generated output key string
     */
    [[nodiscard]] std::string generateOutputName() const;

    /**
     * @brief Update the output key line edit with an auto-generated name
     */
    void updateOutputKeyFromPipeline();

    /**
     * @brief Update execute button enabled state based on validation
     */
    void updateExecuteButtonState();

    /**
     * @brief Refresh validation label text for type errors and multi-input state
     */
    void updateValidationLabel();

    /**
     * @brief Build multi-input context for the selected step config panel
     */
    [[nodiscard]] MultiInputStepContext buildMultiInputStepContext(
            PipelineStepEntry const & step) const;

    /**
     * @brief Refresh the selected step's configuration panel
     */
    void refreshSelectedStepConfig();

    /**
     * @brief Return true when pipeline is exactly one multi-input step
     */
    [[nodiscard]] bool isSingleStepBinaryPipeline() const;

    /**
     * @brief Return true when JSON panel contains pre_reductions or range_reduction
     */
    [[nodiscard]] bool hasJsonPreOrRangeReduction() const;

    /**
     * @brief Refresh the output TimeKey combo box with keys from DataManager
     */
    void refreshTimeKeyCombo();

    /**
     * @brief Attempt to deliver the current pipeline JSON to a pending consumer
     *
     * If there is a pending operation for "TransformsV2Widget", delivers
     * the pipeline JSON via OperationContext.
     *
     * @return true if delivery succeeded
     */
    bool tryDeliverPipeline();

    /**
     * @brief Update visibility/state of the deliver button based on pending operations
     */
    void updateDeliverButtonState();

    /**
     * @brief Load seed data from a pending operation into the UI
     *
     * Called when a new pending operation arrives with seed data.
     * Parses the seed envelope JSON and loads the pipeline into the UI.
     *
     * @param op The pending operation containing seed data
     */
    void loadSeedFromOperation(EditorLib::PendingOperation const & op);

    /// Guard against feedback loops during bidirectional sync
    bool _syncing_json = false;

    std::unique_ptr<Ui::TransformsV2Properties_Widget> ui;
    std::shared_ptr<TransformsV2State> _state;
    SelectionContext * _selection_context = nullptr;
    QString _config_dir;
    QString _pipeline_library_dir;

    // Input state
    std::string _input_data_key;
    std::string _input_data_type_name;// e.g. "MaskData", "AnalogTimeSeries"
    std::type_index _input_element_type{typeid(void)};
    std::type_index _input_container_type{typeid(void)};
    bool _input_pinned = false;///< True once the pipeline has steps; ignores DataManager focus changes

    // Sub-widgets
    QLabel * _input_key_label = nullptr;
    QLabel * _input_type_label = nullptr;
    QLabel * _input_pinned_label = nullptr;///< Shows "(locked)" when pinned
    QGroupBox * _input_group = nullptr;
    PipelineStepListWidget * _step_list = nullptr;
    StepConfigPanel * _step_config = nullptr;
    QLabel * _validation_label = nullptr;

    // JSON Panel
    Section * _json_section = nullptr;
    QTextEdit * _json_panel = nullptr;
    QPushButton * _copy_json_button = nullptr;
    QPushButton * _library_button = nullptr;
    QPushButton * _load_json_button = nullptr;
    QPushButton * _save_json_button = nullptr;
    QPushButton * _save_to_library_button = nullptr;
    QPushButton * _apply_json_button = nullptr;

    // Output & Execution
    QGroupBox * _output_group = nullptr;
    QLineEdit * _output_key_edit = nullptr;
    QComboBox * _output_time_key_combo = nullptr;///< TimeKey selector for output data
    QComboBox * _execution_mode_combo = nullptr;
    QPushButton * _execute_button = nullptr;
    QProgressBar * _progress_bar = nullptr;
    QLabel * _progress_label = nullptr;
    QLabel * _error_label = nullptr;
    bool _output_key_user_edited = false;///< True if user manually edited the output key

    // OperationContext delivery
    EditorLib::OperationContext * _operation_context = nullptr;
    QPushButton * _deliver_pipeline_btn = nullptr;
};

#endif// TRANSFORMS_V2_PROPERTIES_WIDGET_HPP
