/**
 * @file fuzz_auto_param_widget_json.cpp
 * @brief Fuzz tests for AutoParamWidget JSON serialization and deserialization.
 *
 * Tests the AutoParamWidget boundary generically using a single synthetic
 * "kitchen-sink" parameter struct covering every supported widget type
 * (QLineEdit, QComboBox, QListWidget multi-select, CSV vector<string>,
 * CSV vector<int>, CSV vector<double>, std::optional, and rfl::TaggedUnion):
 *   1. Always-valid JSON and typed deserialization from arbitrary widget text.
 *   2. Round-trip idempotence: toJson() -> fromJson() -> toJson() is invariant.
 *   3. Crash resistance on arbitrary garbage and type-mismatched JSON inputs.
 */

#include "fuzztest/fuzztest.h"
#include "gtest/gtest.h"

#include "AutoParamWidget/AutoParamWidget.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "ParameterSchema/FieldTypes.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QListWidget>

#include <nlohmann/json.hpp>
#include <rfl.hpp>
#include <rfl/json.hpp>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {

// ============================================================================
// Global Qt application setup (QApplication required for QWidget)
// ============================================================================

class QtWidgetsTestEnvironment : public ::testing::Environment {
public:
    void SetUp() override {
        if (!QApplication::instance()) {
            static int argc = 1;
            static char arg0[] = "fuzz_auto_param_widget";
            static char * argv[] = {arg0, nullptr};// NOLINT(misc-const-correctness)
            _app = std::make_unique<QApplication>(argc, argv);
        }
    }

    void TearDown() override {
        _app.reset();
    }

private:
    std::unique_ptr<QApplication> _app;
};

auto * const g_qt_widgets_env =
        ::testing::AddGlobalTestEnvironment(new QtWidgetsTestEnvironment());

// ============================================================================
// Kitchen-sink synthetic schema covering all AutoParamWidget field kinds
// ============================================================================

struct VariantTextMode {
    std::string pattern;
};

struct VariantComboMode {
    std::string separator = ",";
};

using FuzzVariant = rfl::TaggedUnion<"mode", VariantTextMode, VariantComboMode>;

struct NestedFuzzOptions {
    bool invert = false;
    std::string note;
    parameter_schema::BoundedInt<0, 15> precision{2};
};

struct KitchenSinkParams {
    std::string filepath;
    std::string delimiter = ",";
    std::vector<std::string> selected_items;
    std::vector<std::string> tags;
    std::vector<int> indices = {0, 1};
    std::vector<double> weights = {0.5, 1.5};
    std::optional<std::string> opt_note;
    int count = 10;
    double scale = 1.0;
    bool enabled = true;
    NestedFuzzOptions nested;
    FuzzVariant variant = VariantTextMode{};
};

ParameterSchema const & getKitchenSinkSchema() {
    static ParameterSchema const schema =
            parameter_schema::detail::extractParameterSchema<KitchenSinkParams>(
                    [](ParameterSchema & s) {
                        if (auto * f = s.field("delimiter")) {
                            f->dynamic_combo = true;
                            f->allowed_values = {",", "\t", "\n", "\r\n", "\"", "\\"};
                        }
                        if (auto * f = s.field("selected_items")) {
                            f->dynamic_combo = true;
                        }
                        if (auto * v = s.field("variant")) {
                            for (auto & alt: v->variant_alternatives) {
                                if (alt.tag == "VariantComboMode" && alt.schema) {
                                    if (auto * sep = alt.schema->field("separator")) {
                                        sep->dynamic_combo = true;
                                        sep->allowed_values = {",", "\t", "\r\n", "\\", "\""};
                                    }
                                }
                            }
                        }
                    });
    return schema;
}

void ExpectJsonEqual(std::string const & json1, std::string const & json2) {
    auto parsed1 = nlohmann::json::parse(json1, nullptr, false);
    auto parsed2 = nlohmann::json::parse(json2, nullptr, false);
    ASSERT_FALSE(parsed1.is_discarded()) << "First JSON invalid: " << json1;
    ASSERT_FALSE(parsed2.is_discarded()) << "Second JSON invalid: " << json2;
    EXPECT_EQ(parsed1, parsed2)
            << "JSON mismatch:\n  First:  " << json1 << "\n  Second: " << json2;
}

// ============================================================================
// 1. Arbitrary text in widgets -> toJson() is ALWAYS valid & idempotent
// ============================================================================

struct WidgetFuzzInput {
    std::string filepath_text;
    std::string delimiter_item;
    std::string list_item;
    std::string tags_csv;
    std::string indices_csv;
    std::string weights_csv;
    std::string variant_text;
    bool enable_optional = false;
    bool use_combo_variant = false;
};

