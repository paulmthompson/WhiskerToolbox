#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "CoreUtilities/json_reflection.hpp"
#include "IO/formats/Binary/analogtimeseries/Analog_Time_Series_Binary.hpp"
#include "IO/formats/CSV/analogtimeseries/Analog_Time_Series_CSV.hpp"

#include <nlohmann/json.hpp>
#include <string>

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

TEST_CASE("BinaryAnalogLoaderOptions - Default Values1", "[reflection][analog][binary]") {
    nlohmann::json json_obj = {
            {"filepath", "test.bin"},
            {"parent_dir", "/data"},
            {"header_size", 256},
            {"num_channels", 4},
            {"use_memory_mapped", true},
            {"offset", 100},
            {"stride", 2},
            {"binary_data_type", "int16"},
            {"scale_factor", 0.5f},
            {"offset_value", -1.0f},
            {"num_samples", 10000}};

    auto result = parseJson<BinaryAnalogLoaderOptions>(json_obj);

    REQUIRE(result);

    auto const opts = result.value();
    REQUIRE(opts.filepath == "test.bin");
    REQUIRE(opts.parent_dir == "/data");
    REQUIRE(opts.header_size == 256);
    REQUIRE(opts.num_channels == 4);
    REQUIRE(opts.use_memory_mapped == true);
    REQUIRE(opts.offset == 100);
    REQUIRE(opts.stride == 2);
    REQUIRE(opts.binary_data_type == "int16");
    REQUIRE(opts.scale_factor == 0.5f);
    REQUIRE(opts.offset_value == -1.0f);
    REQUIRE(opts.num_samples == 10000);
}

TEST_CASE("BinaryAnalogLoaderOptions - Default Values2", "[reflection][analog][binary]") {
    nlohmann::json const json_obj = {
            {"filepath", "minimal.bin"}
            // All other fields should use their C++ default values via DefaultIfMissing
    };

    auto result = parseJson<BinaryAnalogLoaderOptions>(json_obj);

    REQUIRE(result);

    auto const opts = result.value();
    REQUIRE(opts.filepath == "minimal.bin");
    REQUIRE(opts.parent_dir == ".");
    REQUIRE(opts.header_size == 0);
    REQUIRE(opts.num_channels == 1);
    REQUIRE(opts.use_memory_mapped == false);
    REQUIRE(opts.offset == 0);
    REQUIRE(opts.stride == 1);
    REQUIRE(opts.binary_data_type == "int16");
    REQUIRE(opts.scale_factor == 1.0f);
    REQUIRE(opts.offset_value == 0.0f);
    REQUIRE(opts.num_samples == 0);
    REQUIRE(opts.use_tensor_backed == false);
}

TEST_CASE("BinaryAnalogLoaderOptions - Validation", "[reflection][analog][binary]") {
    SECTION("Negative header_size should fail") {
        nlohmann::json const json_obj = {
                {"filepath", "test.bin"},
                {"header_size", -10}};

        auto result = parseJson<BinaryAnalogLoaderOptions>(json_obj);
        REQUIRE(result);
        REQUIRE(validate(result.value()).has_value());
    }

    SECTION("Zero num_channels should fail") {
        nlohmann::json const json_obj = {
                {"filepath", "test.bin"},
                {"num_channels", 0}};

        auto result = parseJson<BinaryAnalogLoaderOptions>(json_obj);
        REQUIRE(result);
        REQUIRE(validate(result.value()).has_value());
    }

    SECTION("Zero stride should fail") {
        nlohmann::json const json_obj = {
                {"filepath", "test.bin"},
                {"stride", 0}};

        auto result = parseJson<BinaryAnalogLoaderOptions>(json_obj);
        REQUIRE(result);
        REQUIRE(validate(result.value()).has_value());
    }

    SECTION("Invalid binary_data_type should fail") {
        nlohmann::json const json_obj = {
                {"filepath", "test.bin"},
                {"binary_data_type", "invalid_type"}};

        auto result = parseJson<BinaryAnalogLoaderOptions>(json_obj);
        REQUIRE(result);
        REQUIRE(validate(result.value()).has_value());
    }

    SECTION("Valid binary_data_type types should pass") {
        std::vector<std::string> const valid_types = {"int16", "float32", "int8", "uint16", "float64"};

        for (auto const & type: valid_types) {
            nlohmann::json const json_obj = {
                    {"filepath", "test.bin"},
                    {"binary_data_type", type}};

            auto result = parseJson<BinaryAnalogLoaderOptions>(json_obj);
            REQUIRE(result);
            REQUIRE_FALSE(validate(result.value()).has_value());
            REQUIRE(result.value().binary_data_type == type);
        }
    }
}

TEST_CASE("BinaryAnalogLoaderOptions - Serialization Round-trip", "[reflection][analog][binary]") {
    // Create JSON directly with all fields
    nlohmann::json json_obj = {
            {"filepath", "roundtrip.bin"},
            {"parent_dir", "/test"},
            {"header_size", 512},
            {"num_channels", 8},
            {"use_memory_mapped", true},
            {"offset", 200},
            {"stride", 4},
            {"binary_data_type", "float32"},
            {"scale_factor", 2.5f},
            {"offset_value", 1.5f},
            {"num_samples", 5000}};

    // Parse
    auto result = parseJson<BinaryAnalogLoaderOptions>(json_obj);
    REQUIRE(result);

    auto original = result.value();

    // Serialize back
    auto json_roundtrip = toJson(original);

    // Parse again
    auto result2 = parseJson<BinaryAnalogLoaderOptions>(json_roundtrip);
    REQUIRE(result2);

    auto parsed = result2.value();
    REQUIRE(parsed.filepath == original.filepath);
    REQUIRE(parsed.parent_dir == original.parent_dir);
    REQUIRE(parsed.header_size == original.header_size);
    REQUIRE(parsed.num_channels == original.num_channels);
    REQUIRE(parsed.use_memory_mapped == original.use_memory_mapped);
    REQUIRE(parsed.offset == original.offset);
    REQUIRE(parsed.stride == original.stride);
    REQUIRE(parsed.binary_data_type == original.binary_data_type);
    REQUIRE(parsed.scale_factor == original.scale_factor);
    REQUIRE(parsed.offset_value == original.offset_value);
    REQUIRE(parsed.num_samples == original.num_samples);
}


