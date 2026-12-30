/**
 * @file TensorDesignBuilder.cpp
 * @brief Implementation of lazy-column tensor building from design JSON.
 */

#include "TensorDesignBuilder.hpp"

#include "DataManager/DataManager.hpp"
#include "DataManager/utils/TimeIndexExtractor.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TensorDesign/ColumnRecipePresetRegistry.hpp"
#include "TensorDesign/CompiledTensorDesignPlan.hpp"
#include "TensorDesign/DesignPresetRegistry.hpp"
#include "TensorDesign/detail/CompiledDesignCore.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TransformsV2/core/DataManagerIntegration.hpp"
#include "TransformsV2/core/TensorColumnBuilders.hpp"
#include "TransformsV2/core/TransformCouplingCatalog.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"

#include <nlohmann/json.hpp>
#include <rfl/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Neuralyzer::TensorDesign {

namespace {

using Neuralyzer::TensorBuilders::buildIntervalPropertyProvider;
using Neuralyzer::TensorBuilders::buildInvalidationWiringFnForColumnEntities;
using Neuralyzer::TensorBuilders::buildProviderFromRecipe;
using Neuralyzer::TensorBuilders::ColumnRecipe;
using Neuralyzer::TensorBuilders::IntervalProperty;

[[nodiscard]] std::optional<RowType> parseRowType(std::string const & row_type_str) {
    if (row_type_str == "interval") {
        return RowType::Interval;
    }
    if (row_type_str == "timestamp") {
        return RowType::Timestamp;
    }
    if (row_type_str == "ordinal") {
        return RowType::Ordinal;
    }
    if (row_type_str == "derived_from_source") {
        return RowType::DerivedFromSource;
    }
    if (row_type_str == "timeframe") {
        return RowType::TimeFrame;
    }
    if (row_type_str == "none") {
        return RowType::None;
    }
    return std::nullopt;
}

[[nodiscard]] char const * rowTypeToString(RowType row_type) {
    switch (row_type) {
        case RowType::Interval:
            return "interval";
        case RowType::Timestamp:
            return "timestamp";
        case RowType::Ordinal:
            return "ordinal";
        case RowType::DerivedFromSource:
            return "derived_from_source";
        case RowType::TimeFrame:
            return "timeframe";
        case RowType::None:
            return "none";
    }
    return "none";
}

[[nodiscard]] std::optional<IntervalProperty> parseIntervalProperty(
        std::string const & prop) {
    if (prop == "start") {
        return IntervalProperty::Start;
    }
    if (prop == "end") {
        return IntervalProperty::End;
    }
    if (prop == "duration") {
        return IntervalProperty::Duration;
    }
    return std::nullopt;
}

[[nodiscard]] char const * intervalPropertyToString(IntervalProperty property) {
    switch (property) {
        case IntervalProperty::Start:
            return "start";
        case IntervalProperty::End:
            return "end";
        case IntervalProperty::Duration:
            return "duration";
    }
    return "start";
}

[[nodiscard]] std::optional<ColumnRecipe> parseColumnRecipe(nlohmann::json const & col) {
    if (!col.is_object()) {
        return std::nullopt;
    }
    ColumnRecipe recipe;
    if (col.contains("name")) {
        if (!col["name"].is_string()) {
            spdlog::error("TensorDesign: column name must be a string");
            return std::nullopt;
        }
        recipe.column_name = col["name"].get<std::string>();
    }
    if (col.contains("source_key")) {
        if (!col["source_key"].is_string()) {
            spdlog::error("TensorDesign: column source_key must be a string");
            return std::nullopt;
        }
        recipe.source_key = col["source_key"].get<std::string>();
    }
    if (col.contains("pipeline_json")) {
        if (!col["pipeline_json"].is_string()) {
            spdlog::error("TensorDesign: column pipeline_json must be a string");
            return std::nullopt;
        }
        recipe.pipeline_json = col["pipeline_json"].get<std::string>();
    }
    if (col.contains("row_pipeline_json")) {
        if (!col["row_pipeline_json"].is_string()) {
            spdlog::error("TensorDesign: column row_pipeline_json must be a string");
            return std::nullopt;
        }
        recipe.row_pipeline_json = col["row_pipeline_json"].get<std::string>();
    }

    if (col.contains("pipeline_value_bindings")) {
        if (!col["pipeline_value_bindings"].is_array()) {
            spdlog::error("TensorDesign: pipeline_value_bindings must be an array");
            return std::nullopt;
        }
        for (auto const & binding_json: col["pipeline_value_bindings"]) {
            if (!binding_json.is_object()) {
                spdlog::error("TensorDesign: pipeline_value_bindings entry must be an object");
                return std::nullopt;
            }
            Neuralyzer::TensorBuilders::PipelineValueBindingRecipe binding;
            if (binding_json.contains("source_key") && binding_json["source_key"].is_string()) {
                binding.source_key = binding_json["source_key"].get<std::string>();
            }
            if (binding_json.contains("source_pipeline_json") && binding_json["source_pipeline_json"].is_string()) {
                binding.source_pipeline_json = binding_json["source_pipeline_json"].get<std::string>();
            }
            if (binding_json.contains("store_key") && binding_json["store_key"].is_string()) {
                binding.store_key = binding_json["store_key"].get<std::string>();
            }
            recipe.pipeline_value_bindings.push_back(std::move(binding));
        }
    }

    if (col.contains("interval_property")) {
        if (!col["interval_property"].is_string()) {
            spdlog::error("TensorDesign: interval_property must be a string");
            return std::nullopt;
        }
        auto const prop = col["interval_property"].get<std::string>();
        auto const parsed = parseIntervalProperty(prop);
        if (!parsed.has_value()) {
            spdlog::error(
                    "TensorDesign: unknown interval_property '{}'", prop);
            return std::nullopt;
        }
        recipe.interval_property = parsed;
    }

    return recipe;
}

[[nodiscard]] nlohmann::json columnRecipeToJson(ColumnRecipe const & recipe) {
    nlohmann::json col;
    col["name"] = recipe.column_name;
    col["source_key"] = recipe.source_key;
    col["pipeline_json"] = recipe.pipeline_json;
    if (!recipe.row_pipeline_json.empty()) {
        col["row_pipeline_json"] = recipe.row_pipeline_json;
    }
    if (!recipe.pipeline_value_bindings.empty()) {
        nlohmann::json bindings = nlohmann::json::array();
        for (auto const & binding: recipe.pipeline_value_bindings) {
            nlohmann::json binding_json;
            binding_json["source_key"] = binding.source_key;
            binding_json["store_key"] = binding.store_key;
            if (!binding.source_pipeline_json.empty()) {
                binding_json["source_pipeline_json"] = binding.source_pipeline_json;
            }
            bindings.push_back(binding_json);
        }
        col["pipeline_value_bindings"] = bindings;
    }
    if (recipe.interval_property.has_value()) {
        col["interval_property"] = intervalPropertyToString(recipe.interval_property.value());
    }
    return col;
}

[[nodiscard]] std::optional<nlohmann::json> expandPresetColumns(nlohmann::json design_json) {
    if (!design_json.contains("columns") || !design_json["columns"].is_array()) {
        return design_json;
    }

    auto registry = createBuiltInColumnRecipePresetRegistry();
    nlohmann::json expanded_columns = nlohmann::json::array();
    for (auto const & col: design_json["columns"]) {
        if (!col.contains("preset")) {
            expanded_columns.push_back(col);
            continue;
        }

        auto const preset_id = col.value("preset", std::string{});
        if (preset_id.empty()) {
            spdlog::error("TensorDesign: preset column is missing preset id");
            return std::nullopt;
        }

        auto const parameters = col.value("parameters", nlohmann::json::object());
        auto expansion = registry.expandJson(preset_id, parameters);
        if (!expansion.has_value()) {
            spdlog::error("TensorDesign: failed to expand column preset '{}'", preset_id);
            return std::nullopt;
        }

        auto const row_modifier_id = col.value("row_modifier", std::string{});
        if (!row_modifier_id.empty()) {
            auto row_registry = Neuralyzer::TensorDesign::createBuiltInRowModifierRegistry();
            auto const * mod_desc = row_registry.find(row_modifier_id);
            if (!mod_desc) {
                spdlog::error("TensorDesign: unknown row_modifier '{}'", row_modifier_id);
                return std::nullopt;
            }
            auto args = Neuralyzer::TensorDesign::parseColumnRecipePresetArgs(parameters);
            if (!args) {
                spdlog::error("TensorDesign: failed to parse parameters for row_modifier '{}'", row_modifier_id);
                return std::nullopt;
            }
            if (row_modifier_id == "bind_interval_start" && args->binding_source_key.empty() &&
                design_json.contains("row_source") && design_json["row_source"].is_object()) {
                auto const & rs = design_json["row_source"];
                if (rs.contains("data_key") && rs["data_key"].is_string()) {
                    args->binding_source_key = rs["data_key"].get<std::string>();
                }
            }
            auto mod_exp = mod_desc->expand(*args);
            if (!mod_exp) {
                spdlog::error("TensorDesign: failed to expand row_modifier '{}'", row_modifier_id);
                return std::nullopt;
            }
            for (auto & recipe: expansion->columns) {
                if (!mod_exp->row_pipeline_json.empty()) {
                    recipe.row_pipeline_json = mod_exp->row_pipeline_json;
                }
                for (auto const & binding: mod_exp->pipeline_value_bindings) {
                    recipe.pipeline_value_bindings.push_back(binding);
                }
            }
        }

        for (auto const & recipe: expansion->columns) {
            expanded_columns.push_back(columnRecipeToJson(recipe));
        }
    }

    design_json["columns"] = std::move(expanded_columns);
    return design_json;
}

[[nodiscard]] std::optional<nlohmann::json> expandDesignPreset(nlohmann::json design_json) {
    if (!design_json.contains("preset")) {
        return design_json;
    }

    auto const preset_id = design_json.value("preset", std::string{});
    if (preset_id.empty()) {
        spdlog::error("TensorDesign: design preset is missing preset id");
        return std::nullopt;
    }

    auto registry = createBuiltInDesignPresetRegistry();
    auto const parameters = design_json.value("parameters", nlohmann::json::object());
    auto expansion = registry.expandJson(preset_id, parameters);
    if (!expansion.has_value()) {
        spdlog::error("TensorDesign: failed to expand design preset '{}'", preset_id);
        return std::nullopt;
    }

    nlohmann::json expanded_json =
            nlohmann::json::parse(serializeDesignJson(expansion->spec), nullptr, /*allow_exceptions=*/false);
    if (expanded_json.is_discarded() || !expanded_json.is_object()) {
        return std::nullopt;
    }
    if (design_json.contains("tensor_key")) {
        expanded_json["tensor_key"] = design_json["tensor_key"];
    }
    if (design_json.contains("output_time_key")) {
        expanded_json["output_time_key"] = design_json["output_time_key"];
    }
    return expanded_json;
}

struct RowBuildContext {
    std::shared_ptr<DigitalIntervalSeries const> intervals;
    std::shared_ptr<TimeIndexStorage> row_time_storage;
    std::shared_ptr<TimeFrame> row_time_frame;
    RowDescriptor row_desc = RowDescriptor::ordinal(0);
    std::size_t num_rows = 0;
};

[[nodiscard]] std::optional<RowBuildContext> buildRowContext(
        DataManager & dm,
        TensorDesignSpec const & spec) {
    if (spec.row_type == RowType::None) {
        spdlog::error("TensorDesign: row_type is none");
        return std::nullopt;
    }

    if (spec.columns.empty()) {
        spdlog::error("TensorDesign: no columns configured");
        return std::nullopt;
    }

    RowBuildContext ctx;

    if (spec.row_type == RowType::Interval) {
        auto const live_intervals = dm.getData<DigitalIntervalSeries>(spec.row_source_key);
        if (!live_intervals || live_intervals->size() == 0) {
            spdlog::error(
                    "TensorDesign: row source '{}' has no intervals",
                    spec.row_source_key);
            return std::nullopt;
        }
        ctx.num_rows = live_intervals->size();

        std::vector<TimeFrameInterval> tfi_intervals;
        tfi_intervals.reserve(ctx.num_rows);
        for (std::size_t i = 0; i < ctx.num_rows; ++i) {
            tfi_intervals.push_back(live_intervals->getStoredInterval(i));
        }

        auto row_tf = live_intervals->getTimeFrame();
        if (!row_tf) {
            auto const tk = dm.getTimeKey(spec.row_source_key);
            if (!tk.empty()) {
                row_tf = dm.getTime(tk);
            }
        }

        if (live_intervals->layout() == IntervalLayout::Disjoint) {
            auto detached = std::make_shared<DigitalIntervalSeries>(tfi_intervals);
            detached->setTimeFrame(row_tf);
            if (detached->size() == ctx.num_rows) {
                ctx.intervals = std::move(detached);
            } else {
                ctx.intervals = DigitalIntervalSeries::createOverlapping(tfi_intervals, row_tf);
            }
        } else {
            ctx.intervals = DigitalIntervalSeries::createOverlapping(tfi_intervals, row_tf);
        }

        ctx.row_time_frame = row_tf;
        ctx.row_desc = RowDescriptor::fromIntervals(
                std::move(tfi_intervals), std::move(row_tf));
        return ctx;
    }

    if (spec.row_type == RowType::Timestamp) {
        auto events = dm.getData<DigitalEventSeries>(spec.row_source_key);
        if (!events || events->size() == 0) {
            spdlog::error(
                    "TensorDesign: row source '{}' has no events",
                    spec.row_source_key);
            return std::nullopt;
        }
        ctx.num_rows = events->size();

        std::shared_ptr<TimeFrame> row_tf;
        std::vector<TimeFrameIndex> row_times;
        row_times.reserve(ctx.num_rows);
        if (events->storesRelativeTimes()) {
            for (std::size_t i = 0; i < ctx.num_rows; ++i) {
                row_times.emplace_back(events->getStoredRelativeEvent(i).getValue());
            }
        } else {
            row_tf = events->getTimeFrame();
            if (!row_tf) {
                auto const tk = dm.getTimeKey(spec.row_source_key);
                if (!tk.empty()) {
                    row_tf = dm.getTime(tk);
                }
            }
            for (std::size_t i = 0; i < ctx.num_rows; ++i) {
                row_times.push_back(events->getStoredEvent(i));
            }
        }

        ctx.row_time_storage = TimeIndexStorageFactory::createFromTimeIndices(std::move(row_times));
        ctx.row_time_frame = row_tf;
        ctx.row_desc = RowDescriptor::fromTimeIndices(
                ctx.row_time_storage, std::move(row_tf));
        return ctx;
    }

    if (spec.row_type == RowType::Ordinal) {
        spdlog::error("TensorDesign: ordinal row type is not yet supported");
        return std::nullopt;
    }

    if (spec.row_type == RowType::DerivedFromSource) {
        auto result = extractTimeIndices(dm, spec.row_source_key);
        if (result.empty()) {
            spdlog::error(
                    "TensorDesign: row source '{}' has no timestamps",
                    spec.row_source_key);
            return std::nullopt;
        }
        ctx.num_rows = result.indices.size();

        auto row_tf = std::move(result.time_frame);
        if (!row_tf) {
            auto const tk = dm.getTimeKey(spec.row_source_key);
            if (!tk.empty()) {
                row_tf = dm.getTime(tk);
            }
        }

        ctx.row_time_storage =
                TimeIndexStorageFactory::createFromTimeIndices(std::move(result.indices));
        ctx.row_time_frame = row_tf;
        ctx.row_desc = RowDescriptor::fromTimeIndices(
                ctx.row_time_storage, std::move(row_tf));
        return ctx;
    }

    if (spec.row_type == RowType::TimeFrame) {
        auto time_frame = dm.getTime(TimeKey(spec.row_time_key));
        if (!time_frame || time_frame->getTotalFrameCount() <= 0) {
            spdlog::error(
                    "TensorDesign: row TimeFrame '{}' is empty or not found",
                    spec.row_time_key);
            return std::nullopt;
        }

        ctx.num_rows = static_cast<std::size_t>(time_frame->getTotalFrameCount());
        ctx.row_time_storage = TimeIndexStorageFactory::createDenseFromZero(ctx.num_rows);
        ctx.row_time_frame = time_frame;
        ctx.row_desc = RowDescriptor::fromTimeIndices(
                ctx.row_time_storage, std::move(time_frame));
        return ctx;
    }

    spdlog::error("TensorDesign: unsupported row_type");
    return std::nullopt;
}

[[nodiscard]] std::expected<ColumnProviderFn, Neuralyzer::Transforms::V2::PipelineError>
buildColumnProvider(
        DataManager & dm,
        ColumnRecipe const & recipe,
        std::shared_ptr<TimeIndexStorage const> const & row_time_storage,
        std::shared_ptr<TimeFrame const> const & row_time_frame,
        std::shared_ptr<DigitalIntervalSeries const> const & intervals) {
    if (recipe.interval_property.has_value()) {
        return buildIntervalPropertyProvider(intervals, recipe.interval_property.value());
    }

    return buildProviderFromRecipe(
            dm, recipe, row_time_storage, row_time_frame, intervals);
}

}// namespace

