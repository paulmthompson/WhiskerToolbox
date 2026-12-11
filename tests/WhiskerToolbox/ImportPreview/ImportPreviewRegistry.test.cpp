/**
 * @file ImportPreviewRegistry.test.cpp
 * @brief Unit tests for ImportPreviewRegistry, IImportPreviewPanel, and registerImportPreviewPanels().
 */

#include "ImportPreview/ImportPreviewRegistry.hpp"
#include "ImportPreview/IImportPreviewPanel.hpp"
#include "ImportPreview/ImportPreviewRegistration.hpp"

#include <QApplication>
#include <QObject>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

struct QtAppGuard {
    QtAppGuard() {
        if (QApplication::instance() == nullptr) {
            static int argc = 1;
            static char const * argv[] = {"ImportPreviewRegistry_test"};
            new QApplication(argc, const_cast<char **>(argv));
        }
    }
};

QtAppGuard const s_qt_guard;

class MockPreviewPanel : public ImportPreview::IImportPreviewPanel {
public:
    explicit MockPreviewPanel(std::string tag, QWidget * parent = nullptr)
        : IImportPreviewPanel(parent),
          _tag(std::move(tag)) {}

    void updatePreview(std::string const & filepath,
                       DM_DataType data_type,
                       std::string const & format,
                       ParameterSchema const & schema,
                       nlohmann::json const & format_options) override {
        last_filepath = filepath;
        last_data_type = data_type;
        last_format = format;
        last_schema = schema;
        last_options = format_options;
        ++update_count;
    }

    void clearPreview() override {
        last_filepath.clear();
        ++clear_count;
    }

    void triggerSuggestion(nlohmann::json const & patch) {
        emit suggestedParametersChanged(patch);
    }

    [[nodiscard]] std::string const & tag() const { return _tag; }

    std::string last_filepath;
    DM_DataType last_data_type = DM_DataType::Unknown;
    std::string last_format;
    ParameterSchema last_schema;
    nlohmann::json last_options;
    int update_count = 0;
    int clear_count = 0;

private:
    std::string _tag;
};

struct RegistryResetGuard {
    RegistryResetGuard() { ImportPreview::ImportPreviewRegistry::instance().clear(); }
    ~RegistryResetGuard() { ImportPreview::ImportPreviewRegistry::instance().clear(); }
};

}// namespace

TEST_CASE("ImportPreviewRegistry returns empty/null for unregistered formats",
          "[ImportPreview][Registry]") {
    RegistryResetGuard const guard;
    auto const & registry = ImportPreview::ImportPreviewRegistry::instance();

    CHECK_FALSE(registry.hasPreviewFor("csv"));
    CHECK_FALSE(registry.panelIdFor("csv").has_value());
    CHECK(registry.createPreviewFor("csv") == nullptr);
    CHECK(registry.registeredFormats().empty());
}

TEST_CASE("ImportPreviewRegistry supports multi-format aliases, instantiation, and signal emission",
          "[ImportPreview][Registry]") {
    RegistryResetGuard const guard;
    auto & registry = ImportPreview::ImportPreviewRegistry::instance();

    registry.registerPanel(
            "csv",
            {"csv", "dlc_csv", "csv_binary_state"},
            [](QWidget * parent) -> ImportPreview::IImportPreviewPanel * {
                return new MockPreviewPanel("csv_panel", parent);
            });

    CHECK(registry.hasPreviewFor("csv"));
    CHECK(registry.hasPreviewFor("dlc_csv"));
    CHECK(registry.hasPreviewFor("csv_binary_state"));
    CHECK_FALSE(registry.hasPreviewFor("hdf5"));

    CHECK(registry.panelIdFor("csv").value_or("") == "csv");
    CHECK(registry.panelIdFor("dlc_csv").value_or("") == "csv");
    CHECK(registry.panelIdFor("csv_binary_state").value_or("") == "csv");
    CHECK(registry.registeredFormats() == std::vector<std::string>{"csv", "csv_binary_state", "dlc_csv"});

    QWidget host;
    auto * raw_panel = registry.createPreviewFor("dlc_csv", &host);
    REQUIRE(raw_panel != nullptr);
    CHECK(raw_panel->parentWidget() == &host);

    auto * mock = dynamic_cast<MockPreviewPanel *>(raw_panel);
    REQUIRE(mock != nullptr);
    CHECK(mock->tag() == "csv_panel");

    ParameterSchema sample_schema;
    sample_schema.params_type_name = "TestCSVParams";
    mock->updatePreview("/tmp/test.csv", DM_DataType::Points, "dlc_csv", sample_schema, nlohmann::json{{"delimiter", ","}});
    CHECK(mock->update_count == 1);
    CHECK(mock->last_filepath == "/tmp/test.csv");
    CHECK(mock->last_data_type == DM_DataType::Points);
    CHECK(mock->last_format == "dlc_csv");
    CHECK(mock->last_schema.params_type_name == "TestCSVParams");
    CHECK(mock->last_options["delimiter"] == ",");

    nlohmann::json received_patch;
    QObject::connect(raw_panel, &ImportPreview::IImportPreviewPanel::suggestedParametersChanged,
                     &host, [&](nlohmann::json const & patch) { received_patch = patch; });
    mock->triggerSuggestion(nlohmann::json{{"frame_column", 0}, {"x_column", 1}});
    CHECK(received_patch == nlohmann::json{{"frame_column", 0}, {"x_column", 1}});

    mock->clearPreview();
    CHECK(mock->clear_count == 1);
    CHECK(mock->last_filepath.empty());
}

