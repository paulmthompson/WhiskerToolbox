/**
 * @file AutoParamWidget.test.cpp
 * @brief Tests for AutoParamWidget dynamic field support (Phase 0.2).
 *
 * Tests the dynamic_combo, include_none_sentinel, updateAllowedValues(),
 * and updateVariantAlternatives() extensions.
 */

#include "AutoParamWidget/AutoParamWidget.hpp"

#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "ParameterSchema/FieldTypes.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>

#include <rfl.hpp>
#include <rfl/json.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>

// ============================================================================
// QApplication guard — ensures a QApplication exists for widget construction
// ============================================================================

namespace {

struct QtAppGuard {
    QtAppGuard() {
        if (QApplication::instance() == nullptr) {
            static int argc = 1;
            static char const * argv[] = {"test"};
            // Intentionally leaked to avoid destruction-order issues with Catch2
            new QApplication(argc, const_cast<char **>(argv));
        }
    }
};

QtAppGuard const s_guard;

}// anonymous namespace

// ============================================================================
// Test parameter structs with dynamic_combo support
// ============================================================================

namespace test_dynamic {

/// A struct with a dynamic combo field (populated at runtime).
struct DynamicSourceParams {
    std::string source;
    int offset = 0;
};

/// A struct with a variant for testing updateVariantAlternatives.
struct OptionA {
    float alpha = 1.0f;
};

struct OptionB {
    int count = 5;
};

struct OptionC {
    bool flag = true;
};

using TestVariant = rfl::TaggedUnion<"kind", OptionA, OptionB, OptionC>;

struct VariantTestParams {
    TestVariant selection = OptionA{};
    std::string label;
};

/// A struct with a dynamic combo inside a variant alternative.
struct InnerDynamic {
    std::string data_key;
    int frame = 0;
};

struct InnerStatic {
    float weight = 0.5f;
};

using InnerVariant = rfl::TaggedUnion<"mode", InnerDynamic, InnerStatic>;

struct NestedDynamicParams {
    InnerVariant inner = InnerDynamic{};
};

}// namespace test_dynamic

// ============================================================================
// Schema factory helpers for test structs
// ============================================================================

namespace test_dynamic {

ParameterSchema getDynamicSourceSchema() {
    return parameter_schema::detail::extractParameterSchema<DynamicSourceParams>(
            [](ParameterSchema & schema) {
                auto & f = parameter_schema::detail::requireField(schema, "source");
                f.display_name = "Data Source";
                f.dynamic_combo = true;
                f.include_none_sentinel = true;
                f.tooltip = "Select a data source";
            });
}

ParameterSchema getVariantTestSchema() {
    return parameter_schema::detail::extractParameterSchema<VariantTestParams>(
            parameter_schema::detail::NoUIHints);
}

ParameterSchema getNestedDynamicSchema() {
    return parameter_schema::detail::extractParameterSchema<NestedDynamicParams>(
            [](ParameterSchema & schema) {
                auto & inner = parameter_schema::detail::requireField(schema, "inner");
                for (auto & alt: inner.variant_alternatives) {
                    if (alt.tag == "InnerDynamic" && alt.schema) {
                        auto & f = parameter_schema::detail::requireField(*alt.schema, "data_key");
                        f.dynamic_combo = true;
                        f.include_none_sentinel = true;
                    }
                }
            });
}

}// namespace test_dynamic

// ============================================================================
// Tests: dynamic_combo creates QComboBox instead of QLineEdit
// ============================================================================

TEST_CASE("dynamic_combo creates QComboBox for string field",
          "[auto_param_widget][dynamic_combo]") {
    auto schema = test_dynamic::getDynamicSourceSchema();

    auto * source_field = schema.field("source");
    REQUIRE(source_field != nullptr);
    CHECK(source_field->dynamic_combo);
    CHECK(source_field->include_none_sentinel);

    AutoParamWidget widget;
    widget.setSchema(schema);

    // Verify the source field is a QComboBox (via toJson)
    auto json = widget.toJson();
    // With "(None)" sentinel and empty → toJson maps "(None)" to ""
    CHECK(json.find("\"source\":\"\"") != std::string::npos);
}

TEST_CASE("dynamic_combo without sentinel creates empty combo",
          "[auto_param_widget][dynamic_combo]") {
    // Build a schema manually with dynamic_combo but no sentinel
    ParameterSchema schema;
    ParameterFieldDescriptor desc;
    desc.name = "key";
    desc.type_name = "std::string";
    desc.display_name = "Key";
    desc.dynamic_combo = true;
    desc.include_none_sentinel = false;
    desc.default_value_json = "\"\"";
    schema.fields.push_back(std::move(desc));

    AutoParamWidget widget;
    widget.setSchema(schema);

    auto json = widget.toJson();
    // Empty combo with no items — current text is empty
    CHECK(json.find("\"key\":\"\"") != std::string::npos);
}

// ============================================================================
// Tests: include_none_sentinel prepends "(None)" and maps to empty in JSON
// ============================================================================

TEST_CASE("include_none_sentinel maps (None) to empty string in toJson",
          "[auto_param_widget][sentinel]") {
    auto schema = test_dynamic::getDynamicSourceSchema();

    AutoParamWidget widget;
    widget.setSchema(schema);

    // Default: (None) selected → toJson should produce empty source
    auto json = widget.toJson();
    CHECK(json.find("\"source\":\"\"") != std::string::npos);
}

TEST_CASE("fromJson with empty string selects (None) sentinel",
          "[auto_param_widget][sentinel]") {
    auto schema = test_dynamic::getDynamicSourceSchema();

    AutoParamWidget widget;
    widget.setSchema(schema);

    // Populate some values first
    widget.updateAllowedValues("source", {"key1", "key2"});

    // Load JSON with empty source → should select "(None)"
    widget.fromJson(R"({"source":"","offset":3})");

    auto json = widget.toJson();
    CHECK(json.find("\"source\":\"\"") != std::string::npos);
    CHECK(json.find("\"offset\":3") != std::string::npos);
}

// ============================================================================
// Tests: updateAllowedValues
// ============================================================================

TEST_CASE("updateAllowedValues populates combo items",
          "[auto_param_widget][update_allowed]") {
    auto schema = test_dynamic::getDynamicSourceSchema();

    AutoParamWidget widget;
    widget.setSchema(schema);

    widget.updateAllowedValues("source", {"alpha", "beta", "gamma"});

    auto json = widget.toJson();
    // "(None)" is selected by default since previous was "(None)"
    CHECK(json.find("\"source\":\"\"") != std::string::npos);
}

