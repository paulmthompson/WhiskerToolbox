/**
 * @file DeltaIntervalPropagator.cpp
 * @brief Implementation of first-order coordinate-wise Delta-method propagation over CompiledShadowDag.
 */

#include "Diagnostics/Propagation/DeltaIntervalPropagator.hpp"

#include "Diagnostics/Perturbations/CoordinateShiftPerturbation.hpp"
#include "Diagnostics/ShadowDag/CompiledShadowDag.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager/DataManagerTypes.hpp"
#include "DataManager/IPayloadProvider.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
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

constexpr double kMinFiniteDiffStep = 1e-4;

/// Acklam's inverse standard normal CDF (max relative error < 1.15e-9).
[[nodiscard]] double standardNormalQuantile(double p) noexcept {
    constexpr double a1 = -3.969683028665376e+01;
    constexpr double a2 = 2.209460984245205e+02;
    constexpr double a3 = -2.759285104469687e+02;
    constexpr double a4 = 1.383577518672690e+02;
    constexpr double a5 = -3.066479806614716e+01;
    constexpr double a6 = 2.506628277459239e+00;

    constexpr double b1 = -5.447609879822406e+01;
    constexpr double b2 = 1.615858368580409e+02;
    constexpr double b3 = -1.556989798598866e+02;
    constexpr double b4 = 6.680131188771972e+01;
    constexpr double b5 = -1.328068155288572e+01;

    constexpr double c1 = -7.784894002430293e-03;
    constexpr double c2 = -3.223964580411365e-01;
    constexpr double c3 = -2.400758277161838e+00;
    constexpr double c4 = -2.549732539343734e+00;
    constexpr double c5 = 4.374664141464968e+00;
    constexpr double c6 = 2.938163982698783e+00;

    constexpr double d1 = 7.784695709041462e-03;
    constexpr double d2 = 3.224671290700398e-01;
    constexpr double d3 = 2.445134137142996e+00;
    constexpr double d4 = 3.754408661907416e+00;

    constexpr double p_low = 0.02425;
    constexpr double p_high = 1.0 - p_low;

    if (p < p_low) {
        double const q = std::sqrt(-2.0 * std::log(p));
        return (((((c1 * q + c2) * q + c3) * q + c4) * q + c5) * q + c6) /
               ((((d1 * q + d2) * q + d3) * q + d4) * q + 1.0);
    }
    if (p <= p_high) {
        double const q = p - 0.5;
        double const r = q * q;
        return (((((a1 * r + a2) * r + a3) * r + a4) * r + a5) * r + a6) * q /
               (((((b1 * r + b2) * r + b3) * r + b4) * r + b5) * r + 1.0);
    }
    double const q = std::sqrt(-2.0 * std::log(1.0 - p));
    return -(((((c1 * q + c2) * q + c3) * q + c4) * q + c5) * q + c6) /
           ((((d1 * q + d2) * q + d3) * q + d4) * q + 1.0);
}

[[nodiscard]] std::expected<std::size_t, std::string> rootAxisCount(
        DataTypeVariant const & base_payload) {
    if (auto const * pts = std::get_if<std::shared_ptr<PointData>>(&base_payload)) {
        if (!(*pts)) {
            return std::unexpected("DeltaIntervalPropagator: null PointData root payload");
        }
        return 2U;
    }
    if (auto const * analog = std::get_if<std::shared_ptr<AnalogTimeSeries>>(&base_payload)) {
        if (!(*analog)) {
            return std::unexpected("DeltaIntervalPropagator: null AnalogTimeSeries root payload");
        }
        return 1U;
    }
    if (auto const * tensor = std::get_if<std::shared_ptr<TensorData>>(&base_payload)) {
        if (!(*tensor) || (*tensor)->ndim() != 2 || (*tensor)->numColumns() == 0) {
            return std::unexpected("DeltaIntervalPropagator: TensorData root must be non-empty 2D");
        }
        return (*tensor)->numColumns();
    }
    return std::unexpected(
            "DeltaIntervalPropagator: unsupported root container type for coordinate-shift differentiation");
}

