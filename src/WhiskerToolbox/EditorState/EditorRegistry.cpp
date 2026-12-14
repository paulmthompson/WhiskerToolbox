#include "EditorRegistry.hpp"

#include "EditorState.hpp"
#include "OperationContext.hpp"
#include "SelectionContext.hpp"
#include "StrongTypes.hpp"
#include "TimeController/TimeController.hpp"

#include <rfl.hpp>
#include <rfl/json.hpp>

#include <algorithm>
#include <iostream>
#include <utility>

// === Serialization Structures ===

namespace {

struct SerializedState {
    std::string type_id;
    std::string instance_id;
    std::string display_name;
    std::string state_json;
};

struct SerializedWorkspace {
    std::string version = "1.0";
    std::vector<SerializedState> states;
    std::string primary_selection;
    std::vector<std::string> all_selections;
};

}// namespace

// === EditorRegistry Implementation ===

EditorRegistry::EditorRegistry(QObject * parent)
    : QObject(parent),
      _selection_context(std::make_unique<SelectionContext>(this)),
      _operation_context(std::make_unique<EditorLib::OperationContext>(this, this)),
      _time_controller(std::make_unique<TimeController>()) {

    // Wire SelectionContext changes to OperationContext
    // (operations may auto-close when selection changes)
    connect(_selection_context.get(), &SelectionContext::selectionChanged,
            _operation_context.get(), &EditorLib::OperationContext::onSelectionChanged);

    _time_controller->setOnTimeChanged([this](TimePosition const & pos) { emit timeChanged(pos); });
    _time_controller->setOnTimeKeyChanged([this](TimeKey new_key, TimeKey old_key) {
        emit activeTimeKeyChanged(std::move(new_key), std::move(old_key));
    });
}

EditorRegistry::~EditorRegistry() = default;

// === Type Registration ===

bool EditorRegistry::registerType(EditorTypeInfo info) {
    if (info.type_id.isEmpty()) {
        std::cerr << "EditorRegistry::registerType: type_id cannot be empty" << std::endl;
        return false;
    }

    // Validate factory requirements:
    // - Either create_editor_custom is set (handles everything), or
    // - create_state must be set (create_view is optional for state-only types)
    if (!info.create_editor_custom && !info.create_state) {
        std::cerr << "EditorRegistry::registerType: either create_state or create_editor_custom "
                  << "must be provided for " << info.type_id.toStdString() << std::endl;
        return false;
    }

    EditorTypeId const type_id(info.type_id);
    if (_types.contains(type_id)) {
        std::cerr << "EditorRegistry::registerType: type_id already registered: "
                  << info.type_id.toStdString() << std::endl;
        return false;
    }

    _types[type_id] = std::move(info);

    emit typeRegistered(type_id);
    return true;
}

bool EditorRegistry::unregisterType(EditorTypeId const & type_id) {
    auto it = _types.find(type_id);
    if (it == _types.end()) {
        return false;
    }

    _types.erase(it);
    emit typeUnregistered(type_id);
    return true;
}

bool EditorRegistry::hasType(EditorTypeId const & type_id) const {
    return _types.contains(type_id);
}

EditorRegistry::EditorTypeInfo EditorRegistry::typeInfo(EditorTypeId const & type_id) const {
    auto it = _types.find(type_id);
    if (it == _types.end()) {
        return EditorTypeInfo{};
    }
    return it->second;
}

std::vector<EditorRegistry::EditorTypeInfo> EditorRegistry::allTypes() const {
    std::vector<EditorTypeInfo> result;
    result.reserve(_types.size());
    for (auto const & [id, info]: _types) {
        result.push_back(info);
    }
    return result;
}

std::vector<EditorRegistry::EditorTypeInfo>
EditorRegistry::typesByMenuPath(QString const & path) const {
    std::vector<EditorTypeInfo> result;
    for (auto const & [id, info]: _types) {
        if (info.menu_path == path) {
            result.push_back(info);
        }
    }
    return result;
}

// === Editor Creation ===

EditorRegistry::EditorInstance EditorRegistry::createEditor(EditorTypeId const & type_id) {
    auto it = _types.find(type_id);
    if (it == _types.end()) {
        std::cerr << "EditorRegistry::createEditor: unknown type_id: "
                  << type_id.toStdString() << std::endl;
        return EditorInstance{nullptr, nullptr, nullptr};
    }

    auto const & type = it->second;

    // Use custom factory if provided
    if (type.create_editor_custom) {
        auto instance = type.create_editor_custom(this);
        if (instance.state && instance.view) {
            emit editorCreated(EditorInstanceId(instance.state->getInstanceId()), type_id);
        }
        return instance;
    }

    // Standard factory path: check that we have a view factory (required)
    if (!type.create_view) {
        std::cerr << "EditorRegistry::createEditor: create_view is null for "
                  << type_id.toStdString() << ". Use createState() for state-only types "
                  << "or provide create_editor_custom." << std::endl;
        return EditorInstance{nullptr, nullptr, nullptr};
    }

    // Create state
    auto state = type.create_state();
    if (!state) {
        std::cerr << "EditorRegistry::createEditor: create_state returned nullptr for "
                  << type_id.toStdString() << std::endl;
        return EditorInstance{nullptr, nullptr, nullptr};
    }

    // Register state
    registerState(state);

    // Create view
    auto * view = type.create_view(state);
    if (!view) {
        std::cerr << "EditorRegistry::createEditor: create_view returned nullptr for "
                  << type_id.toStdString() << std::endl;
        unregisterState(EditorInstanceId(state->getInstanceId()));
        return EditorInstance{nullptr, nullptr, nullptr};
    }

    // Create properties (optional)
    QWidget * properties = nullptr;
    if (type.create_properties) {
        properties = type.create_properties(state);
    }

    emit editorCreated(EditorInstanceId(state->getInstanceId()), type_id);

    return EditorInstance{
            .state = std::move(state),
            .view = view,
            .properties = properties};
}