TEST_CASE("updateAllowedValues preserves existing selection",
          "[auto_param_widget][update_allowed]") {
    auto schema = test_dynamic::getDynamicSourceSchema();

    AutoParamWidget widget;
    widget.setSchema(schema);

    // Set initial values and select "beta"
    widget.updateAllowedValues("source", {"alpha", "beta", "gamma"});
    widget.fromJson(R"({"source":"beta","offset":0})");

    // Re-populate with a superset — "beta" should still be selected
    widget.updateAllowedValues("source", {"alpha", "beta", "gamma", "delta"});

    auto json = widget.toJson();
    CHECK(json.find("\"source\":\"beta\"") != std::string::npos);
}

TEST_CASE("updateAllowedValues switches to first when previous removed",
          "[auto_param_widget][update_allowed]") {
    auto schema = test_dynamic::getDynamicSourceSchema();

    AutoParamWidget widget;
    widget.setSchema(schema);

    // Select "beta"
    widget.updateAllowedValues("source", {"alpha", "beta"});
    widget.fromJson(R"({"source":"beta","offset":0})");

    // Remove "beta" from allowed values
    widget.updateAllowedValues("source", {"alpha", "gamma"});

    auto json = widget.toJson();
    // Should fall back to "(None)" (index 0 with sentinel)
    CHECK(json.find("\"source\":\"\"") != std::string::npos);
}

TEST_CASE("updateAllowedValues is no-op for non-combo field",
          "[auto_param_widget][update_allowed]") {
    auto schema = test_dynamic::getDynamicSourceSchema();

    AutoParamWidget widget;
    widget.setSchema(schema);

    // "offset" is an int field — updateAllowedValues should be a no-op
    widget.updateAllowedValues("offset", {"1", "2", "3"});

    auto json = widget.toJson();
    CHECK(json.find("\"offset\":0") != std::string::npos);
}

// ============================================================================
// Tests: updateVariantAlternatives
// ============================================================================

TEST_CASE("updateVariantAlternatives filters visible alternatives",
          "[auto_param_widget][update_variant]") {
    auto schema = test_dynamic::getVariantTestSchema();

    AutoParamWidget widget;
    widget.setSchema(schema);

    // Initially all three alternatives should be available
    auto json_before = widget.toJson();
    CHECK(json_before.find("\"kind\":\"OptionA\"") != std::string::npos);

    // Restrict to OptionA and OptionC only
    widget.updateVariantAlternatives("selection", {"OptionA", "OptionC"});

    // Should still have OptionA selected (it was the current one and is allowed)
    auto json_after = widget.toJson();
    CHECK(json_after.find("\"kind\":\"OptionA\"") != std::string::npos);
}

TEST_CASE("updateVariantAlternatives switches selection when current is filtered out",
          "[auto_param_widget][update_variant]") {
    auto schema = test_dynamic::getVariantTestSchema();

    AutoParamWidget widget;
    widget.setSchema(schema);

    // Select OptionB
    widget.fromJson(R"({"selection":{"kind":"OptionB","count":10},"label":""})");

    // Restrict to OptionA only — OptionB should be filtered out
    widget.updateVariantAlternatives("selection", {"OptionA"});

    auto json = widget.toJson();
    CHECK(json.find("\"kind\":\"OptionA\"") != std::string::npos);
}

TEST_CASE("updateVariantAlternatives restores full set",
          "[auto_param_widget][update_variant]") {
    auto schema = test_dynamic::getVariantTestSchema();

    AutoParamWidget widget;
    widget.setSchema(schema);

    // Restrict to one
    widget.updateVariantAlternatives("selection", {"OptionB"});
    auto json1 = widget.toJson();
    CHECK(json1.find("\"kind\":\"OptionB\"") != std::string::npos);

    // Restore all
    widget.updateVariantAlternatives("selection", {"OptionA", "OptionB", "OptionC"});

    // Should still be on OptionB since it's still allowed
    auto json2 = widget.toJson();
    CHECK(json2.find("\"kind\":\"OptionB\"") != std::string::npos);
}

// ============================================================================
// Tests: updateAllowedValues inside variant sub-rows
// ============================================================================

TEST_CASE("updateAllowedValues works for variant sub-row fields",
          "[auto_param_widget][update_allowed][variant]") {
    auto schema = test_dynamic::getNestedDynamicSchema();

    AutoParamWidget widget;
    widget.setSchema(schema);

    // InnerDynamic has data_key marked as dynamic_combo
    widget.updateAllowedValues("data_key", {"video1", "video2"});

    // The inner variant should be InnerDynamic by default
    auto json = widget.toJson();
    // data_key should be "(None)" → "" since that's the sentinel default
    CHECK(json.find("\"data_key\":\"\"") != std::string::npos);
}

// ============================================================================
// Tests: JSON round-trip with dynamic combo
// ============================================================================

TEST_CASE("JSON round-trip preserves dynamic combo selection",
          "[auto_param_widget][roundtrip]") {
    auto schema = test_dynamic::getDynamicSourceSchema();

    AutoParamWidget widget;
    widget.setSchema(schema);

    // Populate and select a value
    widget.updateAllowedValues("source", {"key1", "key2", "key3"});
    widget.fromJson(R"({"source":"key2","offset":5})");

    auto json = widget.toJson();
    CHECK(json.find("\"source\":\"key2\"") != std::string::npos);
    CHECK(json.find("\"offset\":5") != std::string::npos);

    // Round-trip: read back
    AutoParamWidget widget2;
    widget2.setSchema(schema);
    widget2.updateAllowedValues("source", {"key1", "key2", "key3"});
    widget2.fromJson(json);

    auto json2 = widget2.toJson();
    CHECK(json == json2);
}

// ============================================================================
// Tests: ParameterFieldDescriptor flags
// ============================================================================

TEST_CASE("ParameterFieldDescriptor dynamic_combo defaults to false",
          "[parameter_schema][dynamic_combo]") {
    ParameterFieldDescriptor const desc;
    CHECK_FALSE(desc.dynamic_combo);
    CHECK_FALSE(desc.include_none_sentinel);
}

