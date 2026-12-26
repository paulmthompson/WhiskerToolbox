/**
 * @file TensorPCA.test.cpp
 * @brief Catch2 tests for the TensorPCA container transform
 *
 * Tests the TransformsV2 TensorPCA wrapper including:
 * - Container transform execution via ElementRegistry
 * - RowDescriptor preservation (TimeFrameIndex, Interval, Ordinal)
 * - Output shape and column names
 * - Input validation (non-2D, too few rows, bad n_components)
 * - Default parameter behavior
 */

#include "TransformsV2/algorithms/TensorPCA/TensorPCA.hpp"

#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TransformsV2/algorithms/TensorICA/TensorICA.hpp"
#include "TransformsV2/algorithms/TensorRobustPCA/TensorRobustPCA.hpp"
#include "TransformsV2/algorithms/TensorTSNE/TensorTSNE.hpp"
#include "TransformsV2/algorithms/TensorTemporalNeighbors/TensorTemporalNeighbors.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace Neuralyzer::Transforms::V2;
using namespace Neuralyzer::Transforms::V2::Examples;

// ============================================================================
// Helpers
// ============================================================================

namespace {

std::shared_ptr<TimeIndexStorage> makeDenseTimeStorage(std::size_t count) {
    return TimeIndexStorageFactory::createDenseFromZero(count);
}

/**
 * @brief Create a 2D tensor with high-variance feature 0 and low-variance feature 1-3
 *
 * 20 observations × 4 features. Feature 0 has values [0, 19], others are small.
 * PCA should capture most variance in PC1.
 */
TensorData makeOrdinalTestTensor() {
    constexpr std::size_t rows = 20;
    constexpr std::size_t cols = 4;
    std::vector<float> data(rows * cols, 0.0f);

    for (std::size_t r = 0; r < rows; ++r) {
        data[r * cols + 0] = static_cast<float>(r);        // high variance
        data[r * cols + 1] = 0.01f * static_cast<float>(r);// low variance
        data[r * cols + 2] = 0.001f;                       // near-constant
        data[r * cols + 3] = -0.001f;                      // near-constant
    }

    return TensorData::createOrdinal2D(data, rows, cols,
                                       {"feat_a", "feat_b", "feat_c", "feat_d"});
}

TensorData makeTimeSeriesTestTensor() {
    constexpr std::size_t rows = 20;
    constexpr std::size_t cols = 4;
    std::vector<float> data(rows * cols, 0.0f);

    for (std::size_t r = 0; r < rows; ++r) {
        data[r * cols + 0] = static_cast<float>(r);
        data[r * cols + 1] = 0.01f * static_cast<float>(r);
        data[r * cols + 2] = 0.001f;
        data[r * cols + 3] = -0.001f;
    }

    auto ts = makeDenseTimeStorage(rows);
    auto tf = createLinearTimeFrame(rows + 10);

    return TensorData::createTimeSeries2D(
            data, rows, cols, ts, tf, {"feat_a", "feat_b", "feat_c", "feat_d"});
}

TensorData makeIntervalTestTensor() {
    constexpr std::size_t rows = 20;
    constexpr std::size_t cols = 4;
    std::vector<float> data(rows * cols, 0.0f);

    for (std::size_t r = 0; r < rows; ++r) {
        data[r * cols + 0] = static_cast<float>(r);
        data[r * cols + 1] = 0.01f * static_cast<float>(r);
        data[r * cols + 2] = 0.001f;
        data[r * cols + 3] = -0.001f;
    }

    std::vector<TimeFrameInterval> intervals;
    for (std::size_t i = 0; i < rows; ++i) {
        auto start = TimeFrameIndex(static_cast<int64_t>(i * 10));
        auto end = TimeFrameIndex(static_cast<int64_t>(i * 10 + 9));
        intervals.push_back({start, end});
    }
    auto tf = createLinearTimeFrame(rows * 10 + 20);

    return TensorData::createFromIntervals(
            data, rows, cols, intervals, tf, {"feat_a", "feat_b", "feat_c", "feat_d"});
}

}// namespace

// ============================================================================
// Container transform registration
// ============================================================================

