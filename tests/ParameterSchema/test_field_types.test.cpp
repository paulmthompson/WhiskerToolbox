/**
 * @file test_field_types.test.cpp
 * @brief Unit tests for ParameterSchema/FieldTypes.hpp, SelfDescribingFieldType, and validateFields.
 */

#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "ParameterSchema/FieldTypes.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cstdint>
#include <limits>
#include <optional>
#include <string>

#include <rfl/json.hpp>

namespace test_field_types {

struct AllFieldTypesParams {
    parameter_schema::ColumnDelimiter delimiter{","};
    parameter_schema::LineDelimiter line_delim{"\n"};
    parameter_schema::NonNegativeInt time_column{0};
    parameter_schema::PositiveInt width{640};
    parameter_schema::BoundedInt<0, 15> precision{2};
    parameter_schema::NonNegativeDouble sampling_rate{30000.0};
    parameter_schema::NonNegativeFloat likelihood{0.5f};
    std::optional<parameter_schema::PositiveInt> opt_height;
};

}// namespace test_field_types

using test_field_types::AllFieldTypesParams;

TEST_CASE("FieldTypes serialize as flat JSON primitives via ReflectionType",
          "[parameter_schema][field_types]") {
    AllFieldTypesParams input;
    input.delimiter = "\t";
    input.line_delim = "\r\n";
    input.time_column = 3;
    input.width = 1280;
    input.precision = 6;
    input.sampling_rate = 1000.5;
    input.likelihood = 0.75f;
    input.opt_height = parameter_schema::PositiveInt{720};

    auto const json = rfl::json::write(input);
    CAPTURE(json);

    // Must be flat JSON primitives, not {"value": ...} wrapper objects
    CHECK(json.find("\"value\"") == std::string::npos);
    CHECK(json.find(R"("delimiter":"\t")") != std::string::npos);
    CHECK(json.find(R"("line_delim":"\r\n")") != std::string::npos);
    CHECK(json.find(R"("time_column":3)") != std::string::npos);
    CHECK(json.find(R"("width":1280)") != std::string::npos);
    CHECK(json.find(R"("precision":6)") != std::string::npos);
    CHECK(json.find(R"("opt_height":720)") != std::string::npos);

    auto const parsed = rfl::json::read<AllFieldTypesParams>(json);
    REQUIRE(static_cast<bool>(parsed));
    CHECK(parsed.value().delimiter == "\t");
    CHECK(parsed.value().line_delim == "\r\n");
    CHECK(parsed.value().time_column == 3);
    CHECK(parsed.value().width == 1280);
    CHECK(parsed.value().precision == 6);
    CHECK_THAT(parsed.value().sampling_rate.value, Catch::Matchers::WithinAbs(1000.5, 1e-9));
    CHECK_THAT(static_cast<double>(parsed.value().likelihood.value),
               Catch::Matchers::WithinAbs(0.75, 1e-6));
    REQUIRE(parsed.value().opt_height.has_value());
    CHECK(parsed.value().opt_height.value_or(parameter_schema::PositiveInt{1}) == 720);
}

TEST_CASE("FieldTypes deserialize with rfl::DefaultIfMissing using safe defaults",
          "[parameter_schema][field_types]") {
    auto const parsed = rfl::json::read<AllFieldTypesParams, rfl::DefaultIfMissing>("{}");
    REQUIRE(static_cast<bool>(parsed));
    CHECK(parsed.value().delimiter == ",");
    CHECK(parsed.value().line_delim == "\n");
    CHECK(parsed.value().time_column == 0);
    CHECK(parsed.value().width == 640);
    CHECK(parsed.value().precision == 2);
    CHECK_THAT(parsed.value().sampling_rate.value, Catch::Matchers::WithinAbs(30000.0, 1e-9));
    CHECK_THAT(static_cast<double>(parsed.value().likelihood.value),
               Catch::Matchers::WithinAbs(0.5, 1e-6));
    CHECK_FALSE(parsed.value().opt_height.has_value());
}