[[nodiscard]] std::expected<DataTypeVariant, std::string> applyCoordinateShiftToVariant(
        DataTypeVariant const & base_payload,
        CoordinateShiftParams params) {
    if (auto const * pts = std::get_if<std::shared_ptr<PointData>>(&base_payload)) {
        auto res = shiftPointDataAxis(**pts, params);
        if (!res.has_value()) {
            return std::unexpected(res.error());
        }
        return DataTypeVariant{std::move(res.value())};
    }
    if (auto const * analog = std::get_if<std::shared_ptr<AnalogTimeSeries>>(&base_payload)) {
        auto res = shiftAnalogAxis(**analog, params);
        if (!res.has_value()) {
            return std::unexpected(res.error());
        }
        return DataTypeVariant{std::move(res.value())};
    }
    if (auto const * tensor = std::get_if<std::shared_ptr<TensorData>>(&base_payload)) {
        auto res = shiftTensor2DColumn(**tensor, params);
        if (!res.has_value()) {
            return std::unexpected(res.error());
        }
        return DataTypeVariant{std::move(res.value())};
    }
    return std::unexpected(
            "DeltaIntervalPropagator: unsupported root container type for coordinate-shift differentiation");
}

struct NominalTargetInfo {
    std::shared_ptr<TensorData const> nominal;
    std::vector<float> nominal_flat;
    std::size_t n_rows{0};
    std::size_t n_cols{0};
};

[[nodiscard]] std::expected<NominalTargetInfo, std::string> extractNominalTarget(
        DataTypeVariant const & target_var) {
    if (auto const * analog_ptr = std::get_if<std::shared_ptr<AnalogTimeSeries>>(&target_var)) {
        if (!(*analog_ptr)) {
            return std::unexpected("DeltaIntervalPropagator: target AnalogTimeSeries is null");
        }
        auto const & analog = **analog_ptr;
        std::size_t const n_rows = analog.getNumSamples();
        if (n_rows == 0) {
            return std::unexpected("DeltaIntervalPropagator: target AnalogTimeSeries is empty");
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
            return NominalTargetInfo{
                    .nominal = std::move(nom),
                    .nominal_flat = std::move(vals),
                    .n_rows = n_rows,
                    .n_cols = 1,
            };
        } catch (std::exception const & ex) {
            return std::unexpected(
                    std::string("DeltaIntervalPropagator: failed to construct nominal TensorData: ") + ex.what());
        }
    }

    if (auto const * tensor_ptr = std::get_if<std::shared_ptr<TensorData>>(&target_var)) {
        if (!(*tensor_ptr) || (*tensor_ptr)->ndim() != 2 ||
            (*tensor_ptr)->numRows() == 0 || (*tensor_ptr)->numColumns() == 0) {
            return std::unexpected("DeltaIntervalPropagator: target TensorData must be non-empty 2D");
        }
        try {
            std::vector<float> flat = (*tensor_ptr)->materializeFlat();
            return NominalTargetInfo{
                    .nominal = *tensor_ptr,
                    .nominal_flat = std::move(flat),
                    .n_rows = (*tensor_ptr)->numRows(),
                    .n_cols = (*tensor_ptr)->numColumns(),
            };
        } catch (std::exception const & ex) {
            return std::unexpected(
                    std::string("DeltaIntervalPropagator: failed to materialize nominal TensorData: ") + ex.what());
        }
    }

    return std::unexpected(
            "DeltaIntervalPropagator: unsupported target container type (expected AnalogTimeSeries or 2D TensorData)");
}

[[nodiscard]] std::expected<void, std::string> extractPassValues(
        DataTypeVariant const & pass_var,
        std::size_t expected_rows,
        std::size_t expected_cols,
        std::span<float> dst) {
    if (auto const * analog_ptr = std::get_if<std::shared_ptr<AnalogTimeSeries>>(&pass_var)) {
        if (!(*analog_ptr) || expected_cols != 1 || (*analog_ptr)->getNumSamples() != expected_rows) {
            return std::unexpected("DeltaIntervalPropagator: pass AnalogTimeSeries shape mismatch");
        }
        auto const span = (*analog_ptr)->getAnalogTimeSeries();
        if (span.size() == expected_rows) {
            std::ranges::copy(span, dst.begin());
        } else {
            std::size_t i = 0;
            for (auto const sample: (*analog_ptr)->getAllSamples()) {
                dst[i++] = sample.value();
            }
        }
        return {};
    }

    if (auto const * tensor_ptr = std::get_if<std::shared_ptr<TensorData>>(&pass_var)) {
        if (!(*tensor_ptr) || (*tensor_ptr)->ndim() != 2 ||
            (*tensor_ptr)->numRows() != expected_rows ||
            (*tensor_ptr)->numColumns() != expected_cols) {
            return std::unexpected("DeltaIntervalPropagator: pass TensorData shape mismatch");
        }
        try {
            std::vector<float> const flat = (*tensor_ptr)->materializeFlat();
            std::ranges::copy(flat, dst.begin());
            return {};
        } catch (std::exception const & ex) {
            return std::unexpected(
                    std::string("DeltaIntervalPropagator: failed to materialize pass TensorData: ") + ex.what());
        }
    }

    return std::unexpected("DeltaIntervalPropagator: pass produced unexpected target container type");
}