TEST_CASE("TensorPCA is registered in ElementRegistry", "[TransformsV2][TensorPCA]") {
    auto & registry = ElementRegistry::instance();
    REQUIRE(registry.isContainerTransform("TensorPCA"));
}

// ============================================================================
// Basic execution — ordinal rows
// ============================================================================

TEST_CASE("TensorPCA reduces ordinal tensor", "[TransformsV2][TensorPCA]") {
    auto & registry = ElementRegistry::instance();
    auto input = makeOrdinalTestTensor();
    ComputeContext const ctx;

    TensorPCAParams params;
    params.n_components = 2;

    auto result = registry.executeContainerTransform<TensorData, TensorData, TensorPCAParams>(
            "TensorPCA", input, params, ctx);

    REQUIRE(result != nullptr);

    SECTION("output shape is (20, 2)") {
        REQUIRE(result->ndim() == 2);
        REQUIRE(result->numRows() == 20);
        REQUIRE(result->numColumns() == 2);
    }

    SECTION("output row type is Ordinal") {
        REQUIRE(result->rowType() == RowType::Ordinal);
    }

    SECTION("output has PC column names") {
        REQUIRE(result->hasNamedColumns());
        auto names = result->columnNames();
        REQUIRE(names.size() == 2);
        REQUIRE(names[0] == "PC1");
        REQUIRE(names[1] == "PC2");
    }
}

// ============================================================================
// RowDescriptor preservation — TimeFrameIndex
// ============================================================================

TEST_CASE("TensorPCA preserves TimeFrameIndex rows", "[TransformsV2][TensorPCA]") {
    auto & registry = ElementRegistry::instance();
    auto input = makeTimeSeriesTestTensor();
    ComputeContext const ctx;

    TensorPCAParams params;
    params.n_components = 2;

    auto result = registry.executeContainerTransform<TensorData, TensorData, TensorPCAParams>(
            "TensorPCA", input, params, ctx);

    REQUIRE(result != nullptr);
    REQUIRE(result->rowType() == RowType::TimeFrameIndex);
    REQUIRE(result->numRows() == input.numRows());
    REQUIRE(result->getTimeFrame() != nullptr);
}

// ============================================================================
// RowDescriptor preservation — Interval
// ============================================================================

TEST_CASE("TensorPCA preserves Interval rows", "[TransformsV2][TensorPCA]") {
    auto & registry = ElementRegistry::instance();
    auto input = makeIntervalTestTensor();
    ComputeContext const ctx;

    TensorPCAParams params;
    params.n_components = 2;

    auto result = registry.executeContainerTransform<TensorData, TensorData, TensorPCAParams>(
            "TensorPCA", input, params, ctx);

    REQUIRE(result != nullptr);
    REQUIRE(result->rowType() == RowType::Interval);
    REQUIRE(result->numRows() == input.numRows());
    REQUIRE(result->getTimeFrame() != nullptr);
}

// ============================================================================
// Default parameters
// ============================================================================

TEST_CASE("TensorPCA uses default n_components=2 when unset", "[TransformsV2][TensorPCA]") {
    auto & registry = ElementRegistry::instance();
    auto input = makeOrdinalTestTensor();// 4 features
    ComputeContext const ctx;

    TensorPCAParams const params;
    // leave n_components and scale unset

    auto result = registry.executeContainerTransform<TensorData, TensorData, TensorPCAParams>(
            "TensorPCA", input, params, ctx);

    REQUIRE(result != nullptr);
    REQUIRE(result->numColumns() == 2);
}

// ============================================================================
// Edge cases: validation
// ============================================================================

TEST_CASE("TensorPCA rejects n_components > num_cols", "[TransformsV2][TensorPCA]") {
    auto & registry = ElementRegistry::instance();
    auto input = makeOrdinalTestTensor();// 4 features
    ComputeContext const ctx;

    TensorPCAParams params;
    params.n_components = 10;// > 4

    auto result = registry.executeContainerTransform<TensorData, TensorData, TensorPCAParams>(
            "TensorPCA", input, params, ctx);

    REQUIRE(result == nullptr);
}