TEST_CASE("FieldTypes isValid checks bounds without throwing on invalid construction",
          "[parameter_schema][field_types]") {
    SECTION("ColumnDelimiter") {
        CHECK(parameter_schema::ColumnDelimiter{","}.isValid());
        CHECK(parameter_schema::ColumnDelimiter{"\t"}.isValid());
        CHECK(parameter_schema::ColumnDelimiter{";"}.isValid());
        CHECK(parameter_schema::ColumnDelimiter{"|"}.isValid());
        CHECK(parameter_schema::ColumnDelimiter{" "}.isValid());
        CHECK_FALSE(parameter_schema::ColumnDelimiter{""}.isValid());
        CHECK_FALSE(parameter_schema::ColumnDelimiter{static_cast<char const *>(nullptr)}.isValid());
        CHECK_FALSE(parameter_schema::ColumnDelimiter{"abc"}.isValid());
    }

    SECTION("LineDelimiter") {
        CHECK(parameter_schema::LineDelimiter{"\n"}.isValid());
        CHECK(parameter_schema::LineDelimiter{"\r\n"}.isValid());
        CHECK(parameter_schema::LineDelimiter{"\r"}.isValid());
        CHECK_FALSE(parameter_schema::LineDelimiter{""}.isValid());
        CHECK_FALSE(parameter_schema::LineDelimiter{"\t"}.isValid());
    }

    SECTION("NonNegativeInt and PositiveInt") {
        CHECK(parameter_schema::NonNegativeInt{}.isValid());
        CHECK(parameter_schema::NonNegativeInt{0}.isValid());
        CHECK_FALSE(parameter_schema::NonNegativeInt{-1}.isValid());

        CHECK(parameter_schema::PositiveInt{}.value == 1);
        CHECK(parameter_schema::PositiveInt{}.isValid());
        CHECK_FALSE(parameter_schema::PositiveInt{0}.isValid());
        CHECK_FALSE(parameter_schema::PositiveInt{-5}.isValid());
    }

    SECTION("BoundedInt") {
        parameter_schema::BoundedInt<0, 15> const def{};
        CHECK(def.value == 0);
        CHECK(def.isValid());
        CHECK(parameter_schema::BoundedInt<0, 15>{15}.isValid());
        CHECK_FALSE(parameter_schema::BoundedInt<0, 15>{-1}.isValid());
        CHECK_FALSE(parameter_schema::BoundedInt<0, 15>{16}.isValid());
    }

    SECTION("NonNegativeDouble and NonNegativeFloat") {
        CHECK(parameter_schema::NonNegativeDouble{0.0}.isValid());
        CHECK_FALSE(parameter_schema::NonNegativeDouble{-0.001}.isValid());
        CHECK_FALSE(parameter_schema::NonNegativeDouble{std::numeric_limits<double>::quiet_NaN()}.isValid());
        CHECK_FALSE(parameter_schema::NonNegativeDouble{std::numeric_limits<double>::infinity()}.isValid());

        CHECK(parameter_schema::NonNegativeFloat{0.0f}.isValid());
        CHECK_FALSE(parameter_schema::NonNegativeFloat{-0.1f}.isValid());
        CHECK_FALSE(parameter_schema::NonNegativeFloat{std::numeric_limits<float>::quiet_NaN()}.isValid());
        CHECK_FALSE(parameter_schema::NonNegativeFloat{std::numeric_limits<float>::infinity()}.isValid());
    }
}

TEST_CASE("validateFields catches invalid required and engaged optional fields",
          "[parameter_schema][field_types]") {
    using parameter_schema::detail::validateFields;

    AllFieldTypesParams const valid_params;
    CHECK_FALSE(validateFields(valid_params).has_value());

    {
        auto bad = valid_params;
        bad.delimiter = "invalid";
        auto const err = validateFields(bad);
        REQUIRE(err.has_value());
        CHECK(err.value_or("").find("delimiter") != std::string::npos);
    }

    {
        auto bad = valid_params;
        bad.precision = 99;
        auto const err = validateFields(bad);
        REQUIRE(err.has_value());
        CHECK(err.value_or("").find("precision") != std::string::npos);
    }

    {
        auto bad = valid_params;
        bad.opt_height = parameter_schema::PositiveInt{0};
        auto const err = validateFields(bad);
        REQUIRE(err.has_value());
        CHECK(err.value_or("").find("opt_height") != std::string::npos);
    }
}

