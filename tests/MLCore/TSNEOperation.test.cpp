/**
 * @file TSNEOperation.test.cpp
 * @brief Catch2 tests for TSNEOperation (tapkee t-SNE wrapper)
 */

#include "MLCore/models/unsupervised/TSNEOperation.hpp"

#include "MLCore/models/MLModelParameters.hpp"

#include <catch2/catch_test_macros.hpp>

#include <armadillo>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

using namespace MLCore;

// ============================================================================
// Helpers
// ============================================================================

namespace {

/// Create a simple test matrix: 3 features × 30 observations
/// with separable clusters for t-SNE to find.
arma::mat makeClusteredData() {
    constexpr arma::uword n_feat = 3;
    constexpr arma::uword n_obs = 30;
    arma::mat data(n_feat, n_obs, arma::fill::zeros);

    // Cluster A: first 15 points near (0,0,0)
    for (arma::uword i = 0; i < 15; ++i) {
        data(0, i) = 0.1 * static_cast<double>(i);
        data(1, i) = 0.1 * static_cast<double>(i);
        data(2, i) = 0.1 * static_cast<double>(i);
    }
    // Cluster B: next 15 points near (10,10,10)
    for (arma::uword i = 15; i < 30; ++i) {
        data(0, i) = 10.0 + 0.1 * static_cast<double>(i - 15);
        data(1, i) = 10.0 + 0.1 * static_cast<double>(i - 15);
        data(2, i) = 10.0 + 0.1 * static_cast<double>(i - 15);
    }
    return data;
}

}// namespace

// ============================================================================
// Metadata
// ============================================================================

TEST_CASE("TSNEOperation metadata", "[MLCore][t-SNE]") {
    TSNEOperation tsne;

    REQUIRE(tsne.getName() == "t-SNE");
    REQUIRE(tsne.getTaskType() == MLTaskType::DimensionalityReduction);
    REQUIRE_FALSE(tsne.isTrained());
    REQUIRE(tsne.numFeatures() == 0);
    REQUIRE(tsne.outputDimensions() == 0);
    REQUIRE(tsne.explainedVarianceRatio().empty());

    auto defaults = tsne.getDefaultParameters();
    REQUIRE(defaults != nullptr);
    auto * p = dynamic_cast<TSNEParameters *>(defaults.get());
    REQUIRE(p != nullptr);
    REQUIRE(p->n_components == 2);
    REQUIRE(p->perplexity == 30.0);
    REQUIRE(p->theta == 0.5);
}

// ============================================================================
// Basic fitTransform
// ============================================================================

TEST_CASE("TSNEOperation fitTransform produces correct shape", "[MLCore][t-SNE]") {
    TSNEOperation tsne;
    auto data = makeClusteredData();// 3 × 30

    TSNEParameters params;
    params.n_components = 2;
    params.perplexity = 5.0;// small perplexity for small dataset

    arma::mat result;
    bool const ok = tsne.fitTransform(data, &params, result);

    REQUIRE(ok);
    REQUIRE(result.n_rows == 2);
    REQUIRE(result.n_cols == 30);
    REQUIRE(tsne.isTrained());
    REQUIRE(tsne.numFeatures() == 3);
    REQUIRE(tsne.outputDimensions() == 2);
}

// ============================================================================
// transform() is unsupported
// ============================================================================

TEST_CASE("TSNEOperation transform returns false", "[MLCore][t-SNE]") {
    TSNEOperation tsne;
    auto data = makeClusteredData();

    TSNEParameters params;
    params.n_components = 2;
    params.perplexity = 5.0;

    arma::mat result;
    tsne.fitTransform(data, &params, result);

    arma::mat new_result;
    REQUIRE_FALSE(tsne.transform(data, new_result));
}

// ============================================================================
// Edge cases
// ============================================================================

TEST_CASE("TSNEOperation rejects empty data", "[MLCore][t-SNE]") {
    TSNEOperation tsne;
    arma::mat const empty;
    TSNEParameters params;

    arma::mat result;
    REQUIRE_FALSE(tsne.fitTransform(empty, &params, result));
    REQUIRE_FALSE(tsne.isTrained());
}

TEST_CASE("TSNEOperation rejects too few observations", "[MLCore][t-SNE]") {
    TSNEOperation tsne;
    arma::mat const small(3, 2, arma::fill::randu);// only 2 observations
    TSNEParameters params;
    params.perplexity = 1.0;

    arma::mat result;
    REQUIRE_FALSE(tsne.fitTransform(small, &params, result));
}

TEST_CASE("TSNEOperation rejects zero n_components", "[MLCore][t-SNE]") {
    TSNEOperation tsne;
    auto data = makeClusteredData();
    TSNEParameters params;
    params.n_components = 0;

    arma::mat result;
    REQUIRE_FALSE(tsne.fitTransform(data, &params, result));
}

