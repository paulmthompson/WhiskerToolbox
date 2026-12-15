/**
 * @file spike2_python_loader.test.cpp
 * @brief Tests for Spike2PythonFormatLoader payload conversion.
 */

#include "IO/formats/Spike2/Spike2PythonFormatLoader.hpp"
#include "IO/formats/Spike2/Spike2PythonFormatLoader_Schema.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "PythonEngine.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <ranges>
#include <variant>

namespace {

PythonEngine & engine() {
    static PythonEngine eng;
    return eng;
}

std::string helperPath() {
    return (std::filesystem::current_path() / "resources" / "python").string();
}

};// namespace

TEST_CASE("Spike2PythonFormatLoader converts fake analog payload", "[io][spike2]") {
    Spike2PythonFormatLoader const loader(engine());
    auto config = nlohmann::json{
            {"python_helper_path", helperPath()},
            {"channel", 0},
            {"fake_payload", {
                                     {"analog", {{{"name", "Breath_raw"}, {"times", {10, 12, 14}}, {"values", {1.5, 2.5, 3.5}}}}},
                             }}};

    auto result = loader.loadBatch("fake.smrx", DM_DataType::Analog, config);

    INFO(result.error_message);
    REQUIRE(result.success);
    REQUIRE(result.results.size() == 1);
    REQUIRE(result.results.front().name == "Breath_raw");

    auto analog = std::get<std::shared_ptr<AnalogTimeSeries>>(result.results.front().data);
    REQUIRE(analog->getNumSamples() == 3);
    auto samples = analog->view();
    REQUIRE((*std::ranges::next(samples.begin(), 0)).time() == TimeFrameIndex{10});
    REQUIRE((*std::ranges::next(samples.begin(), 2)).time() == TimeFrameIndex{14});
}

TEST_CASE("Spike2PythonFormatLoader converts fake digital event payload", "[io][spike2]") {
    Spike2PythonFormatLoader const loader(engine());
    auto config = nlohmann::json{
            {"python_helper_path", helperPath()},
            {"channel", 0},
            {"fake_payload", {
                                     {"events", {{{"name", "Frame_start"}, {"times", {3, 8, 13}}}}},
                             }}};

    auto result = loader.loadBatch("fake.smrx", DM_DataType::DigitalEvent, config);

    INFO(result.error_message);
    REQUIRE(result.success);
    REQUIRE(result.results.size() == 1);
    REQUIRE(result.results.front().name == "Frame_start");

    auto events = std::get<std::shared_ptr<DigitalEventSeries>>(result.results.front().data);
    REQUIRE(events->size() == 3);
    REQUIRE(events->getStoredEvent(0) == TimeFrameIndex{3});
    REQUIRE(events->getStoredEvent(2) == TimeFrameIndex{13});
}

TEST_CASE("Spike2PythonFormatLoader derives digital intervals from channel threshold config", "[io][spike2]") {
    Spike2PythonFormatLoader const loader(engine());
    auto config = nlohmann::json{
            {"python_helper_path", helperPath()},
            {"fake_payload",
             {{"analog",
               {{{"name", "Camera_raw"},
                 {"title", "Camera"},
                 {"channel", 0},
                 {"times", {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}},
                 {"values", {0.1, 0.1, 3.2, 3.2, 3.2, 0.1, 0.1, 3.2, 3.2, 0.1}}}}}}},
            {"channel", 0},
            {"threshold", 1.0}};

    auto interval_result = loader.loadBatch("fake.smrx", DM_DataType::DigitalInterval, config);
    INFO(interval_result.error_message);
    REQUIRE(interval_result.success);
    REQUIRE(interval_result.results.size() == 1);
    REQUIRE(interval_result.results.front().name == "Camera_interval");

    auto intervals = std::get<std::shared_ptr<DigitalIntervalSeries>>(interval_result.results.front().data);
    REQUIRE(intervals->size() == 2);
    REQUIRE(intervals->getStoredInterval(0).start == TimeFrameIndex{2});
    REQUIRE(intervals->getStoredInterval(0).end == TimeFrameIndex{4});
    REQUIRE(intervals->getStoredInterval(1).start == TimeFrameIndex{7});
    REQUIRE(intervals->getStoredInterval(1).end == TimeFrameIndex{8});
}

TEST_CASE("Spike2PythonFormatLoader derives digital events from channel threshold config", "[io][spike2]") {
    Spike2PythonFormatLoader const loader(engine());
    auto config = nlohmann::json{
            {"python_helper_path", helperPath()},
            {"fake_payload",
             {{"analog",
               {{{"name", "Camera_raw"},
                 {"title", "Camera"},
                 {"channel", 0},
                 {"times", {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}},
                 {"values", {0.1, 0.1, 3.2, 3.2, 3.2, 0.1, 0.1, 3.2, 3.2, 0.1}}}}}}},
            {"channel", 0},
            {"threshold", 1.0},
            {"processing", {{"invert", false}, {"subtract_mean", false}}}};

    auto result = loader.loadBatch("fake.smrx", DM_DataType::DigitalEvent, config);

    INFO(result.error_message);
    REQUIRE(result.success);
    REQUIRE(result.results.size() == 1);

    auto events = std::get<std::shared_ptr<DigitalEventSeries>>(result.results.front().data);
    REQUIRE(events->size() == 2);
    REQUIRE(events->getStoredEvent(0) == TimeFrameIndex{2});
    REQUIRE(events->getStoredEvent(1) == TimeFrameIndex{7});
}