std::shared_ptr<EditorState> EditorRegistry::createState(EditorTypeId const & type_id) {
    auto it = _types.find(type_id);
    if (it == _types.end()) {
        std::cerr << "EditorRegistry::createState: unknown type_id: "
                  << type_id.toStdString() << std::endl;
        return nullptr;
    }

    return it->second.create_state();
}

QWidget * EditorRegistry::createView(std::shared_ptr<EditorState> const & state) {
    if (!state) {
        return nullptr;
    }

    EditorTypeId const type_id(state->getTypeName());
    auto it = _types.find(type_id);
    if (it == _types.end()) {
        std::cerr << "EditorRegistry::createView: unknown type_id: "
                  << type_id.toStdString() << std::endl;
        return nullptr;
    }

    if (!it->second.create_view) {
        return nullptr;// No view factory - type uses create_editor_custom
    }

    return it->second.create_view(state);
}

QWidget * EditorRegistry::createProperties(std::shared_ptr<EditorState> const & state) {
    if (!state) {
        return nullptr;
    }

    EditorTypeId const type_id(state->getTypeName());
    auto it = _types.find(type_id);
    if (it == _types.end()) {
        std::cerr << "EditorRegistry::createProperties: unknown type_id: "
                  << type_id.toStdString() << std::endl;
        return nullptr;
    }

    if (!it->second.create_properties) {
        return nullptr;// No properties factory - valid
    }

    return it->second.create_properties(state);
}

// === State Registry ===

void EditorRegistry::registerState(std::shared_ptr<EditorState> const & state) {
    if (!state) {
        return;
    }

    EditorInstanceId const instance_id(state->getInstanceId());

    if (_states.contains(instance_id)) {
        return;// Already registered
    }

    _states[instance_id] = state;
    connectStateSignals(state.get());

    emit stateRegistered(instance_id, EditorTypeId(state->getTypeName()));
    emit workspaceChanged();
}

void EditorRegistry::unregisterState(EditorInstanceId const & instance_id) {
    auto it = _states.find(instance_id);
    if (it == _states.end()) {
        return;
    }

    auto state = it->second;
    disconnect(state.get(), nullptr, this, nullptr);

    _states.erase(it);

    // Notify OperationContext to close any operations involving this editor
    _operation_context->onEditorUnregistered(instance_id);

    emit stateUnregistered(instance_id);
    emit workspaceChanged();
    emit unsavedChangesChanged(hasUnsavedChanges());
}

std::shared_ptr<EditorState> EditorRegistry::state(EditorInstanceId const & instance_id) const {
    auto it = _states.find(instance_id);
    if (it != _states.end()) {
        return it->second;
    }
    return nullptr;
}

std::vector<std::shared_ptr<EditorState>>
EditorRegistry::statesByType(EditorTypeId const & type_id) const {
    std::vector<std::shared_ptr<EditorState>> result;
    for (auto const & [id, s]: _states) {
        if (s->getTypeName() == type_id.toString()) {
            result.push_back(s);
        }
    }
    return result;
}

std::vector<std::shared_ptr<EditorState>> EditorRegistry::allStates() const {
    std::vector<std::shared_ptr<EditorState>> result;
    result.reserve(_states.size());
    for (auto const & [id, s]: _states) {
        result.push_back(s);
    }
    return result;
}

size_t EditorRegistry::stateCount() const {
    return _states.size();
}

// === Selection & Data ===

SelectionContext * EditorRegistry::selectionContext() const {
    return _selection_context.get();
}

EditorLib::OperationContext * EditorRegistry::operationContext() const {
    return _operation_context.get();
}

void EditorRegistry::setOpenEditorCallback(OpenEditorCallback callback) {
    _open_editor_callback = std::move(callback);
}

std::shared_ptr<EditorState> EditorRegistry::openEditor(EditorTypeId const & type_id) {
    if (_open_editor_callback) {
        return _open_editor_callback(type_id);
    }
    return nullptr;
}

// === Serialization ===

