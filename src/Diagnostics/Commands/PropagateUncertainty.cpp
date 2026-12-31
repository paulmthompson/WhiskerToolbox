/**
 * @file PropagateUncertainty.cpp
 * @brief Implementation of the PropagateUncertainty headless command.
 */

#include "Diagnostics/Commands/PropagateUncertainty.hpp"

#include "Commands/Core/CommandContext.hpp"
#include "DataManager/DataManager.hpp"
#include "Diagnostics/Consumers/UncertaintyConsumers.hpp"
#include "Diagnostics/Propagation/DeltaIntervalPropagator.hpp"
#include "Diagnostics/Propagation/MonteCarloPropagator.hpp"
#include "Diagnostics/ShadowDag/CompiledShadowDag.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"

#include <rfl/json.hpp>
#include <spdlog/spdlog.h>

#include <chrono>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace commands {

namespace {

constexpr std::string_view kCommandName = "PropagateUncertainty";

[[nodiscard]] TimeKey resolveOutputTimeKey(
        DataManager const & dm,
        std::string const & target_key) {
    TimeKey target_tk = dm.getTimeKey(target_key);
    if (!target_tk.empty() && dm.getTime(target_tk) != nullptr) {
        return target_tk;
    }
    if (dm.getTime(TimeKey("time")) != nullptr) {
        return TimeKey("time");
    }
    return TimeKey("default");
}

}// namespace

PropagateUncertainty::PropagateUncertainty(PropagateUncertaintyParams params)
    : _params(std::move(params)) {}

std::string PropagateUncertainty::commandName() const {
    return std::string(kCommandName);
}

std::string PropagateUncertainty::toJson() const {
    return rfl::json::write(_params);
}