TEST_CASE("extractParameterSchema with explicit annotator sets dynamic_combo",
          "[parameter_schema][dynamic_combo]") {
    auto schema = test_dynamic::getDynamicSourceSchema();

    auto * source = schema.field("source");
    REQUIRE(source != nullptr);
    CHECK(source->dynamic_combo);
    CHECK(source->include_none_sentinel);
    CHECK(source->tooltip == "Select a data source");
    CHECK(source->display_name == "Data Source");

    auto * offset = schema.field("offset");
    REQUIRE(offset != nullptr);
    CHECK_FALSE(offset->dynamic_combo);
    CHECK_FALSE(offset->include_none_sentinel);
}

// ============================================================================
// Test parameter structs with std::vector fields
// ============================================================================

namespace test_vector {

/// A struct with vector<string> for multi-select (dynamic combo).
struct MultiChannelParams {
    std::vector<std::string> channel_keys;
    int sample_rate = 30000;
};

/// A struct with vector<int> for CSV input.
struct ColumnSelectionParams {
    std::vector<int> column_indices = {0, 1, 2};
    std::string output_prefix = "col";
};

/// A struct with vector<float> for CSV input.
struct ThresholdsParams {
    std::vector<float> thresholds = {0.5f, 1.0f};
};

/// A struct with free-form vector<string> (no dynamic_combo).
struct TagListParams {
    std::vector<std::string> tags;
};

}// namespace test_vector

namespace test_vector {

ParameterSchema getMultiChannelSchema() {
    return parameter_schema::detail::extractParameterSchema<MultiChannelParams>(
            [](ParameterSchema & schema) {
                auto & f = parameter_schema::detail::requireField(schema, "channel_keys");
                f.display_name = "Channels";
                f.dynamic_combo = true;
                f.tooltip = "Select channels to include";
            });
}

}// namespace test_vector

// ============================================================================
// Tests: ParameterSchema vector detection
// ============================================================================

TEST_CASE("extractParameterSchema detects vector<string> field",
          "[parameter_schema][vector]") {
    auto schema = test_vector::getMultiChannelSchema();

    auto * channels = schema.field("channel_keys");
    REQUIRE(channels != nullptr);
    CHECK(channels->is_vector);
    CHECK(channels->vector_element_type == "std::string");
    CHECK(channels->type_name == "vector<std::string>");
    CHECK(channels->dynamic_combo);

    auto * sr = schema.field("sample_rate");
    REQUIRE(sr != nullptr);
    CHECK_FALSE(sr->is_vector);
}

TEST_CASE("extractParameterSchema detects vector<int> field",
          "[parameter_schema][vector]") {
    auto schema = parameter_schema::detail::extractParameterSchema<
            test_vector::ColumnSelectionParams>(parameter_schema::detail::NoUIHints);

    auto * cols = schema.field("column_indices");
    REQUIRE(cols != nullptr);
    CHECK(cols->is_vector);
    CHECK(cols->vector_element_type == "int");
    CHECK(cols->type_name == "vector<int>");
    CHECK_FALSE(cols->dynamic_combo);

    // Check default value is a JSON array
    REQUIRE(cols->default_value_json.has_value());
    CHECK(cols->default_value_json.value().find("[") != std::string::npos);
}

TEST_CASE("extractParameterSchema detects vector<float> field",
          "[parameter_schema][vector]") {
    auto schema = parameter_schema::detail::extractParameterSchema<
            test_vector::ThresholdsParams>(parameter_schema::detail::NoUIHints);

    auto * th = schema.field("thresholds");
    REQUIRE(th != nullptr);
    CHECK(th->is_vector);
    CHECK(th->vector_element_type == "float");
    CHECK(th->type_name == "vector<float>");
}

// ============================================================================
// Tests: AutoParamWidget multi-select list for vector<string> + dynamic_combo
// ============================================================================

TEST_CASE("vector<string> + dynamic_combo creates multi-select list",
          "[auto_param_widget][vector]") {
    auto schema = test_vector::getMultiChannelSchema();

    AutoParamWidget widget;
    widget.setSchema(schema);

    // Populate with channel keys
    widget.updateAllowedValues("channel_keys", {"ch1", "ch2", "ch3"});

    // Default: all checked → toJson should produce array with all items
    auto json = widget.toJson();
    CHECK(json.find("\"channel_keys\":[") != std::string::npos);
    CHECK(json.find("\"ch1\"") != std::string::npos);
    CHECK(json.find("\"ch2\"") != std::string::npos);
    CHECK(json.find("\"ch3\"") != std::string::npos);
}

TEST_CASE("vector<string> multi-select preserves checked state on update",
          "[auto_param_widget][vector]") {
    auto schema = test_vector::getMultiChannelSchema();

    AutoParamWidget widget;
    widget.setSchema(schema);

    // Populate
    widget.updateAllowedValues("channel_keys", {"ch1", "ch2", "ch3"});

    // Uncheck ch2 via fromJson
    widget.fromJson(R"({"channel_keys":["ch1","ch3"],"sample_rate":30000})");

    // Update with superset — ch1 and ch3 should remain checked, ch2 unchecked, ch4 unchecked
    widget.updateAllowedValues("channel_keys", {"ch1", "ch2", "ch3", "ch4"});

    auto json = widget.toJson();
    CHECK(json.find("\"ch1\"") != std::string::npos);
    CHECK(json.find("\"ch3\"") != std::string::npos);
    // ch2 was unchecked, ch4 is new (not previously checked)
    CHECK(json.find("\"ch2\"") == std::string::npos);
    CHECK(json.find("\"ch4\"") == std::string::npos);
}

// ============================================================================
// Tests: AutoParamWidget CSV input for vector<int>
// ============================================================================

TEST_CASE("vector<int> creates CSV line edit with default values",
          "[auto_param_widget][vector]") {
    auto schema = parameter_schema::detail::extractParameterSchema<
            test_vector::ColumnSelectionParams>(parameter_schema::detail::NoUIHints);

    AutoParamWidget widget;
    widget.setSchema(schema);

    auto json = widget.toJson();
    // Default is [0,1,2]
    CHECK(json.find("\"column_indices\":[") != std::string::npos);
    CHECK(json.find('0') != std::string::npos);
    CHECK(json.find('1') != std::string::npos);
    CHECK(json.find('2') != std::string::npos);
}