std::optional<TensorDesignSpec> parseDesignJson(std::string const & json) {
    auto parsed_json = nlohmann::json::parse(json, nullptr, /*allow_exceptions=*/false);
    if (parsed_json.is_discarded() || !parsed_json.is_object()) {
        spdlog::error("TensorDesign: failed to parse design JSON object");
        return std::nullopt;
    }
    auto design_expanded_json = expandDesignPreset(std::move(parsed_json));
    if (!design_expanded_json.has_value()) {
        return std::nullopt;
    }
    auto const expanded_json = expandPresetColumns(std::move(design_expanded_json.value()));
    if (!expanded_json.has_value()) {
        return std::nullopt;
    }
    auto const & j = expanded_json.value();
    if (!j.is_object()) {
        spdlog::error("TensorDesign: expanded design JSON must be an object");
        return std::nullopt;
    }
    TensorDesignSpec spec;

    if (j.contains("tensor_key")) {
        if (!j["tensor_key"].is_string()) {
            spdlog::error("TensorDesign: tensor_key must be a string");
            return std::nullopt;
        }
        spec.tensor_key = j["tensor_key"].get<std::string>();
    }
    if (j.contains("output_time_key")) {
        if (!j["output_time_key"].is_string()) {
            spdlog::error("TensorDesign: output_time_key must be a string");
            return std::nullopt;
        }
        spec.output_time_key = j["output_time_key"].get<std::string>();
    }

    if (j.contains("row_source")) {
        if (!j["row_source"].is_object()) {
            spdlog::error("TensorDesign: row_source must be an object");
            return std::nullopt;
        }
        auto const & rs = j["row_source"];
        std::string const row_type_str =
                (rs.contains("row_type") && rs["row_type"].is_string())
                        ? rs["row_type"].get<std::string>()
                        : std::string{"none"};
        auto const parsed_row_type = parseRowType(row_type_str);
        if (!parsed_row_type.has_value()) {
            spdlog::error("TensorDesign: unknown row_type '{}'", row_type_str);
            return std::nullopt;
        }
        spec.row_type = parsed_row_type.value();
        if (rs.contains("data_key")) {
            if (!rs["data_key"].is_string()) {
                spdlog::error("TensorDesign: row_source.data_key must be a string");
                return std::nullopt;
            }
            spec.row_source_key = rs["data_key"].get<std::string>();
        }
        if (rs.contains("time_key")) {
            if (!rs["time_key"].is_string()) {
                spdlog::error("TensorDesign: row_source.time_key must be a string");
                return std::nullopt;
            }
            spec.row_time_key = rs["time_key"].get<std::string>();
        }
    }

    if (j.contains("columns") && j["columns"].is_array()) {
        for (auto const & col: j["columns"]) {
            if (!col.is_object()) {
                spdlog::error("TensorDesign: column entry must be an object");
                return std::nullopt;
            }
            auto const recipe = parseColumnRecipe(col);
            if (!recipe.has_value()) {
                return std::nullopt;
            }
            spec.columns.push_back(recipe.value());
        }
    }

    return spec;
}