CommandResult PropagateUncertainty::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error(
                std::string(kCommandName) + " requires CommandContext::data_manager");
    }

    if (_params.target_key.empty()) {
        return CommandResult::error(
                std::string(kCommandName) + ": target_key must not be empty");
    }

    bool const has_summary_key = !_params.output_key.empty();
    bool const has_draws_key =
            _params.output_draws_key.has_value() && !_params.output_draws_key.value().empty();
    if (!has_summary_key && !has_draws_key) {
        return CommandResult::error(
                std::string(kCommandName) +
                ": at least one of output_key or output_draws_key must be non-empty");
    }
    if (has_summary_key && has_draws_key && _params.output_key == _params.output_draws_key.value()) {
        return CommandResult::error(
                std::string(kCommandName) +
                ": output_key and output_draws_key must not refer to the same DataManager key");
    }
    if (_params.source_label.empty()) {
        return CommandResult::error(
                std::string(kCommandName) + ": source_label must not be empty");
    }

    if (_params.strategy != "ensemble" && _params.strategy != "interval") {
        return CommandResult::error(
                std::string(kCommandName) + ": unsupported strategy '" + _params.strategy +
                "' (supported: 'ensemble', 'interval')");
    }

    if (_params.strategy == "ensemble" && _params.num_draws == 0) {
        return CommandResult::error(
                std::string(kCommandName) + ": num_draws must be >= 1");
    }

    if (!std::isfinite(_params.confidence_level) ||
        _params.confidence_level <= 0.0 ||
        _params.confidence_level >= 1.0) {
        return CommandResult::error(
                std::string(kCommandName) + ": confidence_level must be strictly inside (0, 1)");
    }

    if (_params.root_uncertainties.empty()) {
        return CommandResult::error(
                std::string(kCommandName) + ": root_uncertainties must not be empty");
    }

    auto & dm = *ctx.data_manager;
    EntityId const target_id = dm.resolveDataKey(_params.target_key);
    if (!target_id.isValid()) {
        return CommandResult::error(
                std::string(kCommandName) + ": target_key '" + _params.target_key +
                "' not found in DataManager");
    }

    struct ResolvedRootNoise {
        EntityId id{0};
        double isotropic_sd = 0.0;
        double shared_offset_sd = 0.0;
    };

    std::vector<ResolvedRootNoise> resolved_roots;
    std::vector<EntityId> root_ids;
    resolved_roots.reserve(_params.root_uncertainties.size());
    root_ids.reserve(_params.root_uncertainties.size());
    for (auto const & root_in: _params.root_uncertainties) {
        if (root_in.data_key.empty()) {
            return CommandResult::error(
                    std::string(kCommandName) + ": root_uncertainties entry has empty data_key");
        }
        if (!std::isfinite(root_in.isotropic_sd) || root_in.isotropic_sd < 0.0) {
            return CommandResult::error(
                    std::string(kCommandName) +
                    ": root isotropic_sd must be finite and >= 0");
        }
        if (!std::isfinite(root_in.shared_offset_sd) || root_in.shared_offset_sd < 0.0) {
            return CommandResult::error(
                    std::string(kCommandName) +
                    ": root shared_offset_sd must be finite and >= 0");
        }
        EntityId const root_id = dm.resolveDataKey(root_in.data_key);
        if (!root_id.isValid()) {
            return CommandResult::error(
                    std::string(kCommandName) + ": root data_key '" + root_in.data_key +
                    "' not found in DataManager");
        }
        resolved_roots.push_back(ResolvedRootNoise{
                .id = root_id,
                .isotropic_sd = root_in.isotropic_sd,
                .shared_offset_sd = root_in.shared_offset_sd,
        });
        root_ids.push_back(root_id);
    }

    auto const t_start = std::chrono::steady_clock::now();
    auto dag_res = Neuralyzer::Diagnostics::CompiledShadowDag::compile(
            dm, VersionedEntityId{.id = target_id, .version = 0U}, root_ids);
    if (!dag_res.has_value()) {
        return CommandResult::error(std::string(kCommandName) + ": " + dag_res.error());
    }
    auto const & dag = dag_res.value();

    std::optional<Neuralyzer::Diagnostics::PropagatedUncertainty> propagated;

    if (_params.strategy == "ensemble") {
        Neuralyzer::Diagnostics::MonteCarloConfig mc_config;
        mc_config.target = dag.targetVid();
        mc_config.num_draws = _params.num_draws;
        mc_config.seed = _params.seed;
        mc_config.perturbations.reserve(resolved_roots.size());
        for (auto const & root_spec: resolved_roots) {
            mc_config.perturbations.push_back(Neuralyzer::Diagnostics::RootNoiseSpec{
                    .root_container_id = root_spec.id,
                    .model = Neuralyzer::Diagnostics::IsotropicGaussianNoise{
                            .sd = root_spec.isotropic_sd,
                            .shared_offset_sd = root_spec.shared_offset_sd,
                    },
            });
        }

        auto prop_res = Neuralyzer::Diagnostics::propagateMonteCarlo(dag, dm, mc_config);
        auto const t_end = std::chrono::steady_clock::now();
        double const elapsed_ms =
                std::chrono::duration<double, std::milli>(t_end - t_start).count();

        if (!prop_res.has_value()) {
            return CommandResult::error(std::string(kCommandName) + ": " + prop_res.error());
        }
        auto & mc_out = prop_res.value();
        spdlog::info(
                "PropagateUncertainty(ensemble): target='{}', nodes={}, draws={}, elapsed_ms={:.2f} ({:.3f} ms/draw)",
                _params.target_key,
                mc_out.compiled_node_count,
                mc_out.num_draws,
                elapsed_ms,
                elapsed_ms / static_cast<double>(mc_out.num_draws));
        propagated.emplace(std::move(mc_out.uncertainty));
    } else {
        Neuralyzer::Diagnostics::DeltaIntervalConfig delta_config;
        delta_config.target = dag.targetVid();
        delta_config.confidence_level = _params.confidence_level;
        delta_config.perturbations.reserve(resolved_roots.size());
        for (auto const & root_spec: resolved_roots) {
            delta_config.perturbations.push_back(Neuralyzer::Diagnostics::DeltaRootSpec{
                    .root_container_id = root_spec.id,
                    .isotropic_sd = std::hypot(root_spec.isotropic_sd, root_spec.shared_offset_sd),
            });
        }

        auto prop_res = Neuralyzer::Diagnostics::propagateDeltaInterval(dag, dm, delta_config);
        auto const t_end = std::chrono::steady_clock::now();
        double const elapsed_ms =
                std::chrono::duration<double, std::milli>(t_end - t_start).count();

        if (!prop_res.has_value()) {
            return CommandResult::error(std::string(kCommandName) + ": " + prop_res.error());
        }
        auto & delta_out = prop_res.value();
        spdlog::info(
                "PropagateUncertainty(interval): target='{}', nodes={}, passes={}, elapsed_ms={:.2f}",
                _params.target_key,
                delta_out.compiled_node_count,
                delta_out.evaluation_passes,
                elapsed_ms);
        propagated.emplace(std::move(delta_out.uncertainty));
    }

    if (!propagated.has_value()) {
        return CommandResult::error(std::string(kCommandName) + ": propagation produced no result");
    }

    TimeKey const out_time_key = resolveOutputTimeKey(dm, _params.target_key);
    std::vector<std::string> affected_keys;
    std::vector<Neuralyzer::Entity::Lineage::OpOutputEdge> op_outputs;
    Neuralyzer::Entity::Lineage::CouplingStencil const path_stencil = dag.composedPathStencil();

    if (has_summary_key) {
        auto summary_opt = Neuralyzer::Diagnostics::materializeSummaryTensor2D(
                propagated.value(), _params.feature_col, _params.confidence_level);
        if (!summary_opt.has_value() || !summary_opt.value()) {
            return CommandResult::error(
                    std::string(kCommandName) +
                    ": failed to materialize 2D summary TensorData for feature_col " +
                    std::to_string(_params.feature_col));
        }
        std::size_t const summary_rows = summary_opt.value()->numRows();

        auto const write_res = dm.writeData(
                _params.output_key,
                DataTypeVariant{std::move(summary_opt.value())},
                out_time_key,
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::WholesaleReplacement,
                        .origin = ContainerOrigin::Derived});
        if (!write_res.ok()) {
            return CommandResult::error(
                    std::string(kCommandName) + ": failed to register summary tensor '" +
                    _params.output_key + "'");
        }
        op_outputs.push_back(Neuralyzer::Entity::Lineage::OpOutputEdge{
                .target = VersionedEntityId{.id = write_res.container_id, .version = write_res.version},
                .mapping = Neuralyzer::Entity::Lineage::AffineBijection1To1{
                        .element_count = summary_rows,
                        .src_offset = 0},
                .stencil = path_stencil,
                .mapping_input_slot = 0U});
        affected_keys.push_back(_params.output_key);
    }

    if (has_draws_key) {
        std::string const & draws_key = _params.output_draws_key.value();
        auto const cube_const = Neuralyzer::Diagnostics::rawCubeTensor(propagated.value());
        if (!cube_const) {
            return CommandResult::error(
                    std::string(kCommandName) + ": propagated uncertainty carries no 3D draws cube");
        }
        // Shallow-copy TensorData (O(1) shared storage buffer) for mutable DataManager slot
        auto draws_tensor = std::make_shared<TensorData>(*cube_const);
        auto const write_res = dm.writeData(
                draws_key,
                DataTypeVariant{std::move(draws_tensor)},
                out_time_key,
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::WholesaleReplacement,
                        .origin = ContainerOrigin::Derived});
        if (!write_res.ok()) {
            return CommandResult::error(
                    std::string(kCommandName) + ": failed to register draws tensor '" +
                    draws_key + "'");
        }
        op_outputs.push_back(Neuralyzer::Entity::Lineage::OpOutputEdge{
                .target = VersionedEntityId{.id = write_res.container_id, .version = write_res.version},
                .mapping = Neuralyzer::Entity::Lineage::AffineBijection1To1{.element_count = 0U},
                .stencil = path_stencil,
                .mapping_input_slot = 0U});
        affected_keys.push_back(draws_key);
    }

    if (EntityRegistry * const reg = dm.getEntityRegistry();
        reg != nullptr && !op_outputs.empty()) {
        using namespace Neuralyzer::Entity::Lineage;
        std::vector<OpInputEdge> op_inputs;
        op_inputs.reserve(1U + dag.matchedRootVids().size());
        op_inputs.push_back(OpInputEdge{
                .source = dag.targetVid(),
                .kind = OpInputKind::DataContainer,
                .input_slot_idx = 0U});
        std::uint16_t next_slot = 1U;
        for (VersionedEntityId const root_vid: dag.matchedRootVids()) {
            if (root_vid == dag.targetVid()) {
                continue;
            }
            op_inputs.push_back(OpInputEdge{
                    .source = root_vid,
                    .kind = OpInputKind::DataContainer,
                    .input_slot_idx = next_slot++});
        }
        static_cast<void>(reg->commitOpNode(OpNode{
                .inputs = std::move(op_inputs),
                .outputs = std::move(op_outputs),
                .steps = {StepRecipe{
                        .operation_name = std::string(kCommandName),
                        .params_json = toJson()}}}));
    }

    return CommandResult::ok(std::move(affected_keys));
}

}// namespace commands