TEST_CASE("vector<int> fromJson populates CSV input",
          "[auto_param_widget][vector]") {
    auto schema = parameter_schema::detail::extractParameterSchema<
            test_vector::ColumnSelectionParams>(parameter_schema::detail::NoUIHints);

    AutoParamWidget widget;
    widget.setSchema(schema);

    widget.fromJson(R"({"column_indices":[5,10,15],"output_prefix":"test"})");

    auto json = widget.toJson();
    CHECK(json.find("\"column_indices\":[5,10,15]") != std::string::npos);
    CHECK(json.find("\"output_prefix\":\"test\"") != std::string::npos);
}

// ============================================================================
// Tests: AutoParamWidget free-form vector<string> (no dynamic_combo)
// ============================================================================

TEST_CASE("vector<string> without dynamic_combo creates CSV line edit",
          "[auto_param_widget][vector]") {
    auto schema = parameter_schema::detail::extractParameterSchema<
            test_vector::TagListParams>(parameter_schema::detail::NoUIHints);

    AutoParamWidget widget;
    widget.setSchema(schema);

    // Empty default
    auto json = widget.toJson();
    CHECK(json.find("\"tags\":[]") != std::string::npos);

    // Set via fromJson
    widget.fromJson(R"({"tags":["alpha","beta"]})");

    auto json2 = widget.toJson();
    CHECK(json2.find("\"tags\":[\"alpha\",\"beta\"]") != std::string::npos);
}

// ============================================================================
// Tests: JSON escaping and valid serialization across all widget types
// ============================================================================

namespace test_json_escaping {

struct VariantTextMode {
    std::string pattern;
};

struct VariantDelimMode {
    std::string separator = ",";
};

using EscapingVariant = rfl::TaggedUnion<"mode", VariantTextMode, VariantDelimMode>;

struct KitchenSinkParams {
    std::string filepath;
    std::string delimiter = ",";
    std::string line_delim = "\n";
    std::vector<std::string> selected_items;
    std::vector<std::string> tags;
    std::vector<int> indices = {0, 1};
    std::vector<double> weights = {0.5, 1.5};
    std::optional<std::string> opt_note;
    EscapingVariant variant = VariantTextMode{};
};

ParameterSchema getKitchenSinkSchema() {
    auto schema = parameter_schema::detail::extractParameterSchema<KitchenSinkParams>(
            [](ParameterSchema & s) {
                if (auto * f = s.field("delimiter")) {
                    f->allowed_values = {",", "\t", " ", ";", "\"", "\\"};
                }
                if (auto * f = s.field("line_delim")) {
                    f->allowed_values = {"\n", "\r\n", "\r"};
                }
                if (auto * f = s.field("selected_items")) {
                    f->dynamic_combo = true;
                }
                if (auto * v = s.field("variant")) {
                    for (auto & alt: v->variant_alternatives) {
                        if (alt.tag == "VariantDelimMode" && alt.schema) {
                            if (auto * sep = alt.schema->field("separator")) {
                                sep->allowed_values = {",", "\t", "\r\n", "\\", "\""};
                            }
                        }
                    }
                }
            });
    return schema;
}

}// namespace test_json_escaping

TEST_CASE("AutoParamWidget escapes Windows paths, quotes, and Unicode in QLineEdit",
          "[auto_param_widget][json_escaping]") {
    auto const schema = test_json_escaping::getKitchenSinkSchema();

    std::vector<std::string> const hostile_strings = {
            R"(C:\Users\alice\new_data\trial_1\file.csv)",
            R"(C:\trailing\backslash\)",
            R"(\\server\share\dir\file.csv)",
            R"(value with "quotes" inside)",
            R"(inject","fake_field":true,"x":")",
            "tab\there and\nnewline and\r\ncrlf",
            "unicode: μm café 日本語",
            R"({ "nested": [1, 2, 3] })",
    };

    for (auto const & raw: hostile_strings) {
        CAPTURE(raw);
        AutoParamWidget widget;
        widget.setSchema(schema);

        test_json_escaping::KitchenSinkParams input;
        input.filepath = raw;
        input.opt_note = raw;
        input.variant = test_json_escaping::VariantTextMode{.pattern = raw};

        auto const seed_json = rfl::json::write(input);
        REQUIRE(widget.fromJson(seed_json));

        auto const out_json = widget.toJson();
        CAPTURE(out_json);

        auto parsed = rfl::json::read<test_json_escaping::KitchenSinkParams>(out_json);
        REQUIRE(static_cast<bool>(parsed));
        CHECK(parsed.value().filepath == raw);
        REQUIRE(parsed.value().opt_note.has_value());
        CHECK(parsed.value().opt_note.value_or("") == raw);

        auto const * text_mode = rfl::get_if<test_json_escaping::VariantTextMode>(
                &parsed.value().variant.variant());
        REQUIRE(text_mode != nullptr);
        CHECK(text_mode->pattern == raw);
    }
}

TEST_CASE("AutoParamWidget escapes control characters and quotes in QComboBox",
          "[auto_param_widget][json_escaping]") {
    auto const schema = test_json_escaping::getKitchenSinkSchema();

    struct Case {
        std::string delimiter;
        std::string line_delim;
        std::string variant_sep;
    };

    std::vector<Case> const cases = {
            {"\t", "\n", "\t"},
            {" ", "\r\n", "\r\n"},
            {"\"", "\r", "\""},
            {"\\", "\n", "\\"},
    };

    for (auto const & c: cases) {
        CAPTURE(c.delimiter, c.line_delim, c.variant_sep);
        AutoParamWidget widget;
        widget.setSchema(schema);

        test_json_escaping::KitchenSinkParams input;
        input.delimiter = c.delimiter;
        input.line_delim = c.line_delim;
        input.variant = test_json_escaping::VariantDelimMode{.separator = c.variant_sep};

        REQUIRE(widget.fromJson(rfl::json::write(input)));

        auto const out_json = widget.toJson();
        CAPTURE(out_json);

        auto parsed = rfl::json::read<test_json_escaping::KitchenSinkParams>(out_json);
        REQUIRE(static_cast<bool>(parsed));
        CHECK(parsed.value().delimiter == c.delimiter);
        CHECK(parsed.value().line_delim == c.line_delim);

        auto const * delim_mode = rfl::get_if<test_json_escaping::VariantDelimMode>(
                &parsed.value().variant.variant());
        REQUIRE(delim_mode != nullptr);
        CHECK(delim_mode->separator == c.variant_sep);
    }
}