TEST_CASE("extractRawParameterSchema automatically populates metadata from FieldTypes",
          "[parameter_schema][field_types]") {
    auto const schema =
            parameter_schema::detail::extractRawParameterSchema<AllFieldTypesParams>();

    REQUIRE(schema.fields.size() == 8);

    auto const * delim = schema.field("delimiter");
    REQUIRE(delim != nullptr);
    CHECK(delim->type_name == "std::string");
    CHECK(delim->allowed_values == std::vector<std::string>{",", "\t", ";", "|", " "});
    CHECK(delim->allowed_value_labels ==
          std::vector<std::string>{"Comma (,)", "Tab (\\t)", "Semicolon (;)", "Pipe (|)", "Space"});
    CHECK(delim->default_value_json == std::optional<std::string>{R"(",")"});

    auto const * line_delim = schema.field("line_delim");
    REQUIRE(line_delim != nullptr);
    CHECK(line_delim->type_name == "std::string");
    CHECK(line_delim->allowed_values == std::vector<std::string>{"\n", "\r\n", "\r"});
    CHECK(line_delim->allowed_value_labels ==
          std::vector<std::string>{"LF (\\n)", "CRLF (\\r\\n)", "CR (\\r)"});

    auto const * time_col = schema.field("time_column");
    REQUIRE(time_col != nullptr);
    CHECK(time_col->type_name == "int");
    CHECK(time_col->min_value == std::optional<double>{0.0});
    CHECK_FALSE(time_col->max_value.has_value());
    CHECK(time_col->default_value_json == std::optional<std::string>{"0"});

    auto const * width = schema.field("width");
    REQUIRE(width != nullptr);
    CHECK(width->type_name == "int");
    CHECK(width->min_value == std::optional<double>{1.0});
    CHECK(width->default_value_json == std::optional<std::string>{"640"});

    auto const * precision = schema.field("precision");
    REQUIRE(precision != nullptr);
    CHECK(precision->type_name == "int");
    CHECK(precision->min_value == std::optional<double>{0.0});
    CHECK(precision->max_value == std::optional<double>{15.0});
    CHECK(precision->default_value_json == std::optional<std::string>{"2"});

    auto const * rate = schema.field("sampling_rate");
    REQUIRE(rate != nullptr);
    CHECK(rate->type_name == "double");
    CHECK(rate->min_value == std::optional<double>{0.0});

    auto const * likelihood = schema.field("likelihood");
    REQUIRE(likelihood != nullptr);
    CHECK(likelihood->type_name == "float");
    CHECK(likelihood->min_value == std::optional<double>{0.0});

    auto const * opt_height = schema.field("opt_height");
    REQUIRE(opt_height != nullptr);
    CHECK(opt_height->is_optional);
    CHECK(opt_height->type_name == "int");
    CHECK(opt_height->min_value == std::optional<double>{1.0});
}

TEST_CASE("Explicit annotator can layer tooltips or overrides on top of SelfDescribingFieldType",
          "[parameter_schema][field_types]") {
    auto const schema = parameter_schema::detail::extractParameterSchema<AllFieldTypesParams>(
            [](ParameterSchema & s) {
                auto & precision = parameter_schema::detail::requireField(s, "precision");
                precision.tooltip = "Decimal places";
                precision.max_value = 6.0;
            });

    auto const * precision = schema.field("precision");
    REQUIRE(precision != nullptr);
    CHECK(precision->tooltip == "Decimal places");
    CHECK(precision->min_value == std::optional<double>{0.0});
    CHECK(precision->max_value == std::optional<double>{6.0});
}