void EditorRegistry::cacheClosedState(EditorTypeId const & type_id, std::string state_json) {
    _closed_state_cache[type_id] = std::move(state_json);
}

std::optional<std::string> EditorRegistry::getCachedState(EditorTypeId const & type_id) const {
    auto it = _closed_state_cache.find(type_id);
    if (it != _closed_state_cache.end()) {
        return it->second;
    }
    return std::nullopt;
}

void EditorRegistry::clearStateCache() {
    _closed_state_cache.clear();
}

std::string EditorRegistry::toJson() const {
    SerializedWorkspace workspace;

    for (auto const & [id, s]: _states) {
        SerializedState serialized;
        serialized.type_id = s->getTypeName().toStdString();
        serialized.instance_id = s->getInstanceId().toStdString();
        serialized.display_name = s->getDisplayName().toStdString();
        serialized.state_json = s->toJson();
        workspace.states.push_back(std::move(serialized));
    }

    workspace.primary_selection = _selection_context->primarySelectedData().toStdString();
    for (auto const & key: _selection_context->allSelectedData()) {
        workspace.all_selections.push_back(key.toStdString());
    }

    return rfl::json::write(workspace);
}

bool EditorRegistry::fromJson(std::string const & json) {
    auto result = rfl::json::read<SerializedWorkspace>(json);
    if (!result) {
        std::cerr << "EditorRegistry::fromJson: failed to parse JSON" << std::endl;
        return false;
    }

    auto const & workspace = *result;

    // Clear existing states
    auto old_states = allStates();
    for (auto const & s: old_states) {
        unregisterState(EditorInstanceId(s->getInstanceId()));
    }

    // Clear the closed-state cache — workspace restore defines the starting state
    clearStateCache();

    // Restore states
    for (auto const & serialized: workspace.states) {
        EditorTypeId const type_id(QString::fromStdString(serialized.type_id));

        auto it = _types.find(type_id);
        if (it == _types.end()) {
            std::cerr << "EditorRegistry::fromJson: unknown type: "
                      << serialized.type_id << ", skipping" << std::endl;
            continue;
        }

        auto state = it->second.create_state();
        if (!state) {
            continue;
        }

        if (!state->fromJson(serialized.state_json)) {
            std::cerr << "EditorRegistry::fromJson: failed to restore state for "
                      << serialized.instance_id << std::endl;
            continue;
        }

        state->setDisplayName(QString::fromStdString(serialized.display_name));
        registerState(state);
    }

    // Restore selection
    // Important: setSelectedData() must be called first because it clears
    // _selected_data. Then addToSelection() adds the remaining keys.
    SelectionSource const source{EditorInstanceId("EditorRegistry"), "fromJson"};
    _selection_context->clearSelection(source);
    if (!workspace.primary_selection.empty()) {
        _selection_context->setSelectedData(
                SelectedDataKey(QString::fromStdString(workspace.primary_selection)), source);
    }
    for (auto const & key: workspace.all_selections) {
        _selection_context->addToSelection(SelectedDataKey(QString::fromStdString(key)), source);
    }

    return true;
}

bool EditorRegistry::hasUnsavedChanges() const {
    return std::any_of(_states.begin(), _states.end(),
                       [](auto const & pair) { return pair.second->isDirty(); });
}

void EditorRegistry::markAllClean() {
    for (auto & [id, s]: _states) {
        s->markClean();
    }
}

// === Global Time ===

void EditorRegistry::setCurrentTime(TimePosition const & position) {
    _time_controller->setCurrentTime(position);
}

void EditorRegistry::setCurrentTime(TimeFrameIndex index, std::shared_ptr<TimeFrame> time_frame) {
    _time_controller->setCurrentTime(index, std::move(time_frame));
}

TimePosition EditorRegistry::currentPosition() const {
    return _time_controller->currentPosition();
}

void EditorRegistry::setActiveTimeKey(TimeKey key) {
    _time_controller->setActiveTimeKey(std::move(key));
}

TimeKey EditorRegistry::activeTimeKey() const {
    return _time_controller->activeTimeKey();
}

TimeFrameIndex EditorRegistry::currentTimeIndex() const {
    return _time_controller->currentTimeIndex();
}

std::shared_ptr<TimeFrame> EditorRegistry::currentTimeFrame() const {
    return _time_controller->currentTimeFrame();
}

TimeController * EditorRegistry::timeController() const {
    return _time_controller.get();
}

void EditorRegistry::setCurrentTime(int64_t time) {
    _time_controller->setCurrentTime(TimePosition(time, nullptr));
}

// === Private ===

void EditorRegistry::onStateChanged() {
    emit workspaceChanged();
}

void EditorRegistry::onStateDirtyChanged(bool /*is_dirty*/) {
    emit unsavedChangesChanged(hasUnsavedChanges());
}

void EditorRegistry::connectStateSignals(EditorState * state) const {
    connect(state, &EditorState::stateChanged, this, &EditorRegistry::onStateChanged);
    connect(state, &EditorState::dirtyChanged, this, &EditorRegistry::onStateDirtyChanged);
}
