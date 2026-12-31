/**
 * @file GaussianPerturbation.cpp
 * @brief Implementation of per-container isotropic Gaussian perturbation helpers.
 */

#include "Diagnostics/Perturbations/GaussianPerturbation.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/storage/AnalogDataStorage.hpp"
#include "AnalogTimeSeries/storage/VectorAnalogDataStorage.hpp"
#include "CoreGeometry/points.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"

#include <cmath>
#include <cstddef>
#include <exception>
#include <expected>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace Neuralyzer::Diagnostics {

namespace {

[[nodiscard]] std::expected<void, std::string> validateDrawParams(GaussianDrawParams const & params) {
    if (!std::isfinite(params.sd) || params.sd < 0.0) {
        return std::unexpected("GaussianPerturbation: sd must be finite and >= 0");
    }
    if (!std::isfinite(params.shared_offset_sd) || params.shared_offset_sd < 0.0) {
        return std::unexpected("GaussianPerturbation: shared_offset_sd must be finite and >= 0");
    }
    return {};
}

}// namespace

std::expected<std::shared_ptr<PointData>, std::string>
perturbPointDataIsotropicGaussian(
        PointData const & src,
        GaussianDrawParams params) {
    if (auto ok = validateDrawParams(params); !ok.has_value()) {
        return std::unexpected(ok.error());
    }

    std::vector<std::pair<TimeFrameIndex, Point2D<float>>> pairs;
    pairs.reserve(src.getTotalEntryCount());

    if (params.sd == 0.0 && params.shared_offset_sd == 0.0) {
        for (auto const elem: src.elements()) {
            pairs.emplace_back(elem.time(), elem.data());
        }
    } else {
        std::mt19937_64 rng(params.seed);
        float offset_x = 0.0f;
        float offset_y = 0.0f;
        if (params.shared_offset_sd > 0.0) {
            std::normal_distribution<double> offset_dist(0.0, params.shared_offset_sd);
            offset_x = static_cast<float>(offset_dist(rng));
            offset_y = static_cast<float>(offset_dist(rng));
        }
        if (params.sd > 0.0) {
            std::normal_distribution<double> dist(0.0, params.sd);
            for (auto const elem: src.elements()) {
                Point2D<float> p = elem.data();
                p.x += offset_x + static_cast<float>(dist(rng));
                p.y += offset_y + static_cast<float>(dist(rng));
                pairs.emplace_back(elem.time(), p);
            }
        } else {
            for (auto const elem: src.elements()) {
                Point2D<float> p = elem.data();
                p.x += offset_x;
                p.y += offset_y;
                pairs.emplace_back(elem.time(), p);
            }
        }
    }

    auto perturbed = std::make_shared<PointData>(std::move(pairs));
    perturbed->setTimeFrame(src.getTimeFrame());
    perturbed->setImageSize(src.getImageSize());
    return perturbed;
}

std::expected<std::shared_ptr<AnalogTimeSeries>, std::string>
perturbAnalogGaussian(
        AnalogTimeSeries const & src,
        GaussianDrawParams params) {
    if (auto ok = validateDrawParams(params); !ok.has_value()) {
        return std::unexpected(ok.error());
    }

    std::size_t const n = src.getNumSamples();
    std::vector<float> vals(n);
    auto const span = src.getAnalogTimeSeries();

    if (params.sd == 0.0 && params.shared_offset_sd == 0.0) {
        if (span.size() == n) {
            vals.assign(span.begin(), span.end());
        } else {
            std::size_t i = 0;
            for (auto const sample: src.getAllSamples()) {
                vals[i++] = sample.value();
            }
        }
    } else {
        std::mt19937_64 rng(params.seed);
        float offset = 0.0f;
        if (params.shared_offset_sd > 0.0) {
            std::normal_distribution<double> offset_dist(0.0, params.shared_offset_sd);
            offset = static_cast<float>(offset_dist(rng));
        }
        if (params.sd > 0.0) {
            std::normal_distribution<double> dist(0.0, params.sd);
            if (span.size() == n) {
                for (std::size_t i = 0; i < n; ++i) {
                    vals[i] = span[i] + offset + static_cast<float>(dist(rng));
                }
            } else {
                std::size_t i = 0;
                for (auto const sample: src.getAllSamples()) {
                    vals[i++] = sample.value() + offset + static_cast<float>(dist(rng));
                }
            }
        } else if (span.size() == n) {
            for (std::size_t i = 0; i < n; ++i) {
                vals[i] = span[i] + offset;
            }
        } else {
            std::size_t i = 0;
            for (auto const sample: src.getAllSamples()) {
                vals[i++] = sample.value() + offset;
            }
        }
    }

    auto perturbed = AnalogTimeSeries::createFromStorage(
            AnalogDataStorageWrapper(VectorAnalogDataStorage(std::move(vals))),
            src.getTimeStorage());
    perturbed->setTimeFrame(src.getTimeFrame());
    return perturbed;
}

std::expected<std::shared_ptr<TensorData>, std::string>
perturbTensor2DGaussian(
        TensorData const & src,
        GaussianDrawParams params) {
    if (auto ok = validateDrawParams(params); !ok.has_value()) {
        return std::unexpected(ok.error());
    }
    if (src.ndim() != 2 || src.numRows() == 0 || src.numColumns() == 0) {
        return std::unexpected(
                "GaussianPerturbation: only non-empty 2D TensorData roots are supported");
    }

    std::size_t const n_rows = src.numRows();
    std::size_t const n_cols = src.numColumns();
    std::vector<float> flat = src.materializeFlat();
    if (params.sd > 0.0 || params.shared_offset_sd > 0.0) {
        std::mt19937_64 rng(params.seed);
        if (params.shared_offset_sd > 0.0) {
            std::normal_distribution<double> offset_dist(0.0, params.shared_offset_sd);
            std::vector<float> col_offsets(n_cols, 0.0f);
            for (float & off: col_offsets) {
                off = static_cast<float>(offset_dist(rng));
            }
            for (std::size_t r = 0; r < n_rows; ++r) {
                std::size_t const base = r * n_cols;
                for (std::size_t c = 0; c < n_cols; ++c) {
                    flat[base + c] += col_offsets[c];
                }
            }
        }
        if (params.sd > 0.0) {
            std::normal_distribution<double> dist(0.0, params.sd);
            for (float & v: flat) {
                v += static_cast<float>(dist(rng));
            }
        }
    }
    return std::make_shared<TensorData>(TensorData::create2D(
            flat,
            n_rows,
            n_cols,
            src.rows(),
            src.columnNames(),
            src.getTimeFrame()));
}

}// namespace Neuralyzer::Diagnostics