std::string serializeDesignJson(TensorDesignSpec const & spec) {
    nlohmann::json j;

    if (!spec.tensor_key.empty()) {
        j["tensor_key"] = spec.tensor_key;
    }
    if (spec.output_time_key != "default") {
        j["output_time_key"] = spec.output_time_key;
    }

    nlohmann::json row_source;
    if (!spec.row_source_key.empty()) {
        row_source["data_key"] = spec.row_source_key;
    }
    if (!spec.row_time_key.empty()) {
        row_source["time_key"] = spec.row_time_key;
    }
    row_source["row_type"] = rowTypeToString(spec.row_type);
    j["row_source"] = std::move(row_source);

    nlohmann::json columns = nlohmann::json::array();
    for (auto const & recipe: spec.columns) {
        columns.push_back(columnRecipeToJson(recipe));
    }
    j["columns"] = std::move(columns);

    return j.dump(2);
}

std::optional<TensorData> buildTensor(DataManager & dm, TensorDesignSpec const & spec) {
    auto row_ctx = buildRowContext(dm, spec);
    if (!row_ctx.has_value()) {
        return std::nullopt;
    }

    std::vector<ColumnSource> column_sources;
    std::vector<std::vector<EntityId>> per_column_source_ids;
    column_sources.reserve(spec.columns.size());
    per_column_source_ids.reserve(spec.columns.size());

    for (auto const & recipe: spec.columns) {
        auto provider = buildColumnProvider(
                dm,
                recipe,
                row_ctx->row_time_storage,
                row_ctx->row_time_frame,
                row_ctx->intervals);
        if (!provider.has_value()) {
            spdlog::error(
                    "TensorDesign: failed to build column '{}': {}",
                    recipe.column_name,
                    Neuralyzer::Transforms::V2::formatPipelineError(provider.error()));
            return std::nullopt;
        }

        column_sources.push_back(ColumnSource{
                .name = recipe.column_name,
                .provider = std::move(*provider),
                .cache = {}});

        std::vector<EntityId> observed_ids;
        auto const add_unique_valid = [&observed_ids](EntityId id) {
            if (id.isValid() &&
                std::ranges::find(observed_ids, id) == observed_ids.end()) {
                observed_ids.push_back(id);
            }
        };
        if (!recipe.interval_property.has_value() && !recipe.source_key.empty()) {
            add_unique_valid(dm.resolveDataKey(recipe.source_key));
        }
        for (auto const & binding: recipe.pipeline_value_bindings) {
            if (!binding.source_key.empty()) {
                add_unique_valid(dm.resolveDataKey(binding.source_key));
            }
        }
        per_column_source_ids.push_back(std::move(observed_ids));
    }

    if (row_ctx->num_rows == 0 || column_sources.empty()) {
        spdlog::error("TensorDesign: cannot build empty tensor");
        return std::nullopt;
    }

    auto wiring = buildInvalidationWiringFnForColumnEntities(dm, per_column_source_ids);

    return TensorData::createFromLazyColumns(
            row_ctx->num_rows,
            std::move(column_sources),
            std::move(row_ctx->row_desc),
            wiring);
}