TEST_CASE("AutoParamWidget escapes special characters in multi-select and CSV vector<string>",
          "[auto_param_widget][json_escaping]") {
    auto const schema = test_json_escaping::getKitchenSinkSchema();

    AutoParamWidget widget;
    widget.setSchema(schema);

    std::vector<std::string> const items = {
            R"(C:\dir\ch_0)",
            R"(ch_"quoted")",
            "ch\twith\ttab",
    };
    widget.updateAllowedValues("selected_items", items);

    test_json_escaping::KitchenSinkParams input;
    input.selected_items = items;
    input.tags = {R"(C:\path\a)", R"(tag"with"quotes)"};
    REQUIRE(widget.fromJson(rfl::json::write(input)));

    auto const out_json = widget.toJson();
    CAPTURE(out_json);

    auto parsed = rfl::json::read<test_json_escaping::KitchenSinkParams>(out_json);
    REQUIRE(static_cast<bool>(parsed));
    CHECK(parsed.value().selected_items == items);
    CHECK(parsed.value().tags == input.tags);
}

TEST_CASE("AutoParamWidget produces valid JSON when numeric CSV vector contains malformed tokens",
          "[auto_param_widget][json_escaping]") {
    auto const schema = test_json_escaping::getKitchenSinkSchema();

    AutoParamWidget widget;
    widget.setSchema(schema);

    // Find the CSV QLineEdits for indices (initially "0, 1") and weights (initially "0.5, 1.5")
    auto const edits = widget.findChildren<QLineEdit *>();
    QLineEdit * indices_edit = nullptr;
    QLineEdit * weights_edit = nullptr;
    for (auto * edit: edits) {
        if (edit->text() == QStringLiteral("0, 1")) {
            indices_edit = edit;
        } else if (edit->text().contains(QStringLiteral("0.5"))) {
            weights_edit = edit;
        }
    }
    REQUIRE(indices_edit != nullptr);
    REQUIRE(weights_edit != nullptr);

    indices_edit->setText(QStringLiteral("1, not_an_int, 3, \"bad\""));
    weights_edit->setText(QStringLiteral("1.25, oops, NaN, inf, 2.5"));

    auto const out_json = widget.toJson();
    CAPTURE(out_json);

    auto parsed = rfl::json::read<test_json_escaping::KitchenSinkParams>(out_json);
    REQUIRE(static_cast<bool>(parsed));
    CHECK(parsed.value().indices == std::vector<int>{1, 3});
    CHECK(parsed.value().weights == std::vector<double>{1.25, 2.5});
}

// ============================================================================
// Tests: Top-level is_hidden field support
// ============================================================================

namespace test_hidden {

struct ModeAlpha {
    int a = 1;
};

struct ModeBeta {
    double b = 2.5;
};

using HiddenVariant = rfl::TaggedUnion<"kind", ModeAlpha, ModeBeta>;

struct HiddenFieldsParams {
    std::string visible_name = "default_visible";
    std::string hidden_path = "/default/path.csv";
    int hidden_count = 42;
    std::optional<std::string> hidden_opt;
    std::vector<int> hidden_vec = {7, 8};
    HiddenVariant hidden_variant = ModeAlpha{};
    bool hidden_advanced = true;
};

ParameterSchema getHiddenFieldsSchema() {
    return parameter_schema::detail::extractParameterSchema<HiddenFieldsParams>(
            [](ParameterSchema & s) {
                if (auto * f = s.field("hidden_path")) {
                    f->path_field_kind = PathFieldKind::FilePath;
                    f->is_hidden = true;
                }
                if (auto * f = s.field("hidden_count")) {
                    f->is_hidden = true;
                }
                if (auto * f = s.field("hidden_opt")) {
                    f->is_hidden = true;
                }
                if (auto * f = s.field("hidden_vec")) {
                    f->is_hidden = true;
                }
                if (auto * f = s.field("hidden_variant")) {
                    f->is_hidden = true;
                }
                if (auto * f = s.field("hidden_advanced")) {
                    f->is_advanced = true;
                    f->is_hidden = true;
                }
            });
}

}// namespace test_hidden

TEST_CASE("AutoParamWidget omits top-level is_hidden fields from layout but preserves JSON round-trip",
          "[auto_param_widget][is_hidden]") {
    auto const schema = test_hidden::getHiddenFieldsSchema();

    AutoParamWidget widget;
    widget.setSchema(schema);

    // Only the single visible field ("visible_name") should be in the top-level QFormLayout
    auto const form_layouts = widget.findChildren<QFormLayout *>();
    REQUIRE(!form_layouts.isEmpty());
    CHECK(form_layouts[0]->rowCount() == 1);

    // None of the hidden fields should have labels created in the widget
    auto const labels = widget.findChildren<QLabel *>();
    QStringList label_texts;
    for (auto const * lbl: labels) {
        if (!lbl->isHidden()) {
            label_texts.append(lbl->text());
        }
    }
    CHECK(label_texts.contains(QStringLiteral("Visible Name")));
    CHECK_FALSE(label_texts.contains(QStringLiteral("Hidden Path")));
    CHECK_FALSE(label_texts.contains(QStringLiteral("Hidden Count")));
    CHECK_FALSE(label_texts.contains(QStringLiteral("Hidden Opt")));
    CHECK_FALSE(label_texts.contains(QStringLiteral("Hidden Vec")));
    CHECK_FALSE(label_texts.contains(QStringLiteral("Hidden Variant")));
    CHECK_FALSE(label_texts.contains(QStringLiteral("Hidden Advanced")));

    // Hidden path field must not create a Browse button
    CHECK(widget.findChildren<QPushButton *>().isEmpty());

    // Since the only advanced field is hidden, the Advanced group box must stay hidden
    auto const groups = widget.findChildren<QGroupBox *>();
    REQUIRE(groups.size() == 1);
    CHECK(groups[0]->isHidden());

    // Default serialization must still contain all non-optional hidden fields
    auto const default_json = widget.toJson();
    CAPTURE(default_json);
    auto parsed_default = rfl::json::read<test_hidden::HiddenFieldsParams>(default_json);
    REQUIRE(static_cast<bool>(parsed_default));
    CHECK(parsed_default.value().visible_name == "default_visible");
    CHECK(parsed_default.value().hidden_path == "/default/path.csv");
    CHECK(parsed_default.value().hidden_count == 42);
    CHECK_FALSE(parsed_default.value().hidden_opt.has_value());
    CHECK(parsed_default.value().hidden_vec == std::vector<int>{7, 8});
    CHECK(parsed_default.value().hidden_advanced == true);
    auto const * default_alpha =
            rfl::get_if<test_hidden::ModeAlpha>(&parsed_default.value().hidden_variant.variant());
    REQUIRE(default_alpha != nullptr);
    CHECK(default_alpha->a == 1);

    // fromJson() must update hidden fields and round-trip them through toJson()
    test_hidden::HiddenFieldsParams updated;
    updated.visible_name = "edited";
    updated.hidden_path = R"(C:\data\custom.csv)";
    updated.hidden_count = 99;
    updated.hidden_opt = "secret_note";
    updated.hidden_vec = {10, 20, 30};
    updated.hidden_variant = test_hidden::ModeBeta{.b = 3.25};
    updated.hidden_advanced = false;

    REQUIRE(widget.fromJson(rfl::json::write(updated)));

    auto const roundtrip_json = widget.toJson();
    CAPTURE(roundtrip_json);
    auto parsed_rt = rfl::json::read<test_hidden::HiddenFieldsParams>(roundtrip_json);
    REQUIRE(static_cast<bool>(parsed_rt));
    CHECK(parsed_rt.value().visible_name == "edited");
    CHECK(parsed_rt.value().hidden_path == R"(C:\data\custom.csv)");
    CHECK(parsed_rt.value().hidden_count == 99);
    REQUIRE(parsed_rt.value().hidden_opt.has_value());
    CHECK(parsed_rt.value().hidden_opt.value_or("") == "secret_note");
    CHECK(parsed_rt.value().hidden_vec == std::vector<int>{10, 20, 30});
    CHECK(parsed_rt.value().hidden_advanced == false);
    auto const * rt_beta =
            rfl::get_if<test_hidden::ModeBeta>(&parsed_rt.value().hidden_variant.variant());
    REQUIRE(rt_beta != nullptr);
    CHECK(rt_beta->b == 3.25);

    // Clearing / replacing schema must destroy hidden widgets (no leaks or stale children)
    widget.clear();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    CHECK(widget.findChildren<QLineEdit *>().isEmpty());
    CHECK(widget.findChildren<QCheckBox *>().isEmpty());
}

