/**
 * @file TensorDesignBuilder.cpp
 * @brief Implementation of declarative `DesignSpec` preset expansion, `TensorData` building, and `DataManager` registration
 */

#include "TensorDesignBuilder.hpp"

#include "DataManager/DataManager.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TensorDesign/ColumnRecipePresetRegistry.hpp"
#include "TensorDesign/CompiledTensorDesignPlan.hpp"
#include "TensorDesign/DesignPresetRegistry.hpp"
#include "TensorDesign/detail/CompiledDesignCore.hpp"
#include "Tensors/TensorData.hpp"

#include <nlohmann/json.hpp>
#include <rfl/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <span>
#include <string>
#include <utility>

namespace Neuralyzer::TensorDesign {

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

[[nodiscard]] std::optional<nlohmann::json> expandDesignSpecJsonObject(nlohmann::json doc) {
    if (!doc.is_object()) {
        return std::nullopt;
    }
    if (doc.contains("preset")) {
        if (!doc["preset"].is_string()) {
            return std::nullopt;
        }
        std::string const preset_id = doc["preset"].get<std::string>();
        nlohmann::json params = nlohmann::json::object();
        if (doc.contains("parameters")) {
            if (!doc["parameters"].is_object()) {
                spdlog::error("TensorDesign: design preset '{}' parameters must be a JSON object", preset_id);
                return std::nullopt;
            }
            params = doc["parameters"];
        }
        auto const reg = createBuiltInDesignPresetRegistry();
        auto spec_opt = reg.expandJsonToDesignSpec(preset_id, params);
        if (!spec_opt.has_value()) {
            spdlog::error("TensorDesign: failed to expand design preset '{}'", preset_id);
            return std::nullopt;
        }
        if (doc.contains("tensor_key")) {
            if (!doc["tensor_key"].is_string()) {
                return std::nullopt;
            }
            spec_opt->tensor_key = doc["tensor_key"].get<std::string>();
        }
        if (doc.contains("output_time_key")) {
            if (!doc["output_time_key"].is_string()) {
                return std::nullopt;
            }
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
            std::string mod_id;
            if (col.contains("row_modifier")) {
                if (!col["row_modifier"].is_string()) {
                    spdlog::error(
                            "TensorDesign: column preset '{}' row_modifier must be a string",
                            preset_id);
                    return std::nullopt;
                }
                mod_id = col["row_modifier"].get<std::string>();
            }
            nlohmann::json params = nlohmann::json::object();
            if (col.contains("parameters")) {
                if (!col["parameters"].is_object()) {
                    spdlog::error(
                            "TensorDesign: column preset '{}' parameters must be a JSON object",
                            preset_id);
                    return std::nullopt;
                }
                params = col["parameters"];
            }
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