TEST_CASE("TSNEOperation clamps excessive perplexity", "[MLCore][t-SNE]") {
    TSNEOperation tsne;
    auto data = makeClusteredData();// 30 observations

    TSNEParameters params;
    params.n_components = 2;
    params.perplexity = 100.0;// too high for 30 points

    arma::mat result;
    // Should succeed — implementation clamps perplexity internally
    bool const ok = tsne.fitTransform(data, &params, result);
    REQUIRE(ok);
    REQUIRE(result.n_rows == 2);
    REQUIRE(result.n_cols == 30);
}

TEST_CASE("TSNEOperation works with default parameters", "[MLCore][t-SNE]") {
    TSNEOperation tsne;

    // 50 observations to ensure default perplexity=30 is valid
    arma::mat data(5, 100, arma::fill::randu);

    arma::mat result;
    bool const ok = tsne.fitTransform(data, nullptr, result);
    REQUIRE(ok);
    REQUIRE(result.n_rows == 2);
    REQUIRE(result.n_cols == 100);
}

TEST_CASE("TSNEOperation rejects identical observations with distinct constant features",
          "[MLCore][t-SNE]") {
    TSNEOperation tsne;

    // 12 features × 4 identical observations (global min != max, per-feature variance == 0)
    arma::vec const col = {1.0, -0.25, 1.5, -0.75, 2.0, -1.25,
                           1.0, -0.25, 1.5, -0.75, 2.0, -1.25};
    arma::mat data(col.n_elem, 4);
    for (arma::uword c = 0; c < data.n_cols; ++c) {
        data.col(c) = col;
    }

    TSNEParameters params;
    params.n_components = 2;
    params.perplexity = 1.0;
    params.theta = 0.5;

    arma::mat result;
    REQUIRE_FALSE(tsne.fitTransform(data, &params, result));
    REQUIRE_FALSE(tsne.isTrained());
}

TEST_CASE("TSNEOperation handles near-constant features without zeroMean cancellation crash",
          "[MLCore][t-SNE]") {
    TSNEOperation tsne;

    // Without safe midpoint centering, (1 + 1 + 1 + (1 - eps/2)) / 4 rounds to 1.0,
    // leaving centered maxCoeff == 0.0 and causing tapkee X /= 0.0 -> NaN.
    constexpr double eps_half = std::numeric_limits<double>::epsilon() * 0.5;
    arma::mat data(2, 4);
    data.row(0) = arma::rowvec{1.0, 1.0, 1.0, 1.0 - eps_half};
    data.row(1) = arma::rowvec{5.0, 5.0, 5.0, 5.0};

    TSNEParameters params;
    params.n_components = 2;
    params.perplexity = 1.0;
    params.theta = 0.5;

    arma::mat result;
    bool const ok = tsne.fitTransform(data, &params, result);
    REQUIRE(ok);
    REQUIRE(result.n_rows == 2);
    REQUIRE(result.n_cols == 4);
    REQUIRE(result.is_finite());
}

TEST_CASE("TSNEOperation handles extreme finite magnitudes without zeroMean overflow",
          "[MLCore][t-SNE]") {
    TSNEOperation tsne;

    arma::mat data(2, 4);
    data.row(0) = arma::rowvec{1e308, 1e308, 1e308, -1e308};
    data.row(1) = arma::rowvec{-1e308, 0.0, 0.0, 1e308};

    TSNEParameters params;
    params.n_components = 2;
    params.perplexity = 1.0;
    params.theta = 0.5;

    arma::mat result;
    bool const ok = tsne.fitTransform(data, &params, result);
    REQUIRE(ok);
    REQUIRE(result.n_rows == 2);
    REQUIRE(result.n_cols == 4);
    REQUIRE(result.is_finite());
}

TEST_CASE("TSNEOperation clamps perplexity to (n_obs - 1) / 3", "[MLCore][t-SNE]") {
    TSNEOperation tsne;

    // For n_obs = 4, tapkee allows perplexity <= (4 - 1) / 3 = 1.0 (not 4 / 3 = 1.333).
    arma::mat data(3, 4);
    data.col(0) = arma::vec{0.0, 0.0, 0.0};
    data.col(1) = arma::vec{1.0, 0.0, 0.0};
    data.col(2) = arma::vec{0.0, 1.0, 0.0};
    data.col(3) = arma::vec{0.0, 0.0, 1.0};

    TSNEParameters params;
    params.n_components = 2;
    params.perplexity = 1.2;
    params.theta = 0.5;

    arma::mat result;
    bool const ok = tsne.fitTransform(data, &params, result);
    REQUIRE(ok);
    REQUIRE(result.n_rows == 2);
    REQUIRE(result.n_cols == 4);
    REQUIRE(result.is_finite());
}