// ============================================================================
// Tests: allowed_value_labels (display label vs. serialized raw value)
// ============================================================================

namespace test_labels {

struct DelimVariantOpt {
    std::string sep = "\t";
};

using LabelVariant = rfl::TaggedUnion<"kind", DelimVariantOpt>;

struct DelimParams {
    std::string delimiter = "\t";
    std::string line_delim = "\n";
    std::string partial = "b";
    std::string nullable;
    LabelVariant variant = DelimVariantOpt{};
};

ParameterSchema getDelimSchema() {
    return parameter_schema::detail::extractParameterSchema<DelimParams>([](ParameterSchema & s) {
        if (auto * f = s.field("delimiter")) {
            f->allowed_values = {",", "\t", " "};
            f->allowed_value_labels = {"Comma (,)", "Tab (\\t)", "Space"};
        }
        if (auto * f = s.field("line_delim")) {
            f->allowed_values = {"\n", "\r\n", "\r"};
            f->allowed_value_labels = {"LF (\\n)", "CRLF (\\r\\n)", "CR (\\r)"};
        }
        if (auto * f = s.field("partial")) {
            f->allowed_values = {"a", "b", "c"};
            // Fewer labels than values, with an empty entry to verify fallback
            f->allowed_value_labels = {"Alpha", ""};
        }
        if (auto * f = s.field("nullable")) {
            f->include_none_sentinel = true;
            f->allowed_values = {"\t", " "};
            f->allowed_value_labels = {"Tab (\\t)", "Space"};
        }
        if (auto * v = s.field("variant")) {
            for (auto & alt: v->variant_alternatives) {
                if (alt.tag == "DelimVariantOpt" && alt.schema) {
                    if (auto * sep = alt.schema->field("sep")) {
                        sep->allowed_values = {",", "\t", "\r\n"};
                        sep->allowed_value_labels = {"Comma (,)", "Tab (\\t)", "CRLF (\\r\\n)"};
                    }
                }
            }
        }
    });
}

}// namespace test_labels