struct BoundDeltaRoot {
    VersionedEntityId vid{};
    double isotropic_sd{0.0};
    std::size_t axis_count{0};
    DataTypeVariant base_payload;
};

}// namespace

std::expected<DeltaIntervalResult, std::string> propagateDeltaInterval(
        CompiledShadowDag const & dag,
        IPayloadProvider const & base_payloads,
        DeltaIntervalConfig const & config) {
    if (config.perturbations.empty()) {
        return std::unexpected("DeltaIntervalPropagator: perturbations must not be empty");
    }
    if (!std::isfinite(config.confidence_level) ||
        config.confidence_level <= 0.0 ||
        config.confidence_level >= 1.0) {
        return std::unexpected("DeltaIntervalPropagator: confidence_level must be strictly inside (0, 1)");
    }
    if (!std::isfinite(config.relative_step_fraction) || config.relative_step_fraction <= 0.0) {
        return std::unexpected("DeltaIntervalPropagator: relative_step_fraction must be finite and > 0");
    }

    std::unordered_map<EntityId, double> sd_by_root;
    sd_by_root.reserve(config.perturbations.size());
    for (auto const & spec: config.perturbations) {
        if (!spec.root_container_id.isValid()) {
            return std::unexpected("DeltaIntervalPropagator: invalid root_container_id");
        }
        if (!std::isfinite(spec.isotropic_sd) || spec.isotropic_sd < 0.0) {
            return std::unexpected("DeltaIntervalPropagator: isotropic_sd must be finite and >= 0");
        }
        if (!sd_by_root.emplace(spec.root_container_id, spec.isotropic_sd).second) {
            return std::unexpected("DeltaIntervalPropagator: duplicate root_container_id");
        }
    }

    std::vector<BoundDeltaRoot> bound_roots;
    bound_roots.reserve(dag.matchedRootVids().size());
    for (VersionedEntityId const root_vid: dag.matchedRootVids()) {
        auto const it = sd_by_root.find(root_vid.id);
        if (it == sd_by_root.end()) {
            continue;
        }
        auto payload_opt = base_payloads.getPayload(root_vid);
        if (!payload_opt.has_value()) {
            payload_opt = base_payloads.getLatestPayload(root_vid.id);
        }
        if (!payload_opt.has_value()) {
            return std::unexpected(
                    "DeltaIntervalPropagator: root ContainerEntity #" +
                    std::to_string(root_vid.id.id) + " payload not found");
        }
        auto axes_res = rootAxisCount(payload_opt.value());
        if (!axes_res.has_value()) {
            return std::unexpected(axes_res.error());
        }
        bound_roots.push_back(BoundDeltaRoot{
                .vid = root_vid,
                .isotropic_sd = it->second,
                .axis_count = axes_res.value(),
                .base_payload = std::move(payload_opt.value()),
        });
    }

    if (bound_roots.empty()) {
        return std::unexpected("DeltaIntervalPropagator: no matched roots found for compiled DAG");
    }

    VersionedEntityId const target_vid = dag.targetVid();
    auto base_target_opt = base_payloads.getPayload(target_vid);
    if (!base_target_opt.has_value()) {
        base_target_opt = base_payloads.getLatestPayload(target_vid.id);
    }
    if (!base_target_opt.has_value()) {
        return std::unexpected("DeltaIntervalPropagator: target payload not found in base_payloads");
    }

    auto nom_res = extractNominalTarget(base_target_opt.value());
    if (!nom_res.has_value()) {
        return std::unexpected(nom_res.error());
    }
    NominalTargetInfo const & nom_info = nom_res.value();

    std::size_t const slice_elems = nom_info.n_rows * nom_info.n_cols;
    if (slice_elems > std::numeric_limits<std::size_t>::max() / 3U) {
        return std::unexpected("DeltaIntervalPropagator: bounds cube element count overflows size_t");
    }

    std::vector<double> variance(slice_elems, 0.0);
    std::vector<float> y_plus(slice_elems, std::numeric_limits<float>::quiet_NaN());
    std::vector<float> y_minus(slice_elems, std::numeric_limits<float>::quiet_NaN());

    OverlayPayloadProvider overlay(&base_payloads);
    std::size_t eval_passes = 0;

    auto run_shifted_pass = [&](BoundDeltaRoot const & root,
                                std::size_t axis,
                                float delta,
                                std::span<float> dst) -> std::expected<void, std::string> {
        overlay.clear();
        auto shifted = applyCoordinateShiftToVariant(
                root.base_payload, CoordinateShiftParams{.axis = axis, .delta = delta});
        if (!shifted.has_value()) {
            return std::unexpected(shifted.error());
        }
        overlay.putPayload(root.vid, std::move(shifted.value()));
        if (auto eval_res = dag.evaluateOnce(overlay); !eval_res.has_value()) {
            return std::unexpected(eval_res.error());
        }
        auto out_opt = overlay.getPayload(target_vid);
        if (!out_opt.has_value()) {
            out_opt = overlay.getLatestPayload(target_vid.id);
        }
        if (!out_opt.has_value()) {
            return std::unexpected("DeltaIntervalPropagator: target output missing after shifted pass");
        }
        ++eval_passes;
        return extractPassValues(out_opt.value(), nom_info.n_rows, nom_info.n_cols, dst);
    };

    for (auto const & root: bound_roots) {
        if (root.isotropic_sd == 0.0) {
            continue;
        }
        double const h = std::max(kMinFiniteDiffStep, config.relative_step_fraction * root.isotropic_sd);
        auto const h_f = static_cast<float>(h);
        double const inv_2h = 1.0 / (2.0 * static_cast<double>(h_f));

        for (std::size_t axis = 0; axis < root.axis_count; ++axis) {
            if (auto ok = run_shifted_pass(root, axis, h_f, y_plus); !ok.has_value()) {
                return std::unexpected(ok.error());
            }
            if (auto ok = run_shifted_pass(root, axis, -h_f, y_minus); !ok.has_value()) {
                return std::unexpected(ok.error());
            }
            for (std::size_t idx = 0; idx < slice_elems; ++idx) {
                float const yp = y_plus[idx];
                float const ym = y_minus[idx];
                if (!std::isfinite(yp) || !std::isfinite(ym)) {
                    variance[idx] = std::numeric_limits<double>::quiet_NaN();
                    continue;
                }
                if (!std::isfinite(variance[idx])) {
                    continue;
                }
                double const deriv = (static_cast<double>(yp) - static_cast<double>(ym)) * inv_2h;
                double const contrib = deriv * root.isotropic_sd;
                variance[idx] += contrib * contrib;
            }
        }
    }

    double const z = standardNormalQuantile(0.5 + 0.5 * config.confidence_level);
    float const kNaN = std::numeric_limits<float>::quiet_NaN();

    std::vector<float> bounds_flat(3U * slice_elems, kNaN);
    for (std::size_t idx = 0; idx < slice_elems; ++idx) {
        float const nom = nom_info.nominal_flat[idx];
        bounds_flat[idx] = nom;
        if (std::isfinite(nom) && std::isfinite(variance[idx])) {
            double const half_width = z * std::sqrt(std::max(0.0, variance[idx]));
            bounds_flat[slice_elems + idx] = static_cast<float>(static_cast<double>(nom) - half_width);
            bounds_flat[2U * slice_elems + idx] = static_cast<float>(static_cast<double>(nom) + half_width);
        }
    }

    try {
        auto bounds_cube = std::make_shared<TensorData>(TensorData::createND(
                bounds_flat,
                {AxisDescriptor{.name = "bound", .size = 3U},
                 AxisDescriptor{.name = "row", .size = nom_info.n_rows},
                 AxisDescriptor{.name = "feature", .size = nom_info.n_cols}}));

        IntervalTensor interval{
                .bounds = std::move(bounds_cube),
                .nominal = nom_info.nominal,
                .nominal_confidence_level = config.confidence_level,
        };

        return DeltaIntervalResult{
                .uncertainty = PropagatedUncertainty{std::move(interval)},
                .compiled_node_count = dag.nodeCount(),
                .evaluation_passes = eval_passes,
        };
    } catch (std::exception const & ex) {
        return std::unexpected(
                std::string("DeltaIntervalPropagator: failed to construct 3D bounds TensorData: ") + ex.what());
    }
}

std::expected<DeltaIntervalResult, std::string> propagateDeltaInterval(
        IPayloadProvider const & base_payloads,
        DeltaIntervalConfig const & config) {
    if (config.perturbations.empty()) {
        return std::unexpected("DeltaIntervalPropagator: perturbations must not be empty");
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

    return propagateDeltaInterval(dag_res.value(), base_payloads, config);
}

}// namespace Neuralyzer::Diagnostics