void FuzzWidgetValuesToJsonValid(WidgetFuzzInput const & in) {
    AutoParamWidget widget;
    widget.setSchema(getKitchenSinkSchema());

    // Populate dynamic combo and multi-select list with arbitrary fuzzed items
    widget.updateAllowedValues("delimiter", {in.delimiter_item});
    widget.updateAllowedValues("selected_items", {in.list_item});
    widget.updateAllowedValues("separator", {in.delimiter_item});

    // Inject fuzzed strings directly into all QLineEdit controls
    auto edits = widget.findChildren<QLineEdit *>();
    // Known field order in KitchenSinkParams:
    // filepath, tags (csv), indices (csv), weights (csv), opt_note, nested.note, variant.pattern
    if (edits.size() >= 7) {
        edits[0]->setText(QString::fromStdString(in.filepath_text));
        edits[1]->setText(QString::fromStdString(in.tags_csv));
        edits[2]->setText(QString::fromStdString(in.indices_csv));
        edits[3]->setText(QString::fromStdString(in.weights_csv));
        edits[4]->setText(QString::fromStdString(in.filepath_text));
        edits[5]->setText(QString::fromStdString(in.variant_text));
        edits[6]->setText(QString::fromStdString(in.variant_text));
    }

    // Toggle optional checkbox gates if present
    auto checks = widget.findChildren<QCheckBox *>();
    if (!checks.isEmpty()) {
        checks[0]->setChecked(in.enable_optional);
    }

    // Optionally switch variant discriminator to VariantComboMode
    if (in.use_combo_variant) {
        for (auto * combo: widget.findChildren<QComboBox *>()) {
            int const idx = combo->findText(QStringLiteral("VariantComboMode"));
            if (idx >= 0) {
                combo->setCurrentIndex(idx);
                break;
            }
        }
    }

    // Invariant 1: toJson() MUST produce valid RFC 8259 JSON
    auto const json1 = widget.toJson();
    auto generic_parsed = rfl::json::read<rfl::Generic>(json1);
    ASSERT_TRUE(static_cast<bool>(generic_parsed))
            << "AutoParamWidget::toJson() produced invalid JSON: " << json1;

    // Invariant 2: toJson() MUST deserialize cleanly into the strongly-typed struct
    auto typed_parsed = rfl::json::read<KitchenSinkParams>(json1);
    ASSERT_TRUE(static_cast<bool>(typed_parsed))
            << "AutoParamWidget::toJson() failed typed deserialization: " << json1
            << "\nError: " << (typed_parsed.error() ? typed_parsed.error()->what() : "unknown");

    // Invariant 3: round-trip idempotence (fromJson(j1) -> toJson() == j1)
    ASSERT_TRUE(widget.fromJson(json1));
    auto const json2 = widget.toJson();
    ExpectJsonEqual(json1, json2);
}

FUZZ_TEST(AutoParamWidgetJsonFuzz, FuzzWidgetValuesToJsonValid)
        .WithSeeds({
                {WidgetFuzzInput{
                        .filepath_text = R"(C:\Users\alice\new_data\trial_1\file.csv)",
                        .delimiter_item = "\t",
                        .list_item = R"(ch_"0")",
                        .tags_csv = R"(C:\a, "b")",
                        .indices_csv = "1, bad, 3",
                        .weights_csv = "1.5, NaN, inf, 2.5",
                        .variant_text = R"(pat"ern\x)",
                        .enable_optional = true,
                        .use_combo_variant = false}},
                {WidgetFuzzInput{
                        .filepath_text = R"(\\server\share\dir\)",
                        .delimiter_item = "\r\n",
                        .list_item = "item\twith\ttab",
                        .tags_csv = "tag1, tag2",
                        .indices_csv = "0, 1",
                        .weights_csv = "0.5, 1.5",
                        .variant_text = R"(a","injected":true)",
                        .enable_optional = false,
                        .use_combo_variant = true}},
                {WidgetFuzzInput{
                        .filepath_text = "unicode: μm café 日本語",
                        .delimiter_item = "\"",
                        .list_item = R"(back\slash)",
                        .tags_csv = "",
                        .indices_csv = "not_a_number",
                        .weights_csv = "also_bad",
                        .variant_text = "\n\r\t\"\\",
                        .enable_optional = true,
                        .use_combo_variant = false}},
                // Regression seed: embedded NUL bytes in list_item, delimiter_item, and tags_csv
                {WidgetFuzzInput{
                        .filepath_text = "",
                        .delimiter_item = std::string("a\0b", 3),
                        .list_item = std::string("\006\000\000\006", 4),
                        .tags_csv = std::string("x, \000y, z\000w", 10),
                        .indices_csv = "0, 1",
                        .weights_csv = "0.5",
                        .variant_text = std::string("p\0q", 3),
                        .enable_optional = true,
                        .use_combo_variant = false}},
        });

// ============================================================================
// 2. Arbitrary garbage strings -> fromJson() never crashes, toJson() stays valid
// ============================================================================

void FuzzFromJsonGarbage(std::string const & raw_json) {
    AutoParamWidget widget;
    widget.setSchema(getKitchenSinkSchema());

    (void) widget.fromJson(raw_json);

    // Widget state must remain serializable to valid JSON
    auto const out_json = widget.toJson();
    auto typed = rfl::json::read<KitchenSinkParams>(out_json);
    ASSERT_TRUE(static_cast<bool>(typed))
            << "Post-garbage toJson() invalid: " << out_json;
}

FUZZ_TEST(AutoParamWidgetJsonFuzz, FuzzFromJsonGarbage)
        .WithSeeds({
                "",
                "{}",
                "null",
                "[]",
                R"({"filepath": 12345, "count": "not_an_int", "enabled": [1,2], "variant": null})",
                R"({"indices": ["bad", null, {}], "weights": "wrong", "selected_items": 42})",
                R"({"variant": {"mode": "NonExistent", "pattern": 999}})",
                R"({"filepath": "C:\\Users\\test\\file.csv", "delimiter": "\t"})",
        });

}// namespace