TEST_CASE("AutoParamWidget displays allowed_value_labels while serializing raw allowed_values",
          "[auto_param_widget][allowed_value_labels]") {
    auto const schema = test_labels::getDelimSchema();

    AutoParamWidget widget;
    widget.setSchema(schema);

    // Locate combo boxes by their display labels
    auto const combos = widget.findChildren<QComboBox *>();
    QComboBox * delim_combo = nullptr;
    QComboBox * line_combo = nullptr;
    QComboBox * partial_combo = nullptr;
    QComboBox * nullable_combo = nullptr;
    QComboBox * variant_sep_combo = nullptr;

    for (auto * c: combos) {
        if (c->findText(QStringLiteral("Comma (,)")) >= 0 &&
            c->findText(QStringLiteral("Space")) >= 0) {
            delim_combo = c;
        } else if (c->findText(QStringLiteral("LF (\\n)")) >= 0) {
            line_combo = c;
        } else if (c->findText(QStringLiteral("Alpha")) >= 0) {
            partial_combo = c;
        } else if (c->findText(QStringLiteral("(None)")) >= 0) {
            nullable_combo = c;
        } else if (c->findText(QStringLiteral("Comma (,)")) >= 0 &&
                   c->findText(QStringLiteral("CRLF (\\r\\n)")) >= 0) {
            variant_sep_combo = c;
        }
    }

    REQUIRE(delim_combo != nullptr);
    REQUIRE(line_combo != nullptr);
    REQUIRE(partial_combo != nullptr);
    REQUIRE(nullable_combo != nullptr);
    REQUIRE(variant_sep_combo != nullptr);

    // Defaults should select the right human-readable labels
    CHECK(delim_combo->currentText() == QStringLiteral("Tab (\\t)"));
    CHECK(line_combo->currentText() == QStringLiteral("LF (\\n)"));
    CHECK(nullable_combo->currentText() == QStringLiteral("(None)"));
    CHECK(variant_sep_combo->currentText() == QStringLiteral("Tab (\\t)"));

    // Partial / empty labels fall back to raw values
    CHECK(partial_combo->itemText(0) == QStringLiteral("Alpha"));
    CHECK(partial_combo->itemText(1) == QStringLiteral("b"));
    CHECK(partial_combo->itemText(2) == QStringLiteral("c"));
    CHECK(partial_combo->currentText() == QStringLiteral("b"));

    // Default toJson() must emit the raw values, never the display labels
    auto const default_json = widget.toJson();
    CAPTURE(default_json);
    auto parsed_default = rfl::json::read<test_labels::DelimParams>(default_json);
    REQUIRE(static_cast<bool>(parsed_default));
    CHECK(parsed_default.value().delimiter == "\t");
    CHECK(parsed_default.value().line_delim == "\n");
    CHECK(parsed_default.value().partial == "b");
    CHECK(parsed_default.value().nullable.empty());
    auto const * v_default =
            rfl::get_if<test_labels::DelimVariantOpt>(&parsed_default.value().variant.variant());
    REQUIRE(v_default != nullptr);
    CHECK(v_default->sep == "\t");

    // User selects by label index -> toJson() emits raw values
    delim_combo->setCurrentIndex(delim_combo->findText(QStringLiteral("Space")));
    line_combo->setCurrentIndex(line_combo->findText(QStringLiteral("CRLF (\\r\\n)")));
    nullable_combo->setCurrentIndex(nullable_combo->findText(QStringLiteral("Tab (\\t)")));
    variant_sep_combo->setCurrentIndex(variant_sep_combo->findText(QStringLiteral("CRLF (\\r\\n)")));

    auto const edited_json = widget.toJson();
    CAPTURE(edited_json);
    auto parsed_edited = rfl::json::read<test_labels::DelimParams>(edited_json);
    REQUIRE(static_cast<bool>(parsed_edited));
    CHECK(parsed_edited.value().delimiter == " ");
    CHECK(parsed_edited.value().line_delim == "\r\n");
    CHECK(parsed_edited.value().nullable == "\t");
    auto const * v_edited =
            rfl::get_if<test_labels::DelimVariantOpt>(&parsed_edited.value().variant.variant());
    REQUIRE(v_edited != nullptr);
    CHECK(v_edited->sep == "\r\n");

    // fromJson() with raw values selects the corresponding labeled items
    test_labels::DelimParams target;
    target.delimiter = ",";
    target.line_delim = "\r";
    target.partial = "a";
    target.nullable = "";
    target.variant = test_labels::DelimVariantOpt{.sep = ","};

    REQUIRE(widget.fromJson(rfl::json::write(target)));
    CHECK(delim_combo->currentText() == QStringLiteral("Comma (,)"));
    CHECK(line_combo->currentText() == QStringLiteral("CR (\\r)"));
    CHECK(partial_combo->currentText() == QStringLiteral("Alpha"));
    CHECK(nullable_combo->currentText() == QStringLiteral("(None)"));
    CHECK(variant_sep_combo->currentText() == QStringLiteral("Comma (,)"));
}

// ============================================================================
// Tests: Nested plain structs, large/unsigned spinbox bounds, path options
// ============================================================================

namespace test_nested_and_paths {

struct ProcessingSubOptions {
    bool invert = false;
    bool subtract_mean = false;
    parameter_schema::ColumnDelimiter delimiter{","};
    parameter_schema::BoundedInt<0, 15> precision{2};
};

struct NestedAndBoundsParams {
    std::size_t sample_offset = 0;
    int large_count = 5000000;
    ProcessingSubOptions processing;
    std::optional<ProcessingSubOptions> optional_processing;
};

struct PathOptionsParams {
    std::string output_csv;
    std::optional<std::string> optional_config;
};

}// namespace test_nested_and_paths

TEST_CASE("AutoParamWidget renders and round-trips plain nested structs and large spinbox bounds",
          "[auto_param_widget][nested_schema][spinbox]") {
    auto const schema =
            parameter_schema::detail::extractRawParameterSchema<
                    test_nested_and_paths::NestedAndBoundsParams>();

    AutoParamWidget widget;
    widget.setSchema(schema);

    // Large integer default (> 1,000,000) and unsigned min = 0 must not be clamped
    auto const spins = widget.findChildren<QSpinBox *>();
    QSpinBox const * offset_spin = nullptr;
    QSpinBox const * large_spin = nullptr;
    for (auto const * s: spins) {
        if (s->value() == 5000000) {
            large_spin = s;
        } else if (s->minimum() == 0 && s->maximum() > 1000000) {
            offset_spin = s;
        }
    }
    REQUIRE(offset_spin != nullptr);
    REQUIRE(large_spin != nullptr);
    CHECK(large_spin->value() == 5000000);

    // Default JSON round-trip: required nested struct present, optional nested struct omitted
    auto const default_json = widget.toJson();
    CAPTURE(default_json);
    auto const parsed_default =
            rfl::json::read<test_nested_and_paths::NestedAndBoundsParams>(default_json);
    REQUIRE(static_cast<bool>(parsed_default));
    CHECK(parsed_default.value().sample_offset == 0);
    CHECK(parsed_default.value().large_count == 5000000);
    CHECK_FALSE(parsed_default.value().processing.invert);
    CHECK(parsed_default.value().processing.delimiter == ",");
    CHECK(parsed_default.value().processing.precision == 2);
    CHECK_FALSE(parsed_default.value().optional_processing.has_value());

    // Populate both required and optional nested structs via fromJson()
    test_nested_and_paths::NestedAndBoundsParams edited;
    edited.sample_offset = 25000000;
    edited.large_count = 123456789;
    edited.processing.invert = true;
    edited.processing.subtract_mean = true;
    edited.processing.delimiter = "\t";
    edited.processing.precision = 8;
    edited.optional_processing = test_nested_and_paths::ProcessingSubOptions{
            .invert = false,
            .subtract_mean = true,
            .delimiter = ";",
            .precision = 4};

    REQUIRE(widget.fromJson(rfl::json::write(edited)));

    auto const out_json = widget.toJson();
    CAPTURE(out_json);
    auto const parsed =
            rfl::json::read<test_nested_and_paths::NestedAndBoundsParams>(out_json);
    REQUIRE(static_cast<bool>(parsed));
    CHECK(parsed.value().sample_offset == 25000000);
    CHECK(parsed.value().large_count == 123456789);
    CHECK(parsed.value().processing.invert);
    CHECK(parsed.value().processing.subtract_mean);
    CHECK(parsed.value().processing.delimiter == "\t");
    CHECK(parsed.value().processing.precision == 8);
    REQUIRE(parsed.value().optional_processing.has_value());
    if (parsed.value().optional_processing.has_value()) {
        auto const & opt_proc = parsed.value().optional_processing.value();
        CHECK_FALSE(opt_proc.invert);
        CHECK(opt_proc.subtract_mean);
        CHECK(opt_proc.delimiter == ";");
        CHECK(opt_proc.precision == 4);
    }
}