TEST_CASE("TensorPCA rejects tensor with 1 row", "[TransformsV2][TensorPCA]") {
    auto & registry = ElementRegistry::instance();
    ComputeContext const ctx;

    std::vector<float> const data{1.0f, 2.0f, 3.0f};
    auto input = TensorData::createOrdinal2D(data, 1, 3);

    TensorPCAParams params;
    params.n_components = 2;

    auto result = registry.executeContainerTransform<TensorData, TensorData, TensorPCAParams>(
            "TensorPCA", input, params, ctx);

    REQUIRE(result == nullptr);
}

// ============================================================================
// Progress reporting
// ============================================================================

TEST_CASE("TensorPCA reports progress", "[TransformsV2][TensorPCA]") {
    auto input = makeOrdinalTestTensor();
    ComputeContext ctx;

    std::vector<int> progress_values;
    ctx.progress = [&](int p) {
        progress_values.push_back(p);
    };

    TensorPCAParams params;
    params.n_components = 2;

    auto result = tensorPCA(input, params, ctx);
    REQUIRE(result != nullptr);

    // Should have reported 0, 10, 80, 100
    REQUIRE(progress_values.size() >= 3);
    REQUIRE(progress_values.front() == 0);
    REQUIRE(progress_values.back() == 100);
}

// ============================================================================
// Cancellation
// ============================================================================

TEST_CASE("TensorPCA respects cancellation", "[TransformsV2][TensorPCA]") {
    auto input = makeOrdinalTestTensor();
    ComputeContext ctx;

    std::atomic<bool> cancel_flag{true};
    ctx.is_cancelled = [&]() -> bool { return cancel_flag.load(); };

    TensorPCAParams params;
    params.n_components = 2;

    auto result = tensorPCA(input, params, ctx);
    REQUIRE(result == nullptr);
}

// ============================================================================
// Integration: TensorTemporalNeighbors (NaN) -> TensorPCA must not crash
// ============================================================================

TEST_CASE("TensorPCA after TensorTemporalNeighbors NaN uses Propagate by default",
          "[TransformsV2][TensorPCA][integration]") {

    // Simulate the user's workflow: 6001 x 192 feature tensor, but use a
    // smaller tensor (50 x 4) that reproduces the same failure mode.
    // TensorTemporalNeighbors with NaN boundary produces columns containing
    // NaN at the edges. With Propagate (default), PCA skips NaN rows and
    // fills them with NaN in the output.

    constexpr std::size_t rows = 50;
    constexpr std::size_t cols = 4;
    std::vector<float> data(rows * cols);
    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t c = 0; c < cols; ++c) {
            data[r * cols + c] = static_cast<float>(r * cols + c);
        }
    }

    auto ts = makeDenseTimeStorage(rows);
    auto tf = createLinearTimeFrame(rows + 10);
    auto input = std::make_shared<TensorData>(
            TensorData::createTimeSeries2D(data, rows, cols, ts, tf,
                                           {"f0", "f1", "f2", "f3"}));

    // Step 1: TensorTemporalNeighbors with NaN boundary + lead_range=1
    // This adds NaN-filled columns for out-of-bounds rows.
    DataTypeVariant const input_var{input};

    TransformPipeline pipeline;
    {
        TensorTemporalNeighborParams tn_params;
        tn_params.lag_range = 0;
        tn_params.lag_step = 1;
        tn_params.lead_range = 1;
        tn_params.lead_step = 1;
        tn_params.boundary_policy = BoundaryPolicy::NaN;
        tn_params.include_original = true;
        pipeline.addStep("TensorTemporalNeighbors", tn_params);
    }

    // Execute step 1 — should succeed
    auto step1_res = executePipeline(input_var, pipeline);
    REQUIRE(step1_res.has_value());
    auto const & step1_result = *step1_res;
    auto const * tensor1_ptr = std::get_if<std::shared_ptr<TensorData>>(&step1_result);
    REQUIRE(tensor1_ptr != nullptr);
    REQUIRE(*tensor1_ptr != nullptr);

    // Verify NaN is present (last row, lead columns)
    auto flat1 = (*tensor1_ptr)->materializeFlat();
    std::size_t const out_cols = (*tensor1_ptr)->numColumns();
    // Last row should have NaN in the lead columns
    bool has_nan = false;
    for (std::size_t c = cols; c < out_cols; ++c) {
        if (std::isnan(flat1[(rows - 1) * out_cols + c])) {
            has_nan = true;
            break;
        }
    }
    REQUIRE(has_nan);

    // Step 2: TensorPCA on the NaN-containing output — Propagate skips NaN rows
    TransformPipeline pca_pipeline;
    {
        TensorPCAParams pca_params;
        pca_params.n_components = 2;
        // nan_policy defaults to Propagate
        pca_pipeline.addStep("TensorPCA", pca_params);
    }

    auto pca_res = executePipeline(step1_result, pca_pipeline);
    REQUIRE(pca_res.has_value());
    auto const & pca_result = *pca_res;
    auto const * pca_ptr = std::get_if<std::shared_ptr<TensorData>>(&pca_result);
    REQUIRE(pca_ptr != nullptr);
    REQUIRE(*pca_ptr != nullptr);

    // Propagate: same row count as input, NaN rows get NaN-filled output
    CHECK((*pca_ptr)->numRows() == rows);
    CHECK((*pca_ptr)->numColumns() == 2);

    // Last row should have NaN in at least one output column (was NaN in input)
    auto pca_flat = (*pca_ptr)->materializeFlat();
    std::size_t const pca_cols = (*pca_ptr)->numColumns();
    bool last_row_has_nan = false;
    for (std::size_t c = 0; c < pca_cols; ++c) {
        if (std::isnan(pca_flat[(rows - 1) * pca_cols + c])) {
            last_row_has_nan = true;
            break;
        }
    }
    CHECK(last_row_has_nan);
}

