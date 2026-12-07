/**
 * @file IORegistryAutoParamSmoke.test.cpp
 * @brief Registry-wide smoke test verifying every LoaderInfo and SaverInfo schema in LoaderRegistry.
 *
 * Ensures that across every registered format loader and saver:
 * 1. Zero path fields (filepath, file_path, filename, parent_dir, directory_path) appear in any schema.
 * 2. Every field (including nested sub-schemas) carries a non-empty tooltip.
 * 3. Every schema renders cleanly in AutoParamWidget and round-trips toJson() -> fromJson() -> toJson()
 *    and resetToDefaults() -> toJson() identically.
 */

#include "AutoParamWidget/AutoParamWidget.hpp"

#include "IO/core/LoaderRegistration.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "ParameterSchema/ParameterSchema.hpp"

#ifdef ENABLE_SPIKE2_SONPY
#include "IO/formats/Spike2/Spike2PythonFormatLoader_Schema.hpp"
#endif

#include <QApplication>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <string>
#include <string_view>

namespace {

struct QtAppGuard {
    QtAppGuard() {
        if (QApplication::instance() == nullptr) {
            static int argc = 1;
            static char const * argv[] = {"test_io_registry_autoparam_smoke"};
            // Intentionally leaked to avoid destruction-order issues with Catch2
            new QApplication(argc, const_cast<char **>(argv));
        }
    }
};

QtAppGuard const s_guard;

constexpr std::array<std::string_view, 6> kForbiddenFieldNames = {
        "filepath",
        "file_path",
        "filename",
        "parent_dir",
        "directory_path",
        "save_header",
};

void verifySchemaContractRecursive(ParameterSchema const & schema, std::string const & label) {
    for (auto const & forbidden: kForbiddenFieldNames) {
        INFO(label << " — checking absence of forbidden field: " << forbidden);
        CHECK(schema.field(std::string(forbidden)) == nullptr);
    }

    for (auto const & field: schema.fields) {
        INFO(label << " — checking field: " << field.name);
        CHECK_FALSE(field.tooltip.empty());

        if (field.nested_schema) {
            verifySchemaContractRecursive(*field.nested_schema, label + "." + field.name);
        }

        for (auto const & alt: field.variant_alternatives) {
            if (alt.schema) {
                verifySchemaContractRecursive(*alt.schema, label + "." + field.name + "[" + alt.tag + "]");
            }
        }
    }
}

void verifyAutoParamRoundTrip(ParameterSchema const & schema, std::string const & label) {
    INFO("AutoParamWidget smoke test for: " << label);

    AutoParamWidget widget;
    widget.setSchema(schema);

    auto const json1 = widget.toJson();
    auto const parsed1 = nlohmann::json::parse(json1, nullptr, false);
    REQUIRE_FALSE(parsed1.is_discarded());
    REQUIRE(parsed1.is_object());

    REQUIRE(widget.fromJson(json1));

    auto const json2 = widget.toJson();
    auto const parsed2 = nlohmann::json::parse(json2, nullptr, false);
    REQUIRE_FALSE(parsed2.is_discarded());
    CHECK(parsed1 == parsed2);

    widget.clear();
    widget.setSchema(schema);
    auto const json_reset = widget.toJson();
    auto const parsed_reset = nlohmann::json::parse(json_reset, nullptr, false);
    REQUIRE_FALSE(parsed_reset.is_discarded());
    CHECK(parsed1 == parsed_reset);
}

}// namespace

TEST_CASE("Every LoaderInfo and SaverInfo in LoaderRegistry is path-free and round-trips in AutoParamWidget",
          "[LoaderRegistry][AutoParamWidget][IO][Smoke]") {
    static bool const registered = []() {
        registerAllLoaders();
        return true;
    }();
    (void) registered;

    auto const & registry = LoaderRegistry::getInstance();

    auto const loaders = registry.getSupportedLoadFormats();
    auto const savers = registry.getSupportedSaveFormats();

    REQUIRE_FALSE(loaders.empty());
    REQUIRE_FALSE(savers.empty());

    SECTION("All registered LoaderInfo schemas") {
        for (auto const & info: loaders) {
            auto const label = "Loader[" + info.format + " / " + info.description + "]";
            INFO(label);

            if (info.is_directory) {
                CHECK(info.file_filter.empty());
            } else {
                CHECK_FALSE(info.file_filter.empty());
            }

            verifySchemaContractRecursive(info.schema, label);
            verifyAutoParamRoundTrip(info.schema, label);
        }
    }

    SECTION("All registered SaverInfo schemas") {
        for (auto const & info: savers) {
            auto const label = "Saver[" + info.format + " / " + info.description + "]";
            INFO(label);

            if (info.is_directory) {
                CHECK(info.file_filter.empty());
            } else {
                CHECK_FALSE(info.file_filter.empty());
            }

            verifySchemaContractRecursive(info.schema, label);
            verifyAutoParamRoundTrip(info.schema, label);
        }
    }

#ifdef ENABLE_SPIKE2_SONPY
    SECTION("Spike2SonPyLoadFormat schema (nested Spike2ProcessingOptions)") {
        auto const schema = getSpike2SonPyLoaderSchema();
        std::string const label = "Loader[spike2 / Spike2SonPyLoadFormat]";
        verifySchemaContractRecursive(schema, label);
        verifyAutoParamRoundTrip(schema, label);
    }
#endif
}
