/**
 * @file TSNEOperation.cpp
 * @brief Implementation of t-SNE dimensionality reduction via tapkee
 */

#include "TSNEOperation.hpp"

#include <tapkee/tapkee.hpp>

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <vector>

namespace MLCore {

// ============================================================================
// Pimpl — hides Eigen / tapkee headers from consumers
// ============================================================================

struct TSNEOperation::Impl {
    std::size_t n_components = 0;
    std::size_t n_features = 0;
    bool trained = false;
};

// ============================================================================
// Special members
// ============================================================================

TSNEOperation::TSNEOperation()
    : _impl(std::make_unique<Impl>()) {
}

TSNEOperation::~TSNEOperation() = default;

TSNEOperation::TSNEOperation(TSNEOperation &&) noexcept = default;
TSNEOperation & TSNEOperation::operator=(TSNEOperation &&) noexcept = default;

// ============================================================================
// Identity
// ============================================================================

std::string TSNEOperation::getName() const {
    return "t-SNE";
}

std::unique_ptr<MLModelParametersBase> TSNEOperation::getDefaultParameters() const {
    return std::make_unique<TSNEParameters>();
}

bool TSNEOperation::isTrained() const {
    return _impl->trained;
}

std::size_t TSNEOperation::numFeatures() const {
    return _impl->trained ? _impl->n_features : 0;
}

// ============================================================================
// fitTransform — Armadillo → Eigen → tapkee → Eigen → Armadillo
// ============================================================================

bool TSNEOperation::fitTransform(
        arma::mat const & features,
        MLModelParametersBase const * params,
        arma::mat & result) {

    if (features.empty()) {
        std::cerr << "TSNEOperation::fitTransform: Feature matrix is empty.\n";
        return false;
    }

    auto const * tsne_params = dynamic_cast<TSNEParameters const *>(params);
    TSNEParameters const defaults;
    if (!tsne_params) {
        tsne_params = &defaults;
    }

    std::size_t const n_components = tsne_params->n_components;
    double const perplexity = tsne_params->perplexity;
    double const theta = tsne_params->theta;

    if (n_components < 2) {
        std::cerr << "TSNEOperation::fitTransform: tapkee t-SNE requires n_components >= 2 (got "
                  << n_components << ").\n";
        return false;
    }
    if (!std::isfinite(theta) || theta < 0.0 || theta >= 1.0) {
        std::cerr << "TSNEOperation::fitTransform: theta must be finite and in [0.0, 1.0).\n";
        return false;
    }
    if (theta > 0.0 && n_components != 2) {
        std::cerr << "TSNEOperation::fitTransform: Barnes-Hut quadtree approximation (theta > 0) "
                     "supports only n_components == 2; use theta == 0.0 for exact >2D embedding.\n";
        return false;
    }
    if (!std::isfinite(perplexity) || perplexity < 1.0) {
        std::cerr << "TSNEOperation::fitTransform: perplexity must be finite and >= 1.0.\n";
        return false;
    }
    // t-SNE needs at least a few points to form meaningful neighborhoods
    if (features.n_cols < 4) {
        std::cerr << "TSNEOperation::fitTransform: Need at least 4 observations, got "
                  << features.n_cols << ".\n";
        return false;
    }
    if (!features.is_finite()) {
        std::cerr << "TSNEOperation::fitTransform: Feature matrix contains NaN or Inf values.\n";
        return false;
    }

    // Clamp perplexity to tapkee's valid range [1.0, (n_obs - 1) / 3.0] so
    // Barnes-Hut K = floor(3 * perplexity) <= n_obs - 1.
    double const max_perplexity = static_cast<double>(features.n_cols - 1) / 3.0;
    double const effective_perplexity = std::min(perplexity, max_perplexity);

    try {
        // ---- Safely center & scale Armadillo (col-major) → Eigen (col-major) ----
        // features is (n_features × n_observations).
        //
        // Tapkee's internal tsne::TSNE::run executes:
        //   zeroMean(X.data(), N, D);
        //   X.array() /= X.maxCoeff();
        // If every feature is constant across observations (all observations
        // identical, even when distinct features have different constant values),
        // or if extreme magnitudes overflow zeroMean, X becomes all-zero/NaN so
        // X.maxCoeff() == 0 and X /= 0 poisons X with NaN. VpTree::search then
        // rejects every node (NaN < DBL_MAX is false) and returns empty neighbor
        // vectors, triggering an out-of-bounds read at distances[m + 1].
        auto const n_feat = static_cast<Eigen::Index>(features.n_rows);
        auto const n_obs = static_cast<Eigen::Index>(features.n_cols);

        std::vector<double> row_mids(features.n_rows, 0.0);
        double global_half_range = 0.0;
        for (arma::uword r = 0; r < features.n_rows; ++r) {
            double row_min = features(r, 0);
            double row_max = row_min;
            for (arma::uword c = 1; c < features.n_cols; ++c) {
                double const v = features(r, c);
                row_min = std::min(row_min, v);
                row_max = std::max(row_max, v);
            }
            double const mid = 0.5 * row_min + 0.5 * row_max;
            row_mids[r] = mid;
            if (row_min != row_max) {
                double const span = std::max(row_max - mid, mid - row_min);
                global_half_range = std::max(global_half_range, span);
            }
        }

        if (!std::isfinite(global_half_range) || global_half_range <= 0.0) {
            std::cerr << "TSNEOperation::fitTransform: Feature matrix has zero variance across observations.\n";
            return false;
        }

        Eigen::MatrixXd eigen_data(n_feat, n_obs);
        double const inv_n_obs = 1.0 / static_cast<double>(n_obs);
        for (arma::uword r = 0; r < features.n_rows; ++r) {
            double const mid = row_mids[r];
            double row_sum = 0.0;
            for (arma::uword c = 0; c < features.n_cols; ++c) {
                double const scaled = (features(r, c) - mid) / global_half_range;
                eigen_data(static_cast<Eigen::Index>(r), static_cast<Eigen::Index>(c)) = scaled;
                row_sum += scaled;
            }
            double const row_mean = row_sum * inv_n_obs;
            for (arma::uword c = 0; c < features.n_cols; ++c) {
                eigen_data(static_cast<Eigen::Index>(r), static_cast<Eigen::Index>(c)) -= row_mean;
            }
        }

        double const max_coeff = eigen_data.maxCoeff();
        if (!eigen_data.allFinite() || !(max_coeff > 0.0) ||
            !(eigen_data.array() / max_coeff).allFinite()) {
            std::cerr << "TSNEOperation::fitTransform: Centered feature matrix is degenerate.\n";
            return false;
        }

        // ---- Run tapkee t-SNE ----
        // sne_theta > 0 engages Barnes-Hut approximation internally
        tapkee::TapkeeOutput output = tapkee::with((
                                                           tapkee::method = tapkee::tDistributedStochasticNeighborEmbedding,
                                                           tapkee::target_dimension = static_cast<tapkee::IndexType>(n_components),
                                                           tapkee::sne_perplexity = effective_perplexity,
                                                           tapkee::sne_theta = theta))
                                              .embedUsing(eigen_data);

        if (!output.embedding.allFinite()) {
            std::cerr << "TSNEOperation::fitTransform: t-SNE produced non-finite embedding.\n";
            _impl->trained = false;
            return false;
        }

        // ---- Convert Eigen embedding → Armadillo ----
        // output.embedding is (n_observations × n_components)
        auto const out_rows = output.embedding.rows();// n_observations
        auto const out_cols = output.embedding.cols();// n_components

        // We need (n_components × n_observations) to match mlpack convention
        Eigen::MatrixXd const transposed = output.embedding.transpose();

        result.set_size(static_cast<arma::uword>(out_cols),
                        static_cast<arma::uword>(out_rows));
        std::copy(transposed.data(),
                  transposed.data() + transposed.size(),
                  result.memptr());

        _impl->n_components = n_components;
        _impl->n_features = features.n_rows;
        _impl->trained = true;

        return true;

    } catch (std::exception const & e) {
        std::cerr << "TSNEOperation::fitTransform failed: " << e.what() << "\n";
        _impl->trained = false;
        return false;
    }
}

// ============================================================================
// transform — not supported for t-SNE
// ============================================================================

bool TSNEOperation::transform(
        arma::mat const & /*features*/,
        arma::mat & /*result*/) {
    std::cerr << "TSNEOperation::transform: t-SNE does not support out-of-sample projection.\n";
    return false;
}

// ============================================================================
// Accessors
// ============================================================================

std::size_t TSNEOperation::outputDimensions() const {
    return _impl->trained ? _impl->n_components : 0;
}

std::vector<double> TSNEOperation::explainedVarianceRatio() const {
    // Explained variance is not defined for t-SNE
    return {};
}

}// namespace MLCore