TEST_CASE("TensorPCA after TensorTemporalNeighbors Drop succeeds",
          "[TransformsV2][TensorPCA][integration]") {

    // Same workflow but with Drop boundary policy — no NaN, PCA should succeed.
    constexpr std::size_t rows = 50;
    constexpr std::size_t cols = 4;
    std::vector<float> data(rows * cols);
    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t c = 0; c < cols; ++c) {
            data[r * cols + c] = static_cast<float>(r * cols + c);
        }
    }

    auto ts = makeDenseTimeStorage(rows);
    auto tf = createLinearTimeFrame(rows + 10);
    auto input = std::make_shared<TensorData>(
            TensorData::createTimeSeries2D(data, rows, cols, ts, tf,
                                           {"f0", "f1", "f2", "f3"}));

    // Step 1: TensorTemporalNeighbors with Drop boundary
    DataTypeVariant const input_var{input};

    TransformPipeline tn_pipeline;
    {
        TensorTemporalNeighborParams tn_params;
        tn_params.lag_range = 1;
        tn_params.lag_step = 1;
        tn_params.lead_range = 1;
        tn_params.lead_step = 1;
        tn_params.boundary_policy = BoundaryPolicy::Drop;
        tn_params.include_original = true;
        tn_pipeline.addStep("TensorTemporalNeighbors", tn_params);
    }

    auto step1_res = executePipeline(input_var, tn_pipeline);
    REQUIRE(step1_res.has_value());
    auto const & step1_result = *step1_res;
    auto const * tensor1_ptr = std::get_if<std::shared_ptr<TensorData>>(&step1_result);
    REQUIRE(tensor1_ptr != nullptr);
    REQUIRE(*tensor1_ptr != nullptr);
    // Drop boundary removes first and last row
    REQUIRE((*tensor1_ptr)->numRows() == rows - 2);

    // Step 2: TensorPCA on clean data — should succeed
    TransformPipeline pca_pipeline;
    {
        TensorPCAParams pca_params;
        pca_params.n_components = 2;
        pca_pipeline.addStep("TensorPCA", pca_params);
    }

    auto pca_res = executePipeline(step1_result, pca_pipeline);
    REQUIRE(pca_res.has_value());
    auto const & pca_result = *pca_res;
    auto const * pca_ptr = std::get_if<std::shared_ptr<TensorData>>(&pca_result);
    REQUIRE(pca_ptr != nullptr);
    REQUIRE(*pca_ptr != nullptr);
    CHECK((*pca_ptr)->numRows() == rows - 2);
    CHECK((*pca_ptr)->numColumns() == 2);
}

// ============================================================================
// NaN policy: direct unit tests
// ============================================================================

