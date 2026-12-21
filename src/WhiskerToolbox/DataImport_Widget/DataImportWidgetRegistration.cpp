#include "DataImportWidgetRegistration.hpp"

#include "DataImportViewWidget.hpp"
#include "DataImportWidgetState.hpp"
#include "DataImport_Widget.hpp"
#include "DataManager/DataManager.hpp"
#include "EditorState/EditorRegistry.hpp"
#include "GenericDataImport_Widget.hpp"
#include "ImportPreviewContext.hpp"

#include <QObject>

#include <iostream>
#include <utility>

namespace DataImportWidgetModule {

void registerTypes(EditorRegistry * registry,
                   std::shared_ptr<DataManager> const & data_manager,
                   commands::CommandDispatcher * dispatcher,
                   std::function<void()> on_export_load_config) {

    if (!registry) {
        std::cerr << "DataImportWidgetModule::registerTypes: registry is null" << std::endl;
        return;
    }

    // Capture dependencies for lambdas
    auto * cd = dispatcher;
    auto export_cb = std::move(on_export_load_config);

    registry->registerType({.type_id = QStringLiteral("DataImportWidget"),
                            .display_name = QStringLiteral("Data Import"),
                            .icon_path = QString{},// TODO: Add import icon
                            .menu_path = QStringLiteral("View/Tools"),

                            // Zone placement: View/Properties split matching DataInspector
                            // Center = DataImportViewWidget (Source File + Data Preview tabs)
                            // Right  = DataImport_Widget (import form & AutoParamWidget)
                            .preferred_zone = Zone::Center,
                            .properties_zone = Zone::Right,
                            .prefers_split = false,
                            .properties_as_tab = true,
                            .auto_raise_properties = true,

                            .allow_multiple = false,// Single instance only

                            // State factory - creates the shared state object
                            .create_state = []() { return std::make_shared<DataImportWidgetState>(); },

                            // View/Properties factories unused because create_editor_custom wires them together
                            .create_view = nullptr,
                            .create_properties = nullptr,

                            // Custom editor creation wires Center preview <-> Right properties panel
                            .create_editor_custom = [data_manager, cd, export_cb](EditorRegistry * reg)
                                    -> EditorRegistry::EditorInstance {
                                auto state = std::make_shared<DataImportWidgetState>();
                                auto * selection_context = reg->selectionContext();

                                auto * view = new DataImportViewWidget();
                                auto * properties = new DataImport_Widget(
                                        state, data_manager, selection_context, nullptr, cd, export_cb);

                                properties->setMinimumSize(300, 400);
                                properties->setSizePolicy(
                                        QSizePolicy::MinimumExpanding, QSizePolicy::Preferred);

                                // Properties (Right) -> View (Center)
                                QObject::connect(properties, &DataImport_Widget::previewContextChanged,
                                                 view, &DataImportViewWidget::updateSourcePreview);
                                QObject::connect(properties, &DataImport_Widget::testResultReady,
                                                 view, &DataImportViewWidget::showTestResult);
                                QObject::connect(properties, &DataImport_Widget::testFailed,
                                                 view, &DataImportViewWidget::showTestError);
                                QObject::connect(properties, &DataImport_Widget::clearPreviewRequested,
                                                 view, &DataImportViewWidget::clearPreview);

                                // View (Center) -> Properties (Right) two-way parameter picking
                                QObject::connect(view, &DataImportViewWidget::suggestedParametersChanged,
                                                 properties, &DataImport_Widget::applySuggestedParameters);

                                // Sync initial active widget context (if any) into the Center view
                                if (auto * active = properties->currentGenericWidget()) {
                                    view->updateSourcePreview(active->currentPreviewContext());
                                }

                                // Register the state
                                reg->registerState(state);

                                return EditorRegistry::EditorInstance{
                                        .state = state,
                                        .view = view,
                                        .properties = properties};
                            }});
}

}// namespace DataImportWidgetModule
