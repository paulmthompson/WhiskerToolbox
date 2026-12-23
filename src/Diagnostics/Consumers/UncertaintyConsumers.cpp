/**
 * @file UncertaintyConsumers.cpp
 * @brief Implementation of statistical summary extractors and 2D TensorData materialization.
 */

#include "Diagnostics/Consumers/UncertaintyConsumers.hpp"

#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/TensorStorageBase.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Neuralyzer::Diagnostics {

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

/// Read-only strided view over a single feature column across all K slices of a 3D TensorData.
struct CubeFeatureView {
    enum class Layout {
        ArmadilloColMajor,///< flat[s * (n_rows * n_cols) + c * n_rows + r]
        DenseRowMajor,    ///< flat[s * (n_rows * n_cols) + r * n_cols + c]
        Materialized      ///< owned_row_major[s * (n_rows * n_cols) + r * n_cols + c]
    };

    Layout layout{Layout::Materialized};
    std::span<float const> data{};
    std::vector<float> owned_storage{};
    std::size_t n_slices{0};
    std::size_t n_rows{0};
    std::size_t n_cols{0};
    std::size_t col{0};

    [[nodiscard]] float at(std::size_t slice, std::size_t row) const noexcept {
        std::size_t const slice_stride = n_rows * n_cols;
        if (layout == Layout::ArmadilloColMajor) {
            return data[slice * slice_stride + col * n_rows + row];
        }
        if (layout == Layout::Materialized) {
            return owned_storage[slice * slice_stride + row * n_cols + col];
        }
        return data[slice * slice_stride + row * n_cols + col];
    }
};

[[nodiscard]] std::optional<CubeFeatureView> makeCubeFeatureView(
        TensorData const & cube,
        std::size_t feature_col) {
    auto const shape = cube.shape();
    if (shape.size() != 3 || feature_col >= shape[2]) {
        return std::nullopt;
    }

    CubeFeatureView view;
    view.n_slices = shape[0];
    view.n_rows = shape[1];
    view.n_cols = shape[2];
    view.col = feature_col;

    std::size_t const expected_elems = view.n_slices * view.n_rows * view.n_cols;
    auto const storage_type = cube.storage().getStorageType();

    if (cube.isContiguous() && storage_type == TensorStorageType::Armadillo) {
        auto const flat = cube.flatData();
        if (flat.size() < expected_elems) {
            return std::nullopt;
        }
        view.layout = CubeFeatureView::Layout::ArmadilloColMajor;
        view.data = flat;
        return view;
    }

    if (cube.isContiguous() && storage_type == TensorStorageType::Dense) {
        auto const flat = cube.flatData();
        if (flat.size() < expected_elems) {
            return std::nullopt;
        }
        view.layout = CubeFeatureView::Layout::DenseRowMajor;
        view.data = flat;
        return view;
    }

    view.owned_storage = cube.materializeFlat();
    if (view.owned_storage.size() < expected_elems) {
        return std::nullopt;
    }
    view.layout = CubeFeatureView::Layout::Materialized;
    return view;
}

/// Extract column `feature_col` from a 2D nominal TensorData without virtual element dispatch.
[[nodiscard]] std::optional<std::vector<float>> readNominalColumn(
        TensorData const & nominal,
        std::size_t feature_col) {
    if (nominal.ndim() != 2 || feature_col >= nominal.numColumns()) {
        return std::nullopt;
    }

    std::size_t const n_rows = nominal.numRows();
    std::size_t const n_cols = nominal.numColumns();
    auto const storage_type = nominal.storage().getStorageType();

    if (nominal.isContiguous() && storage_type == TensorStorageType::Armadillo) {
        auto const flat = nominal.flatData();
        if (flat.size() < n_rows * n_cols) {
            return std::nullopt;
        }
        auto const col_span = flat.subspan(feature_col * n_rows, n_rows);
        return std::vector<float>(col_span.begin(), col_span.end());
    }

    if (nominal.isContiguous() && storage_type == TensorStorageType::Dense) {
        auto const flat = nominal.flatData();
        if (flat.size() < n_rows * n_cols) {
            return std::nullopt;
        }
        std::vector<float> out(n_rows);
        for (std::size_t r = 0; r < n_rows; ++r) {
            out[r] = flat[r * n_cols + feature_col];
        }
        return out;
    }

    return nominal.getColumn(feature_col);
}