namespace {

/// Create a 20x4 ordinal tensor with NaN in rows 0 and 19
TensorData makeNaNOrdinalTensor() {
    constexpr std::size_t rows = 20;
    constexpr std::size_t cols = 4;
    std::vector<float> data(rows * cols, 0.0f);
    float const nan_val = std::numeric_limits<float>::quiet_NaN();

    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t c = 0; c < cols; ++c) {
            data[r * cols + c] = static_cast<float>(r * cols + c);
        }
    }
    // Inject NaN in first and last row
    data[0 * cols + 2] = nan_val;
    data[(rows - 1) * cols + 1] = nan_val;

    return TensorData::createOrdinal2D(data, rows, cols,
                                       {"f0", "f1", "f2", "f3"});
}

/// Create a 20x4 time-series tensor with NaN in rows 0 and 19
TensorData makeNaNTimeSeriesTensor() {
    constexpr std::size_t rows = 20;
    constexpr std::size_t cols = 4;
    std::vector<float> data(rows * cols, 0.0f);
    float const nan_val = std::numeric_limits<float>::quiet_NaN();

    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t c = 0; c < cols; ++c) {
            data[r * cols + c] = static_cast<float>(r * cols + c);
        }
    }
    data[0 * cols + 2] = nan_val;
    data[(rows - 1) * cols + 1] = nan_val;

    auto ts = makeDenseTimeStorage(rows);
    auto tf = createLinearTimeFrame(rows + 10);
    return TensorData::createTimeSeries2D(data, rows, cols, ts, tf,
                                          {"f0", "f1", "f2", "f3"});
}

}// namespace

TEST_CASE("TensorPCA NaN policy Fail returns nullptr", "[TransformsV2][TensorPCA][nan]") {
    auto input = makeNaNOrdinalTensor();
    ComputeContext const ctx;

    TensorPCAParams params;
    params.n_components = 2;
    params.nan_policy = NaNPolicy::Fail;

    auto result = tensorPCA(input, params, ctx);
    REQUIRE(result == nullptr);
}

TEST_CASE("TensorPCA NaN policy Propagate preserves row count", "[TransformsV2][TensorPCA][nan]") {
    auto input = makeNaNOrdinalTensor();
    ComputeContext const ctx;

    TensorPCAParams params;
    params.n_components = 2;
    params.nan_policy = NaNPolicy::Propagate;

    auto result = tensorPCA(input, params, ctx);
    REQUIRE(result != nullptr);
    CHECK(result->numRows() == 20);
    CHECK(result->numColumns() == 2);

    // Rows 0 and 19 should be NaN
    auto flat = result->materializeFlat();
    CHECK(std::isnan(flat[0]));            // row 0, col 0
    CHECK(std::isnan(flat[1]));            // row 0, col 1
    CHECK(std::isnan(flat[19U * 2U]));     // row 19, col 0
    CHECK(std::isnan(flat[19U * 2U + 1U]));// row 19, col 1

    // Row 1 should be finite
    CHECK(std::isfinite(flat[1U * 2U]));
    CHECK(std::isfinite(flat[1U * 2U + 1U]));
}

TEST_CASE("TensorPCA NaN policy Drop reduces row count", "[TransformsV2][TensorPCA][nan]") {
    auto input = makeNaNOrdinalTensor();
    ComputeContext const ctx;

    TensorPCAParams params;
    params.n_components = 2;
    params.nan_policy = NaNPolicy::Drop;

    auto result = tensorPCA(input, params, ctx);
    REQUIRE(result != nullptr);
    CHECK(result->numRows() == 18);// 20 - 2 NaN rows
    CHECK(result->numColumns() == 2);

    // All output values should be finite
    auto flat = result->materializeFlat();
    for (float i: flat) {
        CHECK(std::isfinite(i));
    }
}

TEST_CASE("TensorPCA NaN policy Propagate preserves TimeFrameIndex", "[TransformsV2][TensorPCA][nan]") {
    auto input = makeNaNTimeSeriesTensor();
    ComputeContext const ctx;

    TensorPCAParams params;
    params.n_components = 2;
    params.nan_policy = NaNPolicy::Propagate;

    auto result = tensorPCA(input, params, ctx);
    REQUIRE(result != nullptr);
    CHECK(result->numRows() == 20);
    CHECK(result->rowType() == RowType::TimeFrameIndex);
    CHECK(result->getTimeFrame() != nullptr);
}