std::optional<TensorData> buildTensorFromDesignJson(
        DataManager & dm,
        std::string const & json) {
    auto const spec = parseDesignJson(json);
    if (!spec.has_value()) {
        return std::nullopt;
    }
    return buildTensor(dm, spec.value());
}

namespace {

[[nodiscard]] std::optional<TimeKey> tryRegisteredTimeKey(
        DataManager const & dm,
        std::string const & key_str) {
    if (key_str.empty()) {
        return std::nullopt;
    }
    TimeKey candidate(key_str);
    if (dm.getTime(candidate) != nullptr) {
        return candidate;
    }
    return std::nullopt;
}

[[nodiscard]] Neuralyzer::Entity::Lineage::CouplingStencil extractPipelineJsonStencil(
        std::string const & pipeline_json) {
    using namespace Neuralyzer::Entity::Lineage;
    if (pipeline_json.empty()) {
        return PointwiseCoupling{};
    }
    auto const parsed = nlohmann::json::parse(pipeline_json, nullptr, /*allow_exceptions=*/false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return PointwiseCoupling{};
    }
    if (parsed.contains("pre_reductions") && parsed["pre_reductions"].is_array() &&
        !parsed["pre_reductions"].empty()) {
        return GlobalMomentCoupling{.couples_all_times = true};
    }
    CouplingStencil composed{PointwiseCoupling{}};
    auto const & catalog = Neuralyzer::Transforms::V2::TransformCouplingCatalog::instance();
    if (parsed.contains("steps") && parsed["steps"].is_array()) {
        for (auto const & step: parsed["steps"]) {
            if (!step.is_object()) {
                continue;
            }
            std::string const name =
                    (step.contains("transform_name") && step["transform_name"].is_string())
                            ? step["transform_name"].get<std::string>()
                    : (step.contains("transform") && step["transform"].is_string())
                            ? step["transform"].get<std::string>()
                            : std::string{};
            if (name.empty()) {
                continue;
            }
            std::string params_str = "{}";
            if (step.contains("parameters") && step["parameters"].is_object()) {
                params_str = step["parameters"].dump();
            } else if (step.contains("params") && step["params"].is_object()) {
                params_str = step["params"].dump();
            }
            composed = Neuralyzer::Entity::Lineage::composeCouplingStencils(
                    composed, catalog.resolveStencil(name, params_str));
        }
    }
    return composed;
}

[[nodiscard]] Neuralyzer::Entity::Lineage::CouplingStencil computeTensorDesignStencil(
        TensorDesignSpec const & spec) {
    using namespace Neuralyzer::Entity::Lineage;
    CouplingStencil stencil = (spec.row_type == RowType::Interval)
                                      ? CouplingStencil{IntervalWindowCoupling{}}
                                      : CouplingStencil{PointwiseCoupling{}};
    for (auto const & col: spec.columns) {
        if (!col.pipeline_value_bindings.empty()) {
            return GlobalMomentCoupling{.couples_all_times = true};
        }
        stencil = Neuralyzer::Entity::Lineage::composeCouplingStencils(
                stencil, extractPipelineJsonStencil(col.pipeline_json));
        stencil = Neuralyzer::Entity::Lineage::composeCouplingStencils(
                stencil, extractPipelineJsonStencil(col.row_pipeline_json));
    }
    return stencil;
}

}// namespace