/// Type-7 linear-interpolated quantile over a pre-sorted non-empty vector (NumPy/R default).
[[nodiscard]] float sortedQuantileType7(std::span<float const> sorted, double p) noexcept {
    std::size_t const n = sorted.size();
    if (n == 1) {
        return sorted[0];
    }
    double const clamped_p = std::clamp(p, 0.0, 1.0);
    double const h = clamped_p * static_cast<double>(n - 1);
    auto const lo = static_cast<std::size_t>(std::floor(h));
    auto const hi = static_cast<std::size_t>(std::ceil(h));
    if (lo == hi) {
        return sorted[lo];
    }
    double const frac = h - static_cast<double>(lo);
    double const val =
            static_cast<double>(sorted[lo]) * (1.0 - frac) +
            static_cast<double>(sorted[hi]) * frac;
    return static_cast<float>(val);
}

struct EnsembleBoundsQuery {
    std::size_t feature_col{0};
    double confidence_level{0.95};
};

[[nodiscard]] std::optional<BoundsSummary> extractEnsembleBounds(
        EnsembleTensor const & ensemble,
        EnsembleBoundsQuery query) {
    auto view_opt = makeCubeFeatureView(*ensemble.draws, query.feature_col);
    if (!view_opt.has_value()) {
        return std::nullopt;
    }
    auto nom_opt = readNominalColumn(*ensemble.nominal, query.feature_col);
    if (!nom_opt.has_value()) {
        return std::nullopt;
    }

    auto const & view = view_opt.value();
    std::size_t const n_rows = view.n_rows;
    std::size_t const n_slices = view.n_slices;

    BoundsSummary summary;
    summary.nominal = std::move(nom_opt.value());
    summary.lower.assign(n_rows, kNaN);
    summary.upper.assign(n_rows, kNaN);
    summary.confidence_level = query.confidence_level;

    double const alpha = 1.0 - query.confidence_level;
    double const p_lo = alpha * 0.5;
    double const p_hi = 1.0 - p_lo;

    std::vector<float> row_buf;
    row_buf.reserve(n_slices);

    for (std::size_t r = 0; r < n_rows; ++r) {
        row_buf.clear();
        for (std::size_t k = 0; k < n_slices; ++k) {
            float const v = view.at(k, r);
            if (std::isfinite(v)) {
                row_buf.push_back(v);
            }
        }
        if (row_buf.empty()) {
            continue;
        }
        std::ranges::sort(row_buf);
        summary.lower[r] = sortedQuantileType7(row_buf, p_lo);
        summary.upper[r] = sortedQuantileType7(row_buf, p_hi);
    }

    return summary;
}

[[nodiscard]] std::optional<std::vector<float>> extractEnsembleStandardError(
        EnsembleTensor const & ensemble,
        std::size_t feature_col) {
    auto view_opt = makeCubeFeatureView(*ensemble.draws, feature_col);
    if (!view_opt.has_value()) {
        return std::nullopt;
    }

    auto const & view = view_opt.value();
    std::size_t const n_rows = view.n_rows;
    std::size_t const n_slices = view.n_slices;

    std::vector<float> sd(n_rows, kNaN);

    for (std::size_t r = 0; r < n_rows; ++r) {
        std::size_t count = 0;
        double mean = 0.0;
        double m2 = 0.0;
        for (std::size_t k = 0; k < n_slices; ++k) {
            float const v = view.at(k, r);
            if (!std::isfinite(v)) {
                continue;
            }
            ++count;
            double const x = static_cast<double>(v);
            double const delta = x - mean;
            mean += delta / static_cast<double>(count);
            double const delta2 = x - mean;
            m2 += delta * delta2;
        }
        if (count >= 2) {
            double const variance = std::max(0.0, m2 / static_cast<double>(count - 1));
            sd[r] = static_cast<float>(std::sqrt(variance));
        }
    }

    return sd;
}