TEST_CASE("TensorPCA NaN policy Drop filters TimeFrameIndex", "[TransformsV2][TensorPCA][nan]") {
    auto input = makeNaNTimeSeriesTensor();
    ComputeContext const ctx;

    TensorPCAParams params;
    params.n_components = 2;
    params.nan_policy = NaNPolicy::Drop;

    auto result = tensorPCA(input, params, ctx);
    REQUIRE(result != nullptr);
    CHECK(result->numRows() == 18);
    CHECK(result->rowType() == RowType::TimeFrameIndex);
    CHECK(result->getTimeFrame() != nullptr);
}

TEST_CASE("TensorPCA clean data bypasses NaN filter", "[TransformsV2][TensorPCA][nan]") {
    // No NaN — should work identically regardless of policy
    auto input = makeOrdinalTestTensor();
    ComputeContext const ctx;

    TensorPCAParams params;
    params.n_components = 2;
    params.nan_policy = NaNPolicy::Propagate;

    auto result = tensorPCA(input, params, ctx);
    REQUIRE(result != nullptr);
    CHECK(result->numRows() == 20);
    CHECK(result->numColumns() == 2);
}

TEST_CASE("TensorPCA -> TensorTSNE propagates RowType::EntityId zero-copy and filters under NaNPolicy::Drop",
          "[TransformsV2][TensorPCA][TensorTSNE][EntityId]") {
    constexpr std::size_t kRows = 24;
    constexpr std::size_t kCols = 4;
    std::vector<EntityId> raw_ids;
    raw_ids.reserve(kRows);
    std::vector<float> clean_flat(kRows * kCols, 0.0f);
    for (std::size_t r = 0; r < kRows; ++r) {
        raw_ids.emplace_back(1000ULL + r);
        auto const rf = static_cast<float>(r);
        clean_flat[r * kCols + 0] = rf * 1.1f;
        clean_flat[r * kCols + 1] = std::sin(rf * 0.3f) * 5.0f;
        clean_flat[r * kCols + 2] = rf * -0.7f + 2.0f;
        clean_flat[r * kCols + 3] = std::cos(rf * 0.2f) * 3.0f;
    }
    auto shared_ids = std::make_shared<std::vector<EntityId> const>(raw_ids);
    auto const clean_input = TensorData::createFromEntityIds(
            clean_flat, kRows, kCols, shared_ids, nullptr, {"f0", "f1", "f2", "f3"});

    ComputeContext const ctx;

    // 1. Clean input + NaNPolicy::Propagate: O(1) zero-copy pointer sharing across PCA -> t-SNE
    TensorPCAParams pca_propagate;
    pca_propagate.n_components = 3;
    pca_propagate.nan_policy = NaNPolicy::Propagate;
    auto const pca_out = tensorPCA(clean_input, pca_propagate, ctx);
    REQUIRE(pca_out != nullptr);
    REQUIRE(pca_out->rowType() == RowType::EntityId);
    CHECK(pca_out->rows().entityIdsPtr().get() == shared_ids.get());

    TensorTSNEParams tsne_propagate;
    tsne_propagate.n_components = 2;
    tsne_propagate.perplexity = 5.0;
    tsne_propagate.nan_policy = NaNPolicy::Propagate;
    auto const tsne_out = tensorTSNE(*pca_out, tsne_propagate, ctx);
    REQUIRE(tsne_out != nullptr);
    REQUIRE(tsne_out->rowType() == RowType::EntityId);
    CHECK(tsne_out->rows().entityIdsPtr().get() == shared_ids.get());

    // 2. Clean input + NaNPolicy::Drop: identity valid_indices ALSO shares entityIdsPtr() zero-copy!
    TensorPCAParams pca_drop_clean;
    pca_drop_clean.n_components = 2;
    pca_drop_clean.nan_policy = NaNPolicy::Drop;
    auto const pca_clean_drop = tensorPCA(clean_input, pca_drop_clean, ctx);
    REQUIRE(pca_clean_drop != nullptr);
    REQUIRE(pca_clean_drop->rowType() == RowType::EntityId);
    CHECK(pca_clean_drop->rows().entityIdsPtr().get() == shared_ids.get());

    // 3. NaN rows + NaNPolicy::Drop: filters surviving EntityIds in exact row order
    std::vector<float> nan_flat = clean_flat;
    nan_flat[3 * kCols + 1] = std::numeric_limits<float>::quiet_NaN();
    nan_flat[11 * kCols + 2] = std::numeric_limits<float>::quiet_NaN();
    auto const nan_input = TensorData::createFromEntityIds(
            nan_flat, kRows, kCols, shared_ids, nullptr, {"f0", "f1", "f2", "f3"});

    auto const pca_dropped = tensorPCA(nan_input, pca_drop_clean, ctx);
    REQUIRE(pca_dropped != nullptr);
    REQUIRE(pca_dropped->rowType() == RowType::EntityId);
    REQUIRE(pca_dropped->numRows() == kRows - 2);
    auto const surviving = pca_dropped->rows().entityIds();
    std::size_t out_idx = 0;
    for (std::size_t r = 0; r < kRows; ++r) {
        if (r == 3 || r == 11) {
            continue;
        }
        CHECK(surviving[out_idx++] == EntityId{1000ULL + r});
    }
}

