#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "CoreUtilities/json_reflection.hpp"
#include "IO/formats/Binary/analogtimeseries/Analog_Time_Series_Binary.hpp"
#include "IO/formats/CSV/analogtimeseries/Analog_Time_Series_CSV.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

#include <rfl/json.hpp>

using namespace Neuralyzer::Reflection;
using Catch::Matchers::ContainsSubstring;

// Minimal test struct to verify reflect-cpp works
struct SimpleStruct {
    std::string name = "default";
    int value = 42;
};

// Struct with optional fields for defaults
struct SimpleStructWithOptionals {
    std::string name;
    std::optional<int> value;
};

TEST_CASE("Reflect-cpp basic functionality", "[reflection][basic]") {
    SECTION("Simple struct parsing - all fields provided") {
        std::string json_str = R"({"name":"test","value":123})";
        auto result = rfl::json::read<SimpleStruct>(json_str);

        INFO("Result bool: " << static_cast<bool>(result));
        REQUIRE(result);

        auto obj = result.value();
        REQUIRE(obj.name == "test");
        REQUIRE(obj.value == 123);
    }

    SECTION("Simple struct with optional fields - defaults work") {
        std::string json_str = R"({"name":"test"})";
        auto result = rfl::json::read<SimpleStructWithOptionals>(json_str);

        INFO("Result bool with optionals: " << static_cast<bool>(result));
        REQUIRE(result);

        auto obj = result.value();
        REQUIRE(obj.name == "test");
        REQUIRE(!obj.value.has_value());// Optional field not provided, so it's empty
    }

    SECTION("Simple struct with optional fields - value provided") {
        std::string json_str = R"({"name":"test","value":99})";
        auto result = rfl::json::read<SimpleStructWithOptionals>(json_str);

        REQUIRE(result);

        auto obj = result.value();
        REQUIRE(obj.name == "test");
        REQUIRE(obj.value.has_value());
        REQUIRE(obj.value.value() == 99);
    }
}

TEST_CASE("BinaryAnalogLoadFormat - Explicit Field Parsing", "[reflection][analog][binary]") {
    nlohmann::json const json_obj = {
            {"header_size", 256},
            {"num_channels", 4},
            {"use_memory_mapped", true},
            {"offset", 100},
            {"stride", 2},
            {"binary_data_type", "int16"},
            {"scale_factor", 0.5f},
            {"offset_value", -1.0f},
            {"num_samples", 10000},
            {"use_tensor_backed", true}};

    auto result = parseJson<BinaryAnalogLoadFormat>(json_obj);

    REQUIRE(result);

    auto const fmt = result.value();
    REQUIRE(fmt.header_size.value == 256);
    REQUIRE(fmt.num_channels.value == 4);
    REQUIRE(fmt.use_memory_mapped == true);
    REQUIRE(fmt.offset == 100);
    REQUIRE(fmt.stride.value == 2);
    REQUIRE(fmt.binary_data_type == BinaryAnalogDataType::int16);
    REQUIRE(fmt.scale_factor == 0.5f);
    REQUIRE(fmt.offset_value == -1.0f);
    REQUIRE(fmt.num_samples == 10000);
    REQUIRE(fmt.use_tensor_backed == true);
}

TEST_CASE("BinaryAnalogLoadFormat - Default Values", "[reflection][analog][binary]") {
    // Empty object: all fields should use their C++ default values via DefaultIfMissing
    nlohmann::json const json_obj = nlohmann::json::object();

    auto result = parseJson<BinaryAnalogLoadFormat>(json_obj);

    REQUIRE(result);

    auto const fmt = result.value();
    REQUIRE(fmt.header_size.value == 0);
    REQUIRE(fmt.num_channels.value == 1);
    REQUIRE(fmt.use_memory_mapped == false);
    REQUIRE(fmt.offset == 0);
    REQUIRE(fmt.stride.value == 1);
    REQUIRE(fmt.binary_data_type == BinaryAnalogDataType::int16);
    REQUIRE(fmt.scale_factor == 1.0f);
    REQUIRE(fmt.offset_value == 0.0f);
    REQUIRE(fmt.num_samples == 0);
    REQUIRE(fmt.use_tensor_backed == false);
    REQUIRE_FALSE(parameter_schema::detail::validateFields(fmt).has_value());
}

TEST_CASE("BinaryAnalogLoadFormat - Validation", "[reflection][analog][binary]") {
    SECTION("Negative header_size should fail") {
        nlohmann::json const json_obj = {{"header_size", -10}};

        auto result = parseJson<BinaryAnalogLoadFormat>(json_obj);
        REQUIRE(result);
        REQUIRE(parameter_schema::detail::validateFields(result.value()).has_value());
    }

    SECTION("Zero num_channels should fail") {
        nlohmann::json const json_obj = {{"num_channels", 0}};

        auto result = parseJson<BinaryAnalogLoadFormat>(json_obj);
        REQUIRE(result);
        REQUIRE(parameter_schema::detail::validateFields(result.value()).has_value());
    }

    SECTION("Zero stride should fail") {
        nlohmann::json const json_obj = {{"stride", 0}};

        auto result = parseJson<BinaryAnalogLoadFormat>(json_obj);
        REQUIRE(result);
        REQUIRE(parameter_schema::detail::validateFields(result.value()).has_value());
    }

    SECTION("Invalid binary_data_type should fail") {
        nlohmann::json const json_obj = {{"binary_data_type", "invalid_type"}};

        auto result = parseJson<BinaryAnalogLoadFormat>(json_obj);
        REQUIRE_FALSE(result);
    }

    SECTION("Valid binary_data_type types should pass") {
        std::vector<std::pair<std::string, BinaryAnalogDataType>> const valid_types = {
                {"int16", BinaryAnalogDataType::int16},
                {"float32", BinaryAnalogDataType::float32},
                {"int8", BinaryAnalogDataType::int8},
                {"uint16", BinaryAnalogDataType::uint16},
                {"float64", BinaryAnalogDataType::float64}};

        for (auto const & [type_str, expected_enum]: valid_types) {
            nlohmann::json const json_obj = {{"binary_data_type", type_str}};

            auto result = parseJson<BinaryAnalogLoadFormat>(json_obj);
            REQUIRE(result);
            REQUIRE_FALSE(parameter_schema::detail::validateFields(result.value()).has_value());
            REQUIRE(result.value().binary_data_type == expected_enum);
        }
    }
}