// ============================================================================
// Tests: Empty structs, unsigned ints, plain nested structs, rfl::Flatten
// ============================================================================

namespace test_field_types {

struct EmptyFormat {};

struct IntegerKindsParams {
    bool flag = true;
    int signed_val = -1;
    std::size_t byte_offset = 0;
    std::uint32_t channel_count = 4;
};

struct InnerProcessing {
    bool invert = false;
    bool subtract_mean = false;
    parameter_schema::BoundedInt<0, 15> precision{2};
};

struct OuterNestedParams {
    std::string name = "default";
    InnerProcessing processing;
    std::optional<InnerProcessing> optional_processing;
};

struct FlattenedShared {
    parameter_schema::ColumnDelimiter delimiter{","};
    parameter_schema::NonNegativeInt skip_rows{0};
};

struct FlattenedOuterParams {
    rfl::Flatten<FlattenedShared> shared;
    bool enabled = true;
};

}// namespace test_field_types

using test_field_types::EmptyFormat;
using test_field_types::FlattenedOuterParams;
using test_field_types::InnerProcessing;
using test_field_types::IntegerKindsParams;
using test_field_types::OuterNestedParams;

TEST_CASE("Empty parameter structs extract empty schema and validate cleanly",
          "[parameter_schema][type_lowering]") {
    auto const schema = parameter_schema::detail::extractRawParameterSchema<EmptyFormat>();
    CHECK(schema.fields.empty());
    CHECK_FALSE(parameter_schema::detail::validateFields(EmptyFormat{}).has_value());
}

TEST_CASE("Unsigned integral types get min_value = 0 while bool and signed int do not",
          "[parameter_schema][type_lowering]") {
    auto const schema = parameter_schema::detail::extractRawParameterSchema<IntegerKindsParams>();

    auto const * flag = schema.field("flag");
    REQUIRE(flag != nullptr);
    CHECK(flag->type_name == "bool");
    CHECK_FALSE(flag->min_value.has_value());

    auto const * signed_val = schema.field("signed_val");
    REQUIRE(signed_val != nullptr);
    CHECK(signed_val->type_name == "int");
    CHECK_FALSE(signed_val->min_value.has_value());

    auto const * byte_offset = schema.field("byte_offset");
    REQUIRE(byte_offset != nullptr);
    CHECK(byte_offset->type_name == "int");
    CHECK(byte_offset->min_value == std::optional<double>{0.0});

    auto const * channel_count = schema.field("channel_count");
    REQUIRE(channel_count != nullptr);
    CHECK(channel_count->type_name == "int");
    CHECK(channel_count->min_value == std::optional<double>{0.0});
}