TEST_CASE("Spike2PythonFormatLoader converts fake interval payload", "[io][spike2]") {
    Spike2PythonFormatLoader const loader(engine());
    auto config = nlohmann::json{
            {"python_helper_path", helperPath()},
            {"channel", 0},
            {"fake_payload", {
                                     {"intervals", {{{"name", "US_start_stop"}, {"starts", {20, 40}}, {"ends", {25, 45}}}}},
                             }}};

    auto result = loader.loadBatch("fake.smrx", DM_DataType::DigitalInterval, config);

    INFO(result.error_message);
    REQUIRE(result.success);
    REQUIRE(result.results.size() == 1);
    REQUIRE(result.results.front().name == "US_start_stop");

    auto intervals = std::get<std::shared_ptr<DigitalIntervalSeries>>(result.results.front().data);
    REQUIRE(intervals->size() == 2);
    REQUIRE(intervals->getStoredInterval(0).start == TimeFrameIndex{20});
    REQUIRE(intervals->getStoredInterval(1).end == TimeFrameIndex{45});
}

TEST_CASE("Spike2PythonFormatLoader schemas are annotated", "[io][spike2]") {
    Spike2PythonFormatLoader const loader(engine());

    SECTION("Spike2SonPyLoadFormat via getLoaderInfo") {
        auto infos = loader.getLoaderInfo();
        REQUIRE(infos.size() == 3);

        for (auto const & info: infos) {
            CHECK(info.format == "spike2");
            CHECK(info.supports_batch);
            CHECK_FALSE(info.is_directory);
            CHECK(info.file_filter.find("*.smr") != std::string::npos);

            // Path-free: 3 fields (channel, processing, threshold) — no filepath
            REQUIRE(info.schema.fields.size() == 3);
            CHECK(info.schema.field("filepath") == nullptr);
            for (auto const & field: info.schema.fields) {
                INFO("Checking tooltip for field: " << field.name);
                CHECK_FALSE(field.tooltip.empty());
            }

            auto const * channel = info.schema.field("channel");
            REQUIRE(channel != nullptr);
            CHECK(channel->is_optional);
            CHECK(channel->type_name == "int");
            CHECK(channel->min_value == std::optional<double>{0.0});

            // processing renders natively via nested_schema
            auto const * processing = info.schema.field("processing");
            REQUIRE(processing != nullptr);
            CHECK(processing->type_name == "struct");
            REQUIRE(processing->nested_schema.get() != nullptr);
            REQUIRE(processing->nested_schema->fields.size() == 2);
            for (auto const & nested: processing->nested_schema->fields) {
                INFO("Checking nested tooltip for field: " << nested.name);
                CHECK_FALSE(nested.tooltip.empty());
            }

            auto const * threshold = info.schema.field("threshold");
            REQUIRE(threshold != nullptr);
            CHECK(threshold->is_optional);
            CHECK(threshold->type_name == "float");
        }
    }

    SECTION("Spike2SonPyLoadFormat rejects invalid options before invoking Python") {
        auto const neg_channel = loader.loadBatch(
                "fake.smrx", DM_DataType::Analog,
                nlohmann::json{{"channel", -1}});
        CHECK_FALSE(neg_channel.success);

        auto const bad_processing = loader.loadBatch(
                "fake.smrx", DM_DataType::Analog,
                nlohmann::json{{"channel", 0}, {"processing", "not_an_object"}});
        CHECK_FALSE(bad_processing.success);
    }

    SECTION("Spike2SonPyLoadFormat dry-run validateLoadConfig and validateSaveConfig") {
        CHECK_FALSE(loader.validateLoadConfig(
                                  "spike2", DM_DataType::Analog,
                                  nlohmann::json{{"channel", 0}})
                            .has_value());
        CHECK(loader.validateLoadConfig(
                            "spike2", DM_DataType::Analog,
                            nlohmann::json{{"channel", -1}})
                      .has_value());
        CHECK(loader.validateLoadConfig(
                            "spike2", DM_DataType::Analog,
                            nlohmann::json{{"channel", 0}, {"processing", "not_an_object"}})
                      .has_value());
        CHECK(loader.validateLoadConfig(
                            "spike2", DM_DataType::Points, nlohmann::json::object())
                      .has_value());
        CHECK(loader.validateSaveConfig(
                            "spike2", DM_DataType::Analog, nlohmann::json::object())
                      .has_value());
    }

    SECTION("Spike2ProcessingOptions schema factory") {
        auto const schema = getSpike2ProcessingOptionsSchema();
        REQUIRE(schema.fields.size() == 2);
        for (auto const & field: schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
    }
}