TEST_CASE("ImportPreviewRegistry re-registration replaces stale aliases and unregisterPanel isolates panels",
          "[ImportPreview][Registry]") {
    RegistryResetGuard const guard;
    auto & registry = ImportPreview::ImportPreviewRegistry::instance();

    registry.registerPanel(
            "csv",
            {"csv", "old_alias"},
            [](QWidget * parent) -> ImportPreview::IImportPreviewPanel * {
                return new MockPreviewPanel("v1", parent);
            });
    registry.registerPanel(
            "binary",
            {"binary", "uint16"},
            [](QWidget * parent) -> ImportPreview::IImportPreviewPanel * {
                return new MockPreviewPanel("bin", parent);
            });

    // Re-register "csv" without "old_alias"
    registry.registerPanel(
            "csv",
            {"csv", "dlc_csv"},
            [](QWidget * parent) -> ImportPreview::IImportPreviewPanel * {
                return new MockPreviewPanel("v2", parent);
            });

    CHECK_FALSE(registry.hasPreviewFor("old_alias"));
    CHECK(registry.hasPreviewFor("csv"));
    CHECK(registry.hasPreviewFor("dlc_csv"));

    auto panel = std::unique_ptr<ImportPreview::IImportPreviewPanel>(registry.createPreviewFor("csv"));
    REQUIRE(panel != nullptr);
    auto * mock = dynamic_cast<MockPreviewPanel *>(panel.get());
    REQUIRE(mock != nullptr);
    CHECK(mock->tag() == "v2");

    // Unregistering "csv" leaves "binary" intact
    registry.unregisterPanel("csv");
    CHECK_FALSE(registry.hasPreviewFor("csv"));
    CHECK_FALSE(registry.hasPreviewFor("dlc_csv"));
    CHECK(registry.hasPreviewFor("binary"));
    CHECK(registry.hasPreviewFor("uint16"));
}

TEST_CASE("registerImportPreviewPanels is idempotent", "[ImportPreview][Registration]") {
    RegistryResetGuard const guard;
    ImportPreview::registerImportPreviewPanels();
    auto const & registry = ImportPreview::ImportPreviewRegistry::instance();
    auto const after_first = registry.registeredFormats();

    // CSV, Binary, and NumPy rely directly on DataViews (no raw preview plugin)
    CHECK_FALSE(registry.hasPreviewFor("csv"));
    CHECK_FALSE(registry.hasPreviewFor("binary"));
    CHECK_FALSE(registry.hasPreviewFor("numpy"));

#ifdef ENABLE_HDF5
    CHECK(registry.hasPreviewFor("hdf5"));
    CHECK(registry.panelIdFor("hdf5").value_or("") == "hdf5");
    auto hdf5_panel = std::unique_ptr<ImportPreview::IImportPreviewPanel>(
            registry.createPreviewFor("hdf5"));
    CHECK(hdf5_panel != nullptr);
#else
    CHECK_FALSE(registry.hasPreviewFor("hdf5"));
#endif

    ImportPreview::registerImportPreviewPanels();
    auto const after_second = registry.registeredFormats();
    CHECK(after_first == after_second);
}