TEST_CASE("Tensor dimensionality reduction transforms materialize non-Armadillo storage and emit Drop survivor mapping",
          "[TensorPCA][TransformsV2]") {
    constexpr std::size_t kRows = 10U;
    std::vector<ColumnSource> lazy_cols;
    lazy_cols.push_back(ColumnSource{
            .name = "col0",
            .provider = []() {
                std::vector<float> v(kRows, 0.0f);
                for (std::size_t r = 0U; r < kRows; ++r) {
                    v[r] = static_cast<float>(r) * 1.5f;
                }
                v[4] = std::numeric_limits<float>::quiet_NaN();
                return v;
            },
            .cache = std::nullopt});
    lazy_cols.push_back(ColumnSource{
            .name = "col1",
            .provider = []() {
                std::vector<float> v(kRows, 0.0f);
                for (std::size_t r = 0U; r < kRows; ++r) {
                    v[r] = static_cast<float>(r % 3U) - 0.5f;
                }
                return v;
            },
            .cache = std::nullopt});

    auto const lazy_tensor = std::make_shared<TensorData>(
            TensorData::createFromLazyColumns(kRows, std::move(lazy_cols), RowDescriptor::ordinal(kRows)));

    for (char const * tname: {"TensorPCA", "TensorICA", "TensorTSNE", "TensorRobustPCA"}) {
        TransformPipeline pipeline;
        if (std::string(tname) == "TensorPCA") {
            TensorPCAParams p;
            p.n_components = 1U;
            p.nan_policy = NaNPolicy::Drop;
            pipeline.addStep(tname, p);
        } else if (std::string(tname) == "TensorICA") {
            TensorICAParams p;
            p.nan_policy = NaNPolicy::Drop;
            pipeline.addStep(tname, p);
        } else if (std::string(tname) == "TensorTSNE") {
            TensorTSNEParams p;
            p.n_components = 2U;
            p.perplexity = 2.0;
            p.nan_policy = NaNPolicy::Drop;
            pipeline.addStep(tname, p);
        } else {
            TensorRobustPCAParams p;
            p.n_components = 1U;
            p.max_iter = 20U;
            p.nan_policy = NaNPolicy::Drop;
            pipeline.addStep(tname, p);
        }

        PipelineExecutionProvenance prov{};
        auto const res = executePipelineWithProvenance(DataTypeVariant{lazy_tensor}, pipeline, prov);
        INFO("Transform: " << tname);
        REQUIRE(res.has_value());
        auto const * bm =
                std::get_if<Neuralyzer::Entity::Lineage::BitmaskSurvivor1To1>(&prov.mapping);
        REQUIRE(bm != nullptr);
        CHECK(bm->sourceCount() == kRows);
        CHECK(bm->survivorCount() == kRows - 1U);
        CHECK_FALSE(bm->survived(4U));
    }
}
