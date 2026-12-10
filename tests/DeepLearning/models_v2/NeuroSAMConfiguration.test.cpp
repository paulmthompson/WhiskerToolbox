/**
 * @file NeuroSAMConfiguration.test.cpp
 * @brief Unit tests for NeuroSAMModelParams, schema hints, and ModelRegistry configuration hooks.
 */

#include <catch2/catch_test_macros.hpp>

#include "models_v2/neurosam/NeuroSAMConfiguration.hpp"
#include "models_v2/neurosam/NeuroSAMModel.hpp"
#include "models_v2/neurosam/NeuroSAMModelParams.hpp"
#include "models_v2/neurosam/NeuroSAMParamSchemas.hpp"
#include "registry/ModelRegistry.hpp"

#include "ParameterSchema/ExtractParameterSchema.hpp"

#include <rfl/json.hpp>

TEST_CASE("NeuroSAMModelParams schema extraction and UI hints",
          "[dl][neurosam][configuration]") {
    auto const schema =
            parameter_schema::detail::extractParameterSchema<dl::NeuroSAMModelParams>(
                    dl::annotateNeuroSAMModelSchema);
    REQUIRE(schema.fields.size() == 1);

    auto const * cache_field = schema.field("cache_memory_embeddings");
    REQUIRE(cache_field != nullptr);
    CHECK(cache_field->display_name == "Cache Memory & Query Embeddings");
    CHECK_FALSE(cache_field->tooltip.empty());
}

TEST_CASE("NeuroSAMModelParams JSON round-trip and defaults",
          "[dl][neurosam][configuration][roundtrip]") {
    dl::NeuroSAMModelParams const defaults;
    CHECK_FALSE(defaults.cache_memory_embeddings);

    dl::NeuroSAMModelParams enabled;
    enabled.cache_memory_embeddings = true;

    auto const json = rfl::json::write(enabled);
    auto const parsed = rfl::json::read<dl::NeuroSAMModelParams>(json);
    REQUIRE(parsed);
    CHECK(parsed.value().cache_memory_embeddings);
}

TEST_CASE("neurosamConfigurationComplete is always true",
          "[dl][neurosam][configuration]") {
    dl::NeuroSAMModelParams params;
    CHECK(dl::neurosamConfigurationComplete(params));

    params.cache_memory_embeddings = true;
    CHECK(dl::neurosamConfigurationComplete(params));
}

TEST_CASE("applyNeuroSAMConfiguration updates NeuroSAMModel flag",
          "[dl][neurosam][configuration]") {
    dl::NeuroSAMModel model;
    CHECK_FALSE(model.cacheMemoryEmbeddings());

    dl::NeuroSAMModelParams params;
    params.cache_memory_embeddings = true;
    dl::applyNeuroSAMConfiguration(model, params);
    CHECK(model.cacheMemoryEmbeddings());

    params.cache_memory_embeddings = false;
    dl::applyNeuroSAMConfiguration(model, params);
    CHECK_FALSE(model.cacheMemoryEmbeddings());
}

TEST_CASE("neurosam form/stored JSON helpers normalize missing fields",
          "[dl][neurosam][configuration]") {
    auto const normalized = dl::neurosamFormJsonFromStored("{}");
    auto const parsed = rfl::json::read<dl::NeuroSAMModelParams>(normalized);
    REQUIRE(parsed);
    CHECK_FALSE(parsed.value().cache_memory_embeddings);

    auto const stored = dl::neurosamStoredJsonFromForm(
            R"({"cache_memory_embeddings":true})", false);
    auto const parsed_stored = rfl::json::read<dl::NeuroSAMModelParams>(stored);
    REQUIRE(parsed_stored);
    CHECK(parsed_stored.value().cache_memory_embeddings);
}

TEST_CASE("ModelRegistry neurosam exposes configuration hooks without blocking completeness",
          "[NeuroSAMModel][ModelRegistry][configuration]") {
    auto const & reg = dl::ModelRegistry::instance();

    REQUIRE(reg.hasModel("neurosam"));
    CHECK(reg.hasConfiguration("neurosam"));

    auto const schema = reg.getConfigurationSchema("neurosam");
    REQUIRE(schema.has_value());
    if (!schema.has_value()) {
        return;
    }
    CHECK(schema->field("cache_memory_embeddings") != nullptr);

    auto const default_json = reg.defaultConfigurationJson("neurosam");
    CHECK_FALSE(default_json.empty());
    CHECK(reg.configurationComplete("neurosam", default_json));
    CHECK(reg.configurationComplete("neurosam", "{}"));

    auto model = reg.create("neurosam");
    REQUIRE(model != nullptr);
    auto * typed = dynamic_cast<dl::NeuroSAMModel *>(model.get());
    REQUIRE(typed != nullptr);
    CHECK_FALSE(typed->cacheMemoryEmbeddings());

    reg.applyConfiguration(
            "neurosam",
            *model,
            R"({"cache_memory_embeddings":true})");
    CHECK(typed->cacheMemoryEmbeddings());
}