TEST_CASE("Plain nested reflectable structs extract recursive nested_schema and deep-copy cleanly",
          "[parameter_schema][nested_schema]") {
    auto const schema = parameter_schema::detail::extractRawParameterSchema<OuterNestedParams>();

    auto const * proc = schema.field("processing");
    REQUIRE(proc != nullptr);
    CHECK(proc->type_name == "struct");
    CHECK_FALSE(proc->is_optional);
    REQUIRE(static_cast<bool>(proc->nested_schema));
    REQUIRE(proc->nested_schema->fields.size() == 3);

    auto const * invert = proc->nested_schema->field("invert");
    REQUIRE(invert != nullptr);
    CHECK(invert->type_name == "bool");

    auto const * precision = proc->nested_schema->field("precision");
    REQUIRE(precision != nullptr);
    CHECK(precision->type_name == "int");
    CHECK(precision->min_value == std::optional<double>{0.0});
    CHECK(precision->max_value == std::optional<double>{15.0});

    // Optional nested struct also extracts nested_schema
    auto const * opt_proc = schema.field("optional_processing");
    REQUIRE(opt_proc != nullptr);
    CHECK(opt_proc->is_optional);
    CHECK(opt_proc->type_name == "struct");
    REQUIRE(static_cast<bool>(opt_proc->nested_schema));
    CHECK(opt_proc->nested_schema->fields.size() == 3);

    // Deep copy independence
    ParameterSchema copy = schema;
    auto * copy_proc = copy.field("processing");
    REQUIRE(copy_proc != nullptr);
    REQUIRE(static_cast<bool>(copy_proc->nested_schema));
    CHECK(copy_proc->nested_schema.get() != proc->nested_schema.get());
    copy_proc->nested_schema->field("invert")->tooltip = "Modified in copy";
    CHECK(proc->nested_schema->field("invert")->tooltip.empty());

    // validateFields recurses into nested and engaged optional nested structs
    OuterNestedParams params;
    CHECK_FALSE(parameter_schema::detail::validateFields(params).has_value());

    params.processing.precision = 99;
    auto const nested_err = parameter_schema::detail::validateFields(params);
    REQUIRE(nested_err.has_value());
    CHECK(nested_err.value_or("").find("processing.precision") != std::string::npos);

    params.processing.precision = 2;
    params.optional_processing = InnerProcessing{.precision = -1};
    auto const opt_err = parameter_schema::detail::validateFields(params);
    REQUIRE(opt_err.has_value());
    CHECK(opt_err.value_or("").find("optional_processing.precision") != std::string::npos);
}

TEST_CASE("rfl::Flatten sub-structs inherit SelfDescribingFieldType metadata and validateFields",
          "[parameter_schema][flatten]") {
    auto const schema = parameter_schema::detail::extractRawParameterSchema<FlattenedOuterParams>();
    REQUIRE(schema.fields.size() == 3);

    auto const * delim = schema.field("delimiter");
    REQUIRE(delim != nullptr);
    CHECK(delim->type_name == "std::string");
    CHECK(delim->allowed_values == std::vector<std::string>{",", "\t", ";", "|", " "});
    CHECK(delim->allowed_value_labels.size() == 5);

    auto const * skip = schema.field("skip_rows");
    REQUIRE(skip != nullptr);
    CHECK(skip->type_name == "int");
    CHECK(skip->min_value == std::optional<double>{0.0});

    FlattenedOuterParams params;
    CHECK_FALSE(parameter_schema::detail::validateFields(params).has_value());

    params.shared.get().skip_rows = -2;
    auto const err = parameter_schema::detail::validateFields(params);
    REQUIRE(err.has_value());
    CHECK(err.value_or("").find("skip_rows") != std::string::npos);
}

TEST_CASE("PathFieldKind::SaveFilePath and file_filter round-trip on ParameterFieldDescriptor",
          "[parameter_schema][path_field]") {
    ParameterFieldDescriptor desc;
    desc.name = "output_file";
    desc.path_field_kind = PathFieldKind::SaveFilePath;
    desc.file_filter = "CSV Files (*.csv);;All Files (*)";

    ParameterFieldDescriptor const copy = desc;
    CHECK(copy.path_field_kind == PathFieldKind::SaveFilePath);
    CHECK(copy.file_filter == "CSV Files (*.csv);;All Files (*)");
}

namespace test_field_annotations {

struct CustomUiBadgeTag {
    std::string label;
};

struct CustomPhysicsTag {
    int dof = 0;
};

struct IntrinsicRoleDemoParams {
    parameter_schema::SampleRateHz fs{30000.0};
    parameter_schema::PositiveDouble sigma_ms{12.5};
    parameter_schema::PositiveFloat cutoff_ratio{0.25f};
    parameter_schema::ChannelIndex electrode{3};
    parameter_schema::RandomSeed seed{99ULL};
};

}// namespace test_field_annotations