std::optional<TimeKey> resolveOutputTimeKey(
        DataManager & dm,
        TensorDesignSpec const & spec) {
    if (!spec.output_time_key.empty() && spec.output_time_key != "default") {
        if (auto const explicit_key = tryRegisteredTimeKey(dm, spec.output_time_key)) {
            return explicit_key;
        }
    }

    if (spec.row_type == RowType::TimeFrame) {
        if (auto const row_time_key = tryRegisteredTimeKey(dm, spec.row_time_key)) {
            return row_time_key;
        }
    } else if (spec.row_type != RowType::None && spec.row_type != RowType::Ordinal &&
               !spec.row_source_key.empty()) {
        auto const row_source_time_key = dm.getTimeKey(spec.row_source_key);
        if (!row_source_time_key.empty()) {
            if (auto const derived_key = tryRegisteredTimeKey(dm, row_source_time_key.str())) {
                return derived_key;
            }
        }
    }

    if (auto const time_key = tryRegisteredTimeKey(dm, "time")) {
        return time_key;
    }
    return tryRegisteredTimeKey(dm, "default");
}

bool registerDesignedTensor(
        DataManager & dm,
        std::shared_ptr<TensorData> tensor,
        TensorDesignSpec const & spec,
        TimeKey const & output_time_key) {
    if (!tensor || spec.tensor_key.empty()) {
        return false;
    }

    using namespace Neuralyzer::Entity::Lineage;
    using Neuralyzer::Transforms::V2::snapshotHostedClockVersion;
    using Neuralyzer::Transforms::V2::snapshotHostedContainerVersion;

    std::vector<OpInputEdge> input_edges;
    std::uint16_t mapping_input_slot = kAllElementInputSlots;
    VersionedEntityId row_clock_vid{};

    if (spec.row_type == RowType::TimeFrame) {
        row_clock_vid = snapshotHostedClockVersion(dm, TimeKey(spec.row_time_key));
        if (row_clock_vid.isValid()) {
            input_edges.push_back(OpInputEdge{
                    .source = row_clock_vid,
                    .kind = OpInputKind::TimeFrameClock,
                    .input_slot_idx = 0U});
        }
    } else if (!spec.row_source_key.empty()) {
        VersionedEntityId const row_vid = snapshotHostedContainerVersion(dm, spec.row_source_key);
        if (row_vid.isValid()) {
            input_edges.push_back(OpInputEdge{
                    .source = row_vid,
                    .kind = OpInputKind::DataContainer,
                    .input_slot_idx = 0U});
            mapping_input_slot = 0U;
        }
    }

    std::unordered_set<EntityId> extra_binding_ids;
    for (std::size_t c = 0U; c < spec.columns.size(); ++c) {
        auto const & recipe = spec.columns[c];
        auto const slot_idx = static_cast<std::uint16_t>(c + 1U);
        if (!recipe.interval_property.has_value() && !recipe.source_key.empty()) {
            VersionedEntityId const col_vid = snapshotHostedContainerVersion(dm, recipe.source_key);
            if (col_vid.isValid()) {
                input_edges.push_back(OpInputEdge{
                        .source = col_vid,
                        .kind = OpInputKind::DataContainer,
                        .input_slot_idx = slot_idx});
            }
        }
        for (auto const & binding: recipe.pipeline_value_bindings) {
            if (!binding.source_key.empty()) {
                VersionedEntityId const b_vid =
                        snapshotHostedContainerVersion(dm, binding.source_key);
                if (b_vid.isValid() && extra_binding_ids.insert(b_vid.id).second) {
                    input_edges.push_back(OpInputEdge{
                            .source = b_vid,
                            .kind = OpInputKind::DataContainer,
                            .input_slot_idx = slot_idx});
                }
            }
        }
    }

    VersionedEntityId const out_clock_vid = snapshotHostedClockVersion(dm, output_time_key);
    if (out_clock_vid.isValid() && out_clock_vid != row_clock_vid) {
        input_edges.push_back(OpInputEdge{
                .source = out_clock_vid,
                .kind = OpInputKind::TimeFrameClock,
                .input_slot_idx = 0U});
    }

    ContainerWriteResult const write_res = dm.writeData(
            spec.tensor_key,
            DataTypeVariant{tensor},
            output_time_key,
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::WholesaleReplacement,
                    .origin = ContainerOrigin::Derived});
    if (!write_res.ok()) {
        return false;
    }

    if (EntityRegistry * reg = dm.getEntityRegistry();
        reg != nullptr && tensor->containerIdentity().isBound()) {
        VersionedEntityId const target_vid{
                .id = tensor->containerId(),
                .version = tensor->version()};
        bool self_cycle = false;
        for (OpInputEdge const & edge: input_edges) {
            if (edge.kind != OpInputKind::ConditionFactor && edge.source == target_vid) {
                self_cycle = true;
                break;
            }
        }
        if (!self_cycle) {
            static_cast<void>(reg->commitOpNode(OpNode{
                    .inputs = std::move(input_edges),
                    .outputs = {OpOutputEdge{
                            .target = target_vid,
                            .mapping = AffineBijection1To1{.element_count = tensor->numRows()},
                            .stencil = computeTensorDesignStencil(spec),
                            .mapping_input_slot = mapping_input_slot}},
                    .steps = {StepRecipe{
                            .operation_name = "TensorDesign",
                            .params_json = serializeDesignJson(spec)}}}));
        }
    }
    return true;
}