TEST_CASE("AutoParamWidget supports SaveFilePath, custom file_filter, and optional path fields",
          "[auto_param_widget][path_field]") {
    auto const schema = parameter_schema::detail::extractParameterSchema<
            test_nested_and_paths::PathOptionsParams>([](ParameterSchema & s) {
        auto & out = parameter_schema::detail::requireField(s, "output_csv");
        out.path_field_kind = PathFieldKind::SaveFilePath;
        out.file_filter = "CSV Files (*.csv);;All Files (*)";
        out.file_dialog_id = "test_save_csv";

        auto & opt = parameter_schema::detail::requireField(s, "optional_config");
        opt.path_field_kind = PathFieldKind::FilePath;
        opt.file_filter = "TOML Files (*.toml);;All Files (*)";
    });

    PathFieldKind captured_kind = PathFieldKind::None;
    QString captured_filter;
    QString captured_caption;

    AutoParamWidget::setFileDialogOpener(
            [&](QWidget * /*parent*/,
                QString const & /*id*/,
                QString const & caption,
                QString const & filter,
                QString const & /*fallback*/,
                PathFieldKind kind) -> QString {
                captured_kind = kind;
                captured_filter = filter;
                captured_caption = caption;
                return QStringLiteral("/tmp/picked_output.csv");
            });

    AutoParamWidget widget;
    widget.setSchema(schema);

    auto const buttons = widget.findChildren<QPushButton *>();
    REQUIRE(buttons.size() == 2);

    // Optional path field starts unchecked and disabled
    auto const checks = widget.findChildren<QCheckBox *>();
    REQUIRE(checks.size() == 1);
    CHECK_FALSE(checks[0]->isChecked());
    CHECK_FALSE(buttons[1]->isEnabled());

    // Clicking the required SaveFilePath Browse button passes SaveFilePath + custom filter
    buttons[0]->click();
    CHECK(captured_kind == PathFieldKind::SaveFilePath);
    CHECK(captured_filter == QStringLiteral("CSV Files (*.csv);;All Files (*)"));
    CHECK(captured_caption == QStringLiteral("Save File"));

    // Enabling the optional path checkbox enables its Browse button and includes it in JSON
    checks[0]->setChecked(true);
    CHECK(buttons[1]->isEnabled());
    buttons[1]->click();
    CHECK(captured_kind == PathFieldKind::FilePath);
    CHECK(captured_filter == QStringLiteral("TOML Files (*.toml);;All Files (*)"));

    auto const json = widget.toJson();
    CAPTURE(json);
    auto const parsed = rfl::json::read<test_nested_and_paths::PathOptionsParams>(json);
    REQUIRE(static_cast<bool>(parsed));
    CHECK(parsed.value().output_csv == "/tmp/picked_output.csv");
    REQUIRE(parsed.value().optional_config.has_value());
    CHECK(parsed.value().optional_config.value_or("") == "/tmp/picked_output.csv");

    // Restore default opener so subsequent tests aren't affected
    AutoParamWidget::setFileDialogOpener({});
}

namespace test_pilot_formats {

struct EmptySaveFormat {};

struct PilotCsvAnalogSaveFormat {
    parameter_schema::ColumnDelimiter delimiter{","};
    parameter_schema::LineDelimiter line_delim{"\n"};
    bool has_header = true;
    std::string header = "Time,Data";
    parameter_schema::BoundedInt<0, 15> precision{2};
};

}// namespace test_pilot_formats

TEST_CASE("AutoParamWidget handles empty format schemas and FieldTypes format structs",
          "[auto_param_widget][pilot]") {
    SECTION("Empty format schema (like NpyTensorSaveFormat) produces empty JSON object") {
        auto const schema =
                parameter_schema::detail::extractRawParameterSchema<test_pilot_formats::EmptySaveFormat>();
        REQUIRE(schema.fields.empty());

        AutoParamWidget widget;
        widget.setSchema(schema);
        CHECK(widget.toJson() == "{}");
        CHECK(widget.fromJson("{}"));
    }

    SECTION("FieldTypes CSV format schema renders labels, enforces bounds, and round-trips flat JSON") {
        auto const schema = parameter_schema::detail::extractRawParameterSchema<
                test_pilot_formats::PilotCsvAnalogSaveFormat>();
        REQUIRE(schema.fields.size() == 5);

        AutoParamWidget widget;
        widget.setSchema(schema);

        // Verify delimiter and line_delim combos carry human-readable labels and raw UserRole values
        auto const combos = widget.findChildren<QComboBox *>();
        REQUIRE(combos.size() == 2);
        CHECK(combos[0]->itemText(1) == QStringLiteral("Tab (\\t)"));
        CHECK(combos[0]->itemData(1, Qt::UserRole).toString() == QStringLiteral("\t"));
        CHECK(combos[1]->itemText(1) == QStringLiteral("CRLF (\\r\\n)"));
        CHECK(combos[1]->itemData(1, Qt::UserRole).toString() == QStringLiteral("\r\n"));

        // Verify precision spinbox enforces BoundedInt<0, 15>
        auto const spins = widget.findChildren<QSpinBox *>();
        REQUIRE(spins.size() == 1);
        CHECK(spins[0]->minimum() == 0);
        CHECK(spins[0]->maximum() == 15);
        CHECK(spins[0]->value() == 2);

        // Mutate controls and verify flat path-free JSON round-trips cleanly
        combos[0]->setCurrentIndex(1);// "\t"
        combos[1]->setCurrentIndex(1);// "\r\n"
        spins[0]->setValue(6);

        auto const json = widget.toJson();
        CAPTURE(json);
        auto const parsed = rfl::json::read<test_pilot_formats::PilotCsvAnalogSaveFormat>(json);
        REQUIRE(static_cast<bool>(parsed));
        CHECK(parsed.value().delimiter == parameter_schema::ColumnDelimiter{"\t"});
        CHECK(parsed.value().line_delim == parameter_schema::LineDelimiter{"\r\n"});
        CHECK(parsed.value().has_header);
        CHECK(parsed.value().header == "Time,Data");
        CHECK(parsed.value().precision == parameter_schema::BoundedInt<0, 15>{6});
    }
}