TEST_CASE("FieldAnnotations stores, updates, and deep-copies independent typed tags",
          "[parameter_schema][annotations]") {
    using test_field_annotations::CustomPhysicsTag;
    using test_field_annotations::CustomUiBadgeTag;

    ParameterFieldDescriptor desc;
    CHECK(desc.annotations.empty());
    CHECK_FALSE(desc.annotations.has<CustomUiBadgeTag>());

    desc.annotations.set(CustomUiBadgeTag{.label = "Hz"});
    desc.annotations.set(CustomPhysicsTag{.dof = 4});
    CHECK(desc.annotations.size() == 2U);
    REQUIRE(desc.annotations.get<CustomUiBadgeTag>() != nullptr);
    CHECK(desc.annotations.get<CustomUiBadgeTag>()->label == "Hz");
    REQUIRE(desc.annotations.get<CustomPhysicsTag>() != nullptr);
    CHECK(desc.annotations.get<CustomPhysicsTag>()->dof == 4);

    // Replacing an existing tag updates in place without growing entry count
    desc.annotations.set(CustomUiBadgeTag{.label = "ms"});
    CHECK(desc.annotations.size() == 2U);
    CHECK(desc.annotations.get<CustomUiBadgeTag>()->label == "ms");

    // Value-semantic copy of ParameterFieldDescriptor preserves independent annotations
    ParameterFieldDescriptor copy = desc;
    copy.annotations.set(CustomPhysicsTag{.dof = 8});
    CHECK(desc.annotations.get<CustomPhysicsTag>()->dof == 4);
    CHECK(copy.annotations.get<CustomPhysicsTag>()->dof == 8);

    copy.annotations.clear();
    CHECK(copy.annotations.empty());
    CHECK(desc.annotations.size() == 2U);
}

TEST_CASE("Intrinsic domain FieldTypes populate bounds, annotations, and validateFields",
          "[parameter_schema][field_types][annotations]") {
    using parameter_schema::IntrinsicFieldRole;
    using parameter_schema::IntrinsicFieldRoleTag;
    using test_field_annotations::IntrinsicRoleDemoParams;

    auto const schema =
            parameter_schema::detail::extractRawParameterSchema<IntrinsicRoleDemoParams>();
    REQUIRE(schema.fields.size() == 5U);

    auto const * fs = schema.field("fs");
    REQUIRE(fs != nullptr);
    CHECK(fs->is_exclusive_min);
    REQUIRE(fs->annotations.get<IntrinsicFieldRoleTag>() != nullptr);
    CHECK(fs->annotations.get<IntrinsicFieldRoleTag>()->role ==
          IntrinsicFieldRole::PhysicalConstant);
    CHECK(fs->annotations.get<IntrinsicFieldRoleTag>()->unit == "Hz");

    auto const * sigma = schema.field("sigma_ms");
    REQUIRE(sigma != nullptr);
    CHECK(sigma->is_exclusive_min);
    REQUIRE(sigma->annotations.get<IntrinsicFieldRoleTag>() != nullptr);
    CHECK(sigma->annotations.get<IntrinsicFieldRoleTag>()->role ==
          IntrinsicFieldRole::PositiveScale);

    auto const * electrode = schema.field("electrode");
    REQUIRE(electrode != nullptr);
    REQUIRE(electrode->annotations.get<IntrinsicFieldRoleTag>() != nullptr);
    CHECK(electrode->annotations.get<IntrinsicFieldRoleTag>()->role ==
          IntrinsicFieldRole::StructuralSelector);

    auto const * seed = schema.field("seed");
    REQUIRE(seed != nullptr);
    REQUIRE(seed->annotations.get<IntrinsicFieldRoleTag>() != nullptr);
    CHECK(seed->annotations.get<IntrinsicFieldRoleTag>()->role == IntrinsicFieldRole::RandomSeed);

    IntrinsicRoleDemoParams valid;
    CHECK_FALSE(parameter_schema::detail::validateFields(valid).has_value());

    IntrinsicRoleDemoParams bad_fs = valid;
    bad_fs.fs = 0.0;
    CHECK(parameter_schema::detail::validateFields(bad_fs).has_value());

    IntrinsicRoleDemoParams bad_ch = valid;
    bad_ch.electrode = -1;
    CHECK(parameter_schema::detail::validateFields(bad_ch).has_value());
}