bool populateDataManager(DataManager & dm, TensorDesignSpec const & spec) {
    if (spec.tensor_key.empty()) {
        spdlog::error("TensorDesign: tensor_key is required to populate DataManager");
        return false;
    }

    auto const output_time_key = resolveOutputTimeKey(dm, spec);
    if (!output_time_key.has_value()) {
        spdlog::error(
                "TensorDesign: could not resolve output TimeKey for tensor '{}'",
                spec.tensor_key);
        return false;
    }

    auto tensor = buildTensor(dm, spec);
    if (!tensor.has_value()) {
        return false;
    }

    return registerDesignedTensor(
            dm,
            std::make_shared<TensorData>(std::move(tensor.value())),
            spec,
            output_time_key.value());
}

namespace {

[[nodiscard]] std::optional<nlohmann::json> expandDesignSpecJsonObject(nlohmann::json doc) {
    if (!doc.is_object()) {
        return std::nullopt;
    }
    if (doc.contains("preset")) {
        if (!doc["preset"].is_string()) {
            return std::nullopt;
        }
        std::string const preset_id = doc["preset"].get<std::string>();
        nlohmann::json const params = doc.value("parameters", nlohmann::json::object());
        auto const reg = createBuiltInDesignPresetRegistry();
        auto spec_opt = reg.expandJsonToDesignSpec(preset_id, params);
        if (!spec_opt.has_value()) {
            spdlog::error("TensorDesign: failed to expand design preset '{}'", preset_id);
            return std::nullopt;
        }
        if (doc.contains("tensor_key") && doc["tensor_key"].is_string()) {
            spec_opt->tensor_key = doc["tensor_key"].get<std::string>();
        }
        if (doc.contains("output_time_key") && doc["output_time_key"].is_string()) {
            spec_opt->output_time_key = doc["output_time_key"].get<std::string>();
        }
        nlohmann::json out = nlohmann::json::parse(
                serializeDesignSpecJson(*spec_opt), nullptr, /*allow_exceptions=*/false);
        return out.is_discarded() ? std::nullopt : std::optional<nlohmann::json>{std::move(out)};
    }

    if (doc.contains("columns") && doc["columns"].is_array()) {
        nlohmann::json expanded_cols = nlohmann::json::array();
        for (auto const & col: doc["columns"]) {
            if (!col.is_object()) {
                return std::nullopt;
            }
            if (!col.contains("preset")) {
                expanded_cols.push_back(col);
                continue;
            }
            if (!col["preset"].is_string()) {
                return std::nullopt;
            }
            std::string const preset_id = col["preset"].get<std::string>();
            std::string const mod_id = col.value("row_modifier", std::string{});
            nlohmann::json const params = col.value("parameters", nlohmann::json::object());
            auto cols = expandPresetJsonToColumnSpecs(preset_id, params, mod_id);
            if (!cols.has_value()) {
                spdlog::error("TensorDesign: failed to expand column preset '{}'", preset_id);
                return std::nullopt;
            }
            for (auto const & cspec: *cols) {
                nlohmann::json cjson = nlohmann::json::parse(
                        rfl::json::write(cspec), nullptr, /*allow_exceptions=*/false);
                if (cjson.is_discarded()) {
                    return std::nullopt;
                }
                expanded_cols.push_back(std::move(cjson));
            }
        }
        doc["columns"] = std::move(expanded_cols);
    }
    return doc;
}

[[nodiscard]] bool registerCompiledTensor(
        DataManager & dm,
        CompiledTensorDesignPlan const & plan,
        std::shared_ptr<TensorData> tensor,
        DesignSpec const & spec,
        TimeKey const & output_time_key) {
    if (!tensor || spec.tensor_key.empty()) {
        return false;
    }
    auto const prov = detail::getCompiledDesignCore(plan)->provenance;

    ContainerWriteResult const write_res = dm.writeData(
            spec.tensor_key,
            DataTypeVariant{tensor},
            output_time_key,
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::WholesaleReplacement,
                    .origin = ContainerOrigin::Derived});
    if (!write_res.ok()) {
        return false;
    }

