/**
 * @file MonteCarloPropagator.cpp
 * @brief Implementation of Monte Carlo propagation over CompiledShadowDag.
 */

#include "Diagnostics/Propagation/MonteCarloPropagator.hpp"

#include "Diagnostics/ShadowDag/CompiledShadowDag.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager/DataManagerTypes.hpp"
#include "DataManager/IPayloadProvider.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace Neuralyzer::Diagnostics {

namespace {

[[nodiscard]] std::uint64_t splitmix64(std::uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27U)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31U);
}

[[nodiscard]] std::expected<void, std::string> validateNoiseModel(RootNoiseModel const & model) {
    return std::visit(
            [](IsotropicGaussianNoise const & g) -> std::expected<void, std::string> {
                if (!std::isfinite(g.sd) || g.sd < 0.0) {
                    return std::unexpected("MonteCarloPropagator: isotropic_sd must be finite and >= 0");
                }
                return {};
            },
            model);
}

[[nodiscard]] std::expected<DataTypeVariant, std::string> applyIsotropicGaussianToVariant(
        DataTypeVariant const & base_payload,
        GaussianDrawParams params) {
    // Zero noise skips both RNG and deep copy — immutable base payload passes straight through.
    if (params.sd == 0.0) {
        return base_payload;
    }

    if (auto const * pts = std::get_if<std::shared_ptr<PointData>>(&base_payload)) {
        if (!(*pts)) {
            return std::unexpected("MonteCarloPropagator: null PointData root payload");
        }
        auto res = perturbPointDataIsotropicGaussian(**pts, params);
        if (!res.has_value()) {
            return std::unexpected(res.error());
        }
        return DataTypeVariant{std::move(res.value())};
    }

    if (auto const * analog = std::get_if<std::shared_ptr<AnalogTimeSeries>>(&base_payload)) {
        if (!(*analog)) {
            return std::unexpected("MonteCarloPropagator: null AnalogTimeSeries root payload");
        }
        auto res = perturbAnalogGaussian(**analog, params);
        if (!res.has_value()) {
            return std::unexpected(res.error());
        }
        return DataTypeVariant{std::move(res.value())};
    }

    if (auto const * tensor = std::get_if<std::shared_ptr<TensorData>>(&base_payload)) {
        if (!(*tensor)) {
            return std::unexpected("MonteCarloPropagator: null TensorData root payload");
        }
        auto res = perturbTensor2DGaussian(**tensor, params);
        if (!res.has_value()) {
            return std::unexpected(res.error());
        }
        return DataTypeVariant{std::move(res.value())};
    }

    return std::unexpected(
            "MonteCarloPropagator: unsupported root container type for IsotropicGaussianNoise");
}

[[nodiscard]] std::expected<DataTypeVariant, std::string> applyRootNoiseModel(
        DataTypeVariant const & base_payload,
        RootNoiseModel const & model,
        std::uint64_t draw_seed) {
    return std::visit(
            [&](IsotropicGaussianNoise const & g) {
                return applyIsotropicGaussianToVariant(
                        base_payload,
                        GaussianDrawParams{.sd = g.sd, .seed = draw_seed});
            },
            model);
}

struct NominalTargetInfo {
    std::shared_ptr<TensorData const> nominal;
    std::size_t n_rows{0};
    std::size_t n_cols{0};
};

[[nodiscard]] std::expected<NominalTargetInfo, std::string> extractNominalTarget(
        DataTypeVariant const & target_var) {
    if (auto const * analog_ptr = std::get_if<std::shared_ptr<AnalogTimeSeries>>(&target_var)) {
        if (!(*analog_ptr)) {
            return std::unexpected("MonteCarloPropagator: target AnalogTimeSeries is null");
        }
        auto const & analog = **analog_ptr;
        std::size_t const n_rows = analog.getNumSamples();
        if (n_rows == 0) {
            return std::unexpected("MonteCarloPropagator: target AnalogTimeSeries is empty");
        }
        std::vector<float> vals;
        auto const span = analog.getAnalogTimeSeries();
        if (span.size() == n_rows) {
            vals.assign(span.begin(), span.end());
        } else {
            vals.reserve(n_rows);
            for (auto const sample: analog.getAllSamples()) {
                vals.push_back(sample.value());
            }
        }
        try {
            auto nom = std::make_shared<TensorData>(TensorData::createTimeSeries2D(
                    vals, n_rows, 1, analog.getTimeStorage(), analog.getTimeFrame(), {"value"}));
            return NominalTargetInfo{.nominal = std::move(nom), .n_rows = n_rows, .n_cols = 1};
        } catch (std::exception const & ex) {
            return std::unexpected(
                    std::string("MonteCarloPropagator: failed to build nominal TensorData: ") + ex.what());
        }
    }

    if (auto const * tensor_ptr = std::get_if<std::shared_ptr<TensorData>>(&target_var)) {
        if (!(*tensor_ptr) || (*tensor_ptr)->ndim() != 2 ||
            (*tensor_ptr)->numRows() == 0 || (*tensor_ptr)->numColumns() == 0) {
            return std::unexpected("MonteCarloPropagator: target TensorData must be non-empty 2D");
        }
        return NominalTargetInfo{
                .nominal = *tensor_ptr,
                .n_rows = (*tensor_ptr)->numRows(),
                .n_cols = (*tensor_ptr)->numColumns(),
        };
    }

    return std::unexpected(
            "MonteCarloPropagator: unsupported target container type (expected AnalogTimeSeries or 2D TensorData)");
}