TEST_CASE("BinaryAnalogLoadFormat - Serialization Round-trip", "[reflection][analog][binary]") {
    nlohmann::json const json_obj = {
            {"header_size", 512},
            {"num_channels", 8},
            {"use_memory_mapped", true},
            {"offset", 200},
            {"stride", 4},
            {"binary_data_type", "float32"},
            {"scale_factor", 2.5f},
            {"offset_value", 1.5f},
            {"num_samples", 5000},
            {"use_tensor_backed", true}};

    // Parse
    auto result = parseJson<BinaryAnalogLoadFormat>(json_obj);
    REQUIRE(result);

    auto original = result.value();

    // Serialize back
    auto json_roundtrip = toJson(original);

    // Parse again
    auto result2 = parseJson<BinaryAnalogLoadFormat>(json_roundtrip);
    REQUIRE(result2);

    auto parsed = result2.value();
    REQUIRE(parsed.header_size == original.header_size);
    REQUIRE(parsed.num_channels == original.num_channels);
    REQUIRE(parsed.use_memory_mapped == original.use_memory_mapped);
    REQUIRE(parsed.offset == original.offset);
    REQUIRE(parsed.stride == original.stride);
    REQUIRE(parsed.binary_data_type == original.binary_data_type);
    REQUIRE(parsed.scale_factor == original.scale_factor);
    REQUIRE(parsed.offset_value == original.offset_value);
    REQUIRE(parsed.num_samples == original.num_samples);
    REQUIRE(parsed.use_tensor_backed == original.use_tensor_backed);
}


TEST_CASE("CSVAnalogLoadFormat - Basic Parsing", "[reflection][analog][csv]") {
    nlohmann::json const json_obj = {
            {"delimiter", ";"},
            {"has_header", true},
            {"single_column_format", false},
            {"time_column", 1},
            {"data_column", 2}};

    auto result = parseJson<CSVAnalogLoadFormat>(json_obj);

    REQUIRE(result);

    auto const fmt = result.value();
    REQUIRE(fmt.delimiter.value == ";");
    REQUIRE(fmt.has_header == true);
    REQUIRE(fmt.single_column_format == false);
    REQUIRE(fmt.time_column.value == 1);
    REQUIRE(fmt.data_column.value == 2);
}

TEST_CASE("CSVAnalogLoadFormat - Default Values", "[reflection][analog][csv]") {
    nlohmann::json const json_obj = nlohmann::json::object();

    auto result = parseJson<CSVAnalogLoadFormat>(json_obj);

    REQUIRE(result);

    auto const fmt = result.value();
    REQUIRE(fmt.delimiter.value == ",");
    REQUIRE(fmt.has_header == false);
    REQUIRE(fmt.single_column_format == true);
    REQUIRE(fmt.time_column.value == 0);
    REQUIRE(fmt.data_column.value == 1);
    REQUIRE_FALSE(parameter_schema::detail::validateFields(fmt).has_value());
}

TEST_CASE("CSVAnalogLoadFormat - Validation", "[reflection][analog][csv]") {
    SECTION("Negative time_column should fail") {
        nlohmann::json const json_obj = {{"time_column", -1}};

        auto result = parseJson<CSVAnalogLoadFormat>(json_obj);
        REQUIRE(result);
        REQUIRE(parameter_schema::detail::validateFields(result.value()).has_value());
    }

    SECTION("Negative data_column should fail") {
        nlohmann::json const json_obj = {{"data_column", -5}};

        auto result = parseJson<CSVAnalogLoadFormat>(json_obj);
        REQUIRE(result);
        REQUIRE(parameter_schema::detail::validateFields(result.value()).has_value());
    }

    SECTION("Empty delimiter should fail") {
        nlohmann::json const json_obj = {{"delimiter", ""}};

        auto result = parseJson<CSVAnalogLoadFormat>(json_obj);
        REQUIRE(result);
        REQUIRE(parameter_schema::detail::validateFields(result.value()).has_value());
    }
}

TEST_CASE("CSVAnalogLoadFormat - Serialization Round-trip", "[reflection][analog][csv]") {
    CSVAnalogLoadFormat original;
    original.delimiter = "\t";
    original.has_header = true;
    original.single_column_format = false;
    original.time_column = 3;
    original.data_column = 5;

    // Serialize
    auto json_obj = toJson(original);

    // Deserialize
    auto result = parseJson<CSVAnalogLoadFormat>(json_obj);
    REQUIRE(result);

    auto const parsed = result.value();
    REQUIRE(parsed.delimiter == original.delimiter);
    REQUIRE(parsed.has_header == original.has_header);
    REQUIRE(parsed.single_column_format == original.single_column_format);
    REQUIRE(parsed.time_column == original.time_column);
    REQUIRE(parsed.data_column == original.data_column);
}