    if (EntityRegistry * const reg = dm.getEntityRegistry();
        reg != nullptr && tensor->containerIdentity().isBound()) {
        using namespace Neuralyzer::Entity::Lineage;
        VersionedEntityId const target_vid{
                .id = tensor->containerId(),
                .version = tensor->version()};
        bool const self_cycle = std::ranges::any_of(prov.input_edges, [&](OpInputEdge const & e) {
            return e.kind != OpInputKind::ConditionFactor && e.source == target_vid;
        });
        if (!self_cycle) {
            static_cast<void>(reg->commitOpNode(OpNode{
                    .inputs = prov.input_edges,
                    .outputs = {OpOutputEdge{
                            .target = target_vid,
                            .mapping = prov.row_mapping,
                            .stencil = prov.composed_stencil,
                            .mapping_input_slot = prov.mapping_input_slot}},
                    .steps = {StepRecipe{
                            .operation_name = "TensorDesign",
                            .params_json = serializeDesignSpecJson(spec)}}}));
        }
    }
    return true;
}

}// namespace

std::optional<DesignSpec> parseAndExpandDesignSpecJson(std::string_view const json) {
    nlohmann::json parsed = nlohmann::json::parse(json, nullptr, /*allow_exceptions=*/false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        spdlog::error("TensorDesign: malformed DesignSpec JSON");
        return std::nullopt;
    }
    auto const expanded = expandDesignSpecJsonObject(std::move(parsed));
    if (!expanded.has_value()) {
        return std::nullopt;
    }
    auto res = parseDesignSpecJson(expanded->dump());
    if (!res.has_value()) {
        spdlog::error(
                "TensorDesign: failed to parse DesignSpec JSON: {}",
                Transforms::V2::formatPipelineError(res.error()));
        return std::nullopt;
    }
    return std::move(*res);
}