[[nodiscard]] std::expected<std::size_t, std::string> copyDrawToSlice(
        DataTypeVariant const & draw_var,
        std::size_t expected_rows,
        std::size_t expected_cols,
        std::span<float> dst_slice) {
    if (auto const * analog_ptr = std::get_if<std::shared_ptr<AnalogTimeSeries>>(&draw_var)) {
        if (!(*analog_ptr) || expected_cols != 1 || (*analog_ptr)->getNumSamples() != expected_rows) {
            return std::unexpected("MonteCarloPropagator: draw AnalogTimeSeries shape mismatch");
        }
        std::size_t n_degen = 0;
        auto const span = (*analog_ptr)->getAnalogTimeSeries();
        if (span.size() == expected_rows) {
            for (std::size_t i = 0; i < expected_rows; ++i) {
                float const v = span[i];
                dst_slice[i] = v;
                if (!std::isfinite(v)) {
                    ++n_degen;
                }
            }
        } else {
            std::size_t i = 0;
            for (auto const sample: (*analog_ptr)->getAllSamples()) {
                float const v = sample.value();
                dst_slice[i++] = v;
                if (!std::isfinite(v)) {
                    ++n_degen;
                }
            }
        }
        return n_degen;
    }

    if (auto const * tensor_ptr = std::get_if<std::shared_ptr<TensorData>>(&draw_var)) {
        if (!(*tensor_ptr) || (*tensor_ptr)->ndim() != 2 ||
            (*tensor_ptr)->numRows() != expected_rows ||
            (*tensor_ptr)->numColumns() != expected_cols) {
            return std::unexpected("MonteCarloPropagator: draw TensorData shape mismatch");
        }
        try {
            std::vector<float> const flat = (*tensor_ptr)->materializeFlat();
            std::size_t n_degen = 0;
            for (std::size_t i = 0; i < flat.size(); ++i) {
                float const v = flat[i];
                dst_slice[i] = v;
                if (!std::isfinite(v)) {
                    ++n_degen;
                }
            }
            return n_degen;
        } catch (std::exception const & ex) {
            return std::unexpected(
                    std::string("MonteCarloPropagator: failed to materialize draw TensorData: ") + ex.what());
        }
    }

    return std::unexpected("MonteCarloPropagator: draw produced unexpected target container type");
}

struct BoundRoot {
    VersionedEntityId vid{};
    RootNoiseModel model{IsotropicGaussianNoise{0.0}};
    DataTypeVariant base_payload;
};

}// namespace