TEST_CASE("CSVAnalogLoaderOptions - Basic Parsing", "[reflection][analog][csv]") {
    nlohmann::json json_obj = {
            {"filepath", "test.csv"},
            {"delimiter", ";"},
            {"has_header", true},
            {"single_column_format", false},
            {"time_column", 1},
            {"data_column", 2}};

    auto result = parseJson<CSVAnalogLoaderOptions>(json_obj);

    REQUIRE(result);

    auto const opts = result.value();
    REQUIRE(opts.filepath == "test.csv");
    REQUIRE(opts.delimiter == ";");
    REQUIRE(opts.has_header == true);
    REQUIRE(opts.single_column_format == false);
    REQUIRE(opts.time_column == 1);
    REQUIRE(opts.data_column == 2);
}

TEST_CASE("CSVAnalogLoaderOptions - Default Values", "[reflection][analog][csv]") {
    nlohmann::json const json_obj = {
            {"filepath", "minimal.csv"}};

    auto result = parseJson<CSVAnalogLoaderOptions>(json_obj);

    REQUIRE(result);

    auto const opts = result.value();
    REQUIRE(opts.filepath == "minimal.csv");
    REQUIRE(opts.delimiter == ",");
    REQUIRE(opts.has_header == false);
    REQUIRE(opts.single_column_format == true);
    REQUIRE(opts.time_column == 0);
    REQUIRE(opts.data_column == 1);
}

TEST_CASE("CSVAnalogLoaderOptions - Validation", "[reflection][analog][csv]") {
    SECTION("Negative time_column should fail") {
        nlohmann::json const json_obj = {
                {"filepath", "test.csv"},
                {"time_column", -1}};

        auto result = parseJson<CSVAnalogLoaderOptions>(json_obj);
        REQUIRE(result);
        REQUIRE(validate(result.value()).has_value());
    }

    SECTION("Negative data_column should fail") {
        nlohmann::json const json_obj = {
                {"filepath", "test.csv"},
                {"data_column", -5}};

        auto result = parseJson<CSVAnalogLoaderOptions>(json_obj);
        REQUIRE(result);
        REQUIRE(validate(result.value()).has_value());
    }

    SECTION("Empty delimiter should fail") {
        nlohmann::json const json_obj = {
                {"filepath", "test.csv"},
                {"delimiter", ""}};

        auto result = parseJson<CSVAnalogLoaderOptions>(json_obj);
        REQUIRE(result);
        REQUIRE(validate(result.value()).has_value());
    }
}

TEST_CASE("CSVAnalogLoaderOptions - Serialization Round-trip", "[reflection][analog][csv]") {
    CSVAnalogLoaderOptions original;
    original.filepath = "roundtrip.csv";
    original.delimiter = "\t";
    original.has_header = true;
    original.single_column_format = false;
    original.time_column = 3;
    original.data_column = 5;

    // Serialize
    auto json_obj = toJson(original);

    // Deserialize
    auto result = parseJson<CSVAnalogLoaderOptions>(json_obj);
    REQUIRE(result);

    auto const parsed = result.value();
    REQUIRE(parsed.filepath == original.filepath);
    REQUIRE(parsed.delimiter == original.delimiter);
    REQUIRE(parsed.has_header == original.has_header);
    REQUIRE(parsed.single_column_format == original.single_column_format);
    REQUIRE(parsed.time_column == original.time_column);
    REQUIRE(parsed.data_column == original.data_column);
}


// Note: Schema generation doesn't work with custom validators yet
// TODO: Implement to_schema() for ValidDataType once reflect-cpp pattern is clearer
/*
TEST_CASE("JSON Schema Generation", "[reflection][analog][schema]") {
    SECTION("BinaryAnalogLoaderOptions schema") {
        auto schema = generateSchema<BinaryAnalogLoaderOptions>();
        
        REQUIRE_FALSE(schema.empty());
        
        // Schema should contain field names
        REQUIRE_THAT(schema, ContainsSubstring("filename"));
        REQUIRE_THAT(schema, ContainsSubstring("header_size"));
        REQUIRE_THAT(schema, ContainsSubstring("num_channels"));
        REQUIRE_THAT(schema, ContainsSubstring("data_type"));
    }
    
    SECTION("CSVAnalogLoaderOptions schema") {
        auto schema = generateSchema<CSVAnalogLoaderOptions>();
        
        REQUIRE_FALSE(schema.empty());
        
        // Schema should contain field names
        REQUIRE_THAT(schema, ContainsSubstring("filepath"));
        REQUIRE_THAT(schema, ContainsSubstring("delimiter"));
        REQUIRE_THAT(schema, ContainsSubstring("time_column"));
        REQUIRE_THAT(schema, ContainsSubstring("data_column"));
    }
}
*/