std::optional<TimeKey> resolveOutputTimeKey(DataManager const & dm, DesignSpec const & spec) {
    if (!spec.output_time_key.empty() && spec.output_time_key != "default") {
        if (auto const explicit_key = tryRegisteredTimeKey(dm, spec.output_time_key)) {
            return explicit_key;
        }
    }

    switch (spec.row_source.kind) {
        case RowSourceKind::TimeFrame:
            if (auto const tk = tryRegisteredTimeKey(dm, spec.row_source.time_key)) {
                return tk;
            }
            break;
        case RowSourceKind::DataContainer:
            if (!spec.row_source.data_key.empty()) {
                auto const src_tk = dm.getTimeKey(spec.row_source.data_key);
                if (!src_tk.empty()) {
                    if (auto const tk = tryRegisteredTimeKey(dm, src_tk.str())) {
                        return tk;
                    }
                }
            }
            break;
        case RowSourceKind::EntityGroup:
            if (EntityRegistry const * const reg = dm.getEntityRegistry(); reg != nullptr) {
                GroupId const gid{spec.row_source.group_id};
                auto const & groups = reg->groupManager();
                auto const desc = groups.getGroupDescriptor(gid);
                auto const members =
                        (desc.has_value() && desc->role == GroupRole::ContainerCohort)
                                ? groups.resolveLiveCohortContainers(gid, *reg)
                                : groups.getLiveEntitiesInGroup(gid, *reg);
                if (!members.empty()) {
                    ResolvedEntityRouting route{};
                    reg->resolveBatchRouting(std::span{&members.front(), 1U}, std::span{&route, 1U});
                    if (route.clock_entity_id.isValid()) {
                        if (auto const tk = tryRegisteredTimeKey(
                                    dm, reg->containerName(route.clock_entity_id))) {
                            return tk;
                        }
                    }
                }
            }
            break;
        case RowSourceKind::None:
            break;
    }

    if (auto const time_key = tryRegisteredTimeKey(dm, "time")) {
        return time_key;
    }
    return tryRegisteredTimeKey(dm, "default");
}

std::optional<TensorData> buildTensor(DataManager & dm, DesignSpec const & spec) {
    auto const plan = CompiledTensorDesignPlan::compile(dm, spec);
    if (!plan.has_value()) {
        spdlog::error(
                "TensorDesign: failed to compile DesignSpec: {}",
                Transforms::V2::formatPipelineError(plan.error()));
        return std::nullopt;
    }
    auto built = plan->buildLazy(dm);
    if (!built.has_value()) {
        spdlog::error(
                "TensorDesign: failed to build lazy TensorData: {}",
                Transforms::V2::formatPipelineError(built.error()));
        return std::nullopt;
    }
    return std::move(*built);
}

std::optional<TensorData> buildTensorFromDesignSpecJson(
        DataManager & dm,
        std::string_view const json) {
    auto const spec = parseAndExpandDesignSpecJson(json);
    if (!spec.has_value()) {
        return std::nullopt;
    }
    return buildTensor(dm, *spec);
}

bool registerDesignedTensor(
        DataManager & dm,
        std::shared_ptr<TensorData> tensor,
        DesignSpec const & spec,
        TimeKey const & output_time_key) {
    if (!tensor || spec.tensor_key.empty()) {
        return false;
    }
    auto const plan = CompiledTensorDesignPlan::compile(dm, spec);
    if (!plan.has_value()) {
        spdlog::error(
                "TensorDesign: failed to compile DesignSpec for registration '{}': {}",
                spec.tensor_key,
                Transforms::V2::formatPipelineError(plan.error()));
        return false;
    }
    return registerCompiledTensor(dm, *plan, std::move(tensor), spec, output_time_key);
}

bool populateDataManager(
        DataManager & dm,
        DesignSpec const & spec,
        bool const materialize) {
    if (spec.tensor_key.empty()) {
        spdlog::error("TensorDesign: tensor_key is required to populate DataManager");
        return false;
    }
    auto const output_time_key = resolveOutputTimeKey(dm, spec);
    if (!output_time_key.has_value()) {
        spdlog::error(
                "TensorDesign: could not resolve output TimeKey for tensor '{}'",
                spec.tensor_key);
        return false;
    }
    auto const plan = CompiledTensorDesignPlan::compile(dm, spec);
    if (!plan.has_value()) {
        spdlog::error(
                "TensorDesign: failed to compile DesignSpec '{}': {}",
                spec.tensor_key,
                Transforms::V2::formatPipelineError(plan.error()));
        return false;
    }
    auto built = materialize ? plan->materialize(dm) : plan->buildLazy(dm);
    if (!built.has_value()) {
        spdlog::error(
                "TensorDesign: failed to evaluate DesignSpec '{}': {}",
                spec.tensor_key,
                Transforms::V2::formatPipelineError(built.error()));
        return false;
    }
    return registerCompiledTensor(
            dm, *plan, std::make_shared<TensorData>(std::move(*built)), spec, *output_time_key);
}

}// namespace Neuralyzer::TensorDesign