std::expected<MonteCarloResult, std::string> propagateMonteCarlo(
        CompiledShadowDag const & dag,
        IPayloadProvider const & base_payloads,
        MonteCarloConfig const & config) {
    if (config.num_draws == 0) {
        return std::unexpected("MonteCarloPropagator: num_draws must be >= 1");
    }
    if (config.perturbations.empty()) {
        return std::unexpected("MonteCarloPropagator: perturbations must not be empty");
    }

    std::unordered_map<EntityId, RootNoiseModel> model_by_root;
    model_by_root.reserve(config.perturbations.size());
    for (auto const & spec: config.perturbations) {
        if (!spec.root_container_id.isValid()) {
            return std::unexpected("MonteCarloPropagator: invalid root_container_id");
        }
        if (auto ok = validateNoiseModel(spec.model); !ok.has_value()) {
            return std::unexpected(ok.error());
        }
        if (!model_by_root.emplace(spec.root_container_id, spec.model).second) {
            return std::unexpected("MonteCarloPropagator: duplicate root_container_id");
        }
    }

    std::vector<BoundRoot> bound_roots;
    bound_roots.reserve(dag.matchedRootVids().size());
    for (VersionedEntityId const root_vid: dag.matchedRootVids()) {
        auto const mod_it = model_by_root.find(root_vid.id);
        if (mod_it == model_by_root.end()) {
            continue;
        }
        auto payload_opt = base_payloads.getPayload(root_vid);
        if (!payload_opt.has_value()) {
            payload_opt = base_payloads.getLatestPayload(root_vid.id);
        }
        if (!payload_opt.has_value()) {
            return std::unexpected(
                    "MonteCarloPropagator: root ContainerEntity #" +
                    std::to_string(root_vid.id.id) + " payload not found");
        }
        bound_roots.push_back(BoundRoot{
                .vid = root_vid,
                .model = mod_it->second,
                .base_payload = std::move(payload_opt.value()),
        });
    }

    if (bound_roots.empty()) {
        return std::unexpected("MonteCarloPropagator: no matched roots found for compiled DAG");
    }

    VersionedEntityId const target_vid = dag.targetVid();
    auto base_target_opt = base_payloads.getPayload(target_vid);
    if (!base_target_opt.has_value()) {
        base_target_opt = base_payloads.getLatestPayload(target_vid.id);
    }
    if (!base_target_opt.has_value()) {
        return std::unexpected("MonteCarloPropagator: target payload not found in base_payloads");
    }

    auto nom_res = extractNominalTarget(base_target_opt.value());
    if (!nom_res.has_value()) {
        return std::unexpected(nom_res.error());
    }
    NominalTargetInfo const & nom_info = nom_res.value();

    std::size_t const k_draws = config.num_draws;
    if (nom_info.n_cols != 0 && nom_info.n_rows > std::numeric_limits<std::size_t>::max() / nom_info.n_cols) {
        return std::unexpected("MonteCarloPropagator: target element count overflows size_t");
    }
    std::size_t const slice_elems = nom_info.n_rows * nom_info.n_cols;
    if (slice_elems != 0 && k_draws > std::numeric_limits<std::size_t>::max() / slice_elems) {
        return std::unexpected("MonteCarloPropagator: draw cube element count overflows size_t");
    }

    std::vector<float> draws_flat(k_draws * slice_elems, std::numeric_limits<float>::quiet_NaN());
    std::size_t total_degenerate = 0;

    OverlayPayloadProvider overlay(&base_payloads);

    for (std::size_t k = 0; k < k_draws; ++k) {
        overlay.clear();

        for (std::size_t r_idx = 0; r_idx < bound_roots.size(); ++r_idx) {
            auto const & root = bound_roots[r_idx];
            std::uint64_t const draw_seed = splitmix64(
                    config.seed ^
                    (static_cast<std::uint64_t>(k) * 0x9e3779b97f4a7c15ULL) ^
                    (static_cast<std::uint64_t>(r_idx) * 0xbf58476d1ce4e5b9ULL));

            auto perturbed = applyRootNoiseModel(root.base_payload, root.model, draw_seed);
            if (!perturbed.has_value()) {
                return std::unexpected(perturbed.error());
            }
            overlay.putPayload(root.vid, std::move(perturbed.value()));
        }

        if (auto eval_res = dag.evaluateOnce(overlay); !eval_res.has_value()) {
            return std::unexpected(eval_res.error());
        }

        auto draw_target_opt = overlay.getPayload(target_vid);
        if (!draw_target_opt.has_value()) {
            draw_target_opt = overlay.getLatestPayload(target_vid.id);
        }
        if (!draw_target_opt.has_value()) {
            return std::unexpected("MonteCarloPropagator: target output missing after shadow draw replay");
        }

        auto const dst_span = std::span<float>(draws_flat).subspan(k * slice_elems, slice_elems);
        auto copy_res = copyDrawToSlice(
                draw_target_opt.value(), nom_info.n_rows, nom_info.n_cols, dst_span);
        if (!copy_res.has_value()) {
            return std::unexpected(copy_res.error());
        }
        total_degenerate += copy_res.value();
    }

    try {
        auto draws_cube = std::make_shared<TensorData>(TensorData::createND(
                draws_flat,
                {AxisDescriptor{.name = "draw", .size = k_draws},
                 AxisDescriptor{.name = "row", .size = nom_info.n_rows},
                 AxisDescriptor{.name = "feature", .size = nom_info.n_cols}}));

        EnsembleTensor ensemble{
                .draws = std::move(draws_cube),
                .nominal = nom_info.nominal,
                .n_degenerate_draws = total_degenerate,
        };

        return MonteCarloResult{
                .uncertainty = PropagatedUncertainty{std::move(ensemble)},
                .compiled_node_count = dag.nodeCount(),
                .num_draws = k_draws,
        };
    } catch (std::exception const & ex) {
        return std::unexpected(
                std::string("MonteCarloPropagator: failed to construct 3D draws TensorData: ") + ex.what());
    }
}

std::expected<MonteCarloResult, std::string> propagateMonteCarlo(
        IPayloadProvider const & base_payloads,
        MonteCarloConfig const & config) {
    if (config.perturbations.empty()) {
        return std::unexpected("MonteCarloPropagator: perturbations must not be empty");
    }

    std::vector<EntityId> root_ids;
    root_ids.reserve(config.perturbations.size());
    for (auto const & spec: config.perturbations) {
        root_ids.push_back(spec.root_container_id);
    }

    auto dag_res = CompiledShadowDag::compile(base_payloads, config.target, root_ids);
    if (!dag_res.has_value()) {
        return std::unexpected(dag_res.error());
    }

    return propagateMonteCarlo(dag_res.value(), base_payloads, config);
}

}// namespace Neuralyzer::Diagnostics
