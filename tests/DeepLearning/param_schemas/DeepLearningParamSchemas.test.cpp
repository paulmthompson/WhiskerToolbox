/// @file DeepLearningParamSchemas.test.cpp
/// @brief Tests for memory-frame parameter schemas and tagged unions.

#include <catch2/catch_test_macros.hpp>

#include "DeepLearning/bindings/BindingParamSchemas.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

#include <rfl/json.hpp>

TEST_CASE("StaticInputSourceVariant schema extraction",
          "[dl_bindings][param_schema][static_source]") {
    struct Wrapper {
        dl::StaticInputSourceVariant source = dl::DataManagerStaticSource{};
    };

    auto schema = parameter_schema::detail::extractParameterSchema<Wrapper>(
            parameter_schema::detail::NoUIHints);
    REQUIRE(schema.fields.size() == 1);

    auto * f = schema.field("source");
    REQUIRE(f != nullptr);
    CHECK(f->is_variant);
    CHECK(f->variant_discriminator == "static_source");
    REQUIRE(f->variant_alternatives.size() == 2);
}

TEST_CASE("StaticInputSourceVariant JSON round-trip",
          "[dl_bindings][param_schema][static_source][roundtrip]") {
    dl::StaticInputSourceVariant var{
            dl::DataManagerStaticSource{.data_key = "media/video", .time_offset = -5}};
    auto json = rfl::json::write(var);
    auto result = rfl::json::read<dl::StaticInputSourceVariant>(json);
    REQUIRE(result);
}

TEST_CASE("RecurrentInitVariant schema extraction",
          "[dl_bindings][param_schema][recurrent_init]") {
    struct Wrapper {
        dl::RecurrentInitVariant init = dl::ZerosInit{};
    };

    auto schema = parameter_schema::detail::extractParameterSchema<Wrapper>(
            parameter_schema::detail::NoUIHints);
    auto * f = schema.field("init");
    REQUIRE(f != nullptr);
    CHECK(f->is_variant);
    CHECK(f->variant_discriminator == "init_mode");
    REQUIRE(f->variant_alternatives.size() == 3);
}

TEST_CASE("RecurrentInitVariant JSON round-trip",
          "[dl_bindings][param_schema][recurrent_init][roundtrip]") {
    dl::RecurrentInitVariant var{dl::StaticCaptureInit{
            .data_key = "media/video_1",
            .frame = 10}};
    auto json = rfl::json::write(var);
    auto result = rfl::json::read<dl::RecurrentInitVariant>(json);
    REQUIRE(result);
}

TEST_CASE("MemoryFrameBinding JSON round-trip",
          "[dl_bindings][param_schema][memory_frame][roundtrip]") {
    dl::MemoryFrameBinding binding;
    binding.slot_name = "memory_masks";
    binding.memory_index = 0;
    binding.frame = dl::RecurrentFrameSource{
            .output_slot_name = "mask_out",
            .init = dl::ZerosInit{}};

    auto json = rfl::json::write(binding);
    auto result = rfl::json::read<dl::MemoryFrameBinding>(json);
    REQUIRE(result);
    CHECK(result.value().slot_name == "memory_masks");
    CHECK(dl::recurrentOutputSlot(result.value()) == "mask_out");
}

TEST_CASE("StaticFrameSourceForm UIHints annotate source field",
          "[dl_bindings][param_schema][uihints]") {
    auto schema = dl::getStaticFrameSourceFormSchema();
    auto * f = schema.field("source");
    REQUIRE(f != nullptr);
    CHECK(f->display_name == "Source");
    REQUIRE(f->variant_alternatives.size() == 2);
    CHECK(f->variant_alternatives[0].schema->field("data_key")->display_name == "Data Source");
    CHECK(f->variant_alternatives[1].schema->field("bank_entry_id")->display_name == "Bank Entry");
}

TEST_CASE("RecurrentFrameSourceForm UIHints annotate init field",
          "[dl_bindings][param_schema][uihints]") {
    auto schema = dl::getRecurrentFrameSourceFormSchema();
    auto * f = schema.field("init");
    REQUIRE(f != nullptr);
    CHECK(f->display_name == "Init Mode");
    REQUIRE(f->variant_alternatives.size() == 3);
    CHECK(f->variant_alternatives[1].schema->field("data_key")->dynamic_combo);
}