[[nodiscard]] std::optional<std::vector<float>> estimateEnsembleBias(
        EnsembleTensor const & ensemble,
        std::size_t feature_col) {
    auto view_opt = makeCubeFeatureView(*ensemble.draws, feature_col);
    if (!view_opt.has_value()) {
        return std::nullopt;
    }
    auto nom_opt = readNominalColumn(*ensemble.nominal, feature_col);
    if (!nom_opt.has_value()) {
        return std::nullopt;
    }

    auto const & view = view_opt.value();
    auto const & nominal = nom_opt.value();
    std::size_t const n_rows = view.n_rows;
    std::size_t const n_slices = view.n_slices;

    std::vector<float> bias(n_rows, kNaN);

    for (std::size_t r = 0; r < n_rows; ++r) {
        if (!std::isfinite(nominal[r])) {
            continue;
        }
        std::size_t count = 0;
        double sum = 0.0;
        for (std::size_t k = 0; k < n_slices; ++k) {
            float const v = view.at(k, r);
            if (std::isfinite(v)) {
                sum += static_cast<double>(v);
                ++count;
            }
        }
        if (count > 0) {
            double const mean = sum / static_cast<double>(count);
            bias[r] = static_cast<float>(mean - static_cast<double>(nominal[r]));
        }
    }

    return bias;
}

}// namespace

std::optional<BoundsSummary> extractBounds(
        PropagatedUncertainty const & uncertainty,
        std::size_t feature_col,
        double confidence_level) {
    if (!isValid(uncertainty) || feature_col >= numFeatures(uncertainty)) {
        return std::nullopt;
    }
    if (!std::isfinite(confidence_level) || confidence_level <= 0.0 || confidence_level >= 1.0) {
        return std::nullopt;
    }

    return std::visit(
            [feature_col, confidence_level](EnsembleTensor const & rep) {
                return extractEnsembleBounds(
                        rep,
                        EnsembleBoundsQuery{
                                .feature_col = feature_col,
                                .confidence_level = confidence_level});
            },
            uncertainty);
}

std::optional<std::vector<float>> extractStandardError(
        PropagatedUncertainty const & uncertainty,
        std::size_t feature_col) {
    if (!isValid(uncertainty) || feature_col >= numFeatures(uncertainty)) {
        return std::nullopt;
    }

    return std::visit(
            [feature_col](EnsembleTensor const & rep) {
                return extractEnsembleStandardError(rep, feature_col);
            },
            uncertainty);
}

std::optional<std::vector<float>> estimateBias(
        PropagatedUncertainty const & uncertainty,
        std::size_t feature_col) {
    if (!isValid(uncertainty) || feature_col >= numFeatures(uncertainty)) {
        return std::nullopt;
    }

    return std::visit(
            [feature_col](EnsembleTensor const & rep) {
                return estimateEnsembleBias(rep, feature_col);
            },
            uncertainty);
}

std::optional<std::shared_ptr<TensorData>> materializeSummaryTensor2D(
        PropagatedUncertainty const & uncertainty,
        std::size_t feature_col,
        double confidence_level) {
    auto bounds_opt = extractBounds(uncertainty, feature_col, confidence_level);
    if (!bounds_opt.has_value()) {
        return std::nullopt;
    }
    auto sd_opt = extractStandardError(uncertainty, feature_col);
    if (!sd_opt.has_value()) {
        return std::nullopt;
    }
    auto bias_opt = estimateBias(uncertainty, feature_col);

    auto const nominal_ptr = nominalTensor(uncertainty);
    if (!nominal_ptr) {
        return std::nullopt;
    }

    auto const & bounds = bounds_opt.value();
    auto const & sd = sd_opt.value();
    std::size_t const n_rows = bounds.nominal.size();
    if (n_rows == 0 || sd.size() != n_rows) {
        return std::nullopt;
    }

    bool const has_bias = bias_opt.has_value() && bias_opt.value().size() == n_rows;
    std::size_t const out_cols = has_bias ? 5U : 4U;

    std::vector<std::string> col_names = {"nominal", "lower", "upper", "sd"};
    if (has_bias) {
        col_names.emplace_back("bias");
    }

    std::vector<float> flat(n_rows * out_cols);
    for (std::size_t r = 0; r < n_rows; ++r) {
        std::size_t const base = r * out_cols;
        flat[base + 0] = bounds.nominal[r];
        flat[base + 1] = bounds.lower[r];
        flat[base + 2] = bounds.upper[r];
        flat[base + 3] = sd[r];
        if (has_bias) {
            flat[base + 4] = bias_opt.value()[r];
        }
    }

    auto result = std::make_shared<TensorData>(TensorData::create2D(
            flat,
            n_rows,
            out_cols,
            nominal_ptr->rows(),
            std::move(col_names),
            nominal_ptr->getTimeFrame()));
    return result;
}

}// namespace Neuralyzer::Diagnostics
