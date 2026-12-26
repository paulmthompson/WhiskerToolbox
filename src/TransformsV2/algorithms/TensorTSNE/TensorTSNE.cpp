/**
 * @file TensorTSNE.cpp
 * @brief Implementation of t-SNE container transform wrapper
 */

#include "TensorTSNE.hpp"

#include "CoreMath/non_finite_rows.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "MLCore/models/MLModelParameters.hpp"
#include "MLCore/models/unsupervised/TSNEOperation.hpp"
#include "Tensors/TensorData.hpp"
#include "TransformsV2/utils/DimReductionOutputBuilder.hpp"
#include "TransformsV2/utils/NaNPolicy.hpp"
#include "core/ComputeContext.hpp"

#include <string>
#include <vector>

namespace Neuralyzer::Transforms::V2::Examples {

auto tensorTSNE(
        TensorData const & input,
        TensorTSNEParams const & params,
        ComputeContext const & ctx) -> std::shared_ptr<TensorData> {

    // Validate input is 2D
    if (input.ndim() != 2) {
        ctx.logMessage("TensorTSNE: Input must be 2D, got " +
                       std::to_string(input.ndim()) + "D");
        return nullptr;
    }

    std::size_t const num_rows = input.numRows();
    std::size_t const num_cols = input.numColumns();

    if (num_rows < 4) {
        ctx.logMessage("TensorTSNE: Need at least 4 observations, got " +
                       std::to_string(num_rows));
        return nullptr;
    }

    std::size_t const n_components = params.n_components;
    if (n_components < 2 || n_components > num_cols) {
        ctx.logMessage("TensorTSNE: n_components (" + std::to_string(n_components) +
                       ") must be in [2, " + std::to_string(num_cols) + "]");
        return nullptr;
    }
    if (params.theta > 0.0 && n_components != 2) {
        ctx.logMessage("TensorTSNE: Barnes-Hut approximation (theta > 0) requires n_components == 2");
        return nullptr;
    }

    ctx.reportProgress(0);

    // Convert TensorData to observations × features double matrix
    TensorData const arma_input = input.toArmadillo();
    arma::fmat const & fmat = arma_input.asArmadilloMatrix();

    // NaN handling: check and filter based on policy
    auto const nan_policy = params.nan_policy;
    bool const has_nan = hasNonFiniteRows(fmat);

    if (has_nan && nan_policy == NaNPolicy::Fail) {
        ctx.logMessage("TensorTSNE: Input contains NaN/Inf and nan_policy is Fail");
        return nullptr;
    }

    arma::mat obs_matrix = arma::conv_to<arma::mat>::from(fmat);

    NonFiniteRowFilterResult filter_result;
    if (has_nan) {
        filter_result = filterNonFiniteRows(obs_matrix);
        ctx.logMessage("TensorTSNE: Filtered " + std::to_string(filter_result.rows_dropped) +
                       " NaN/Inf rows (" + std::to_string(filter_result.valid_row_indices.size()) +
                       " remaining)");

        if (filter_result.valid_row_indices.size() < 4) {
            ctx.logMessage("TensorTSNE: Too few finite rows after filtering");
            return nullptr;
        }
    } else {
        filter_result.clean_matrix = std::move(obs_matrix);
        filter_result.valid_row_indices.resize(num_rows);
        for (std::size_t i = 0; i < num_rows; ++i) {
            filter_result.valid_row_indices[i] = i;
        }
        filter_result.rows_dropped = 0;
    }

    // Transpose to mlpack convention (features × observations)
    arma::mat const features = filter_result.clean_matrix.t();

    if (ctx.shouldCancel()) {
        return nullptr;
    }
    ctx.reportProgress(5);

    // Run t-SNE via MLCore
    MLCore::TSNEOperation tsne;
    MLCore::TSNEParameters mlparams;
    mlparams.n_components = n_components;
    mlparams.perplexity = params.perplexity;
    mlparams.theta = params.theta;

    arma::mat result;
    if (!tsne.fitTransform(features, &mlparams, result)) {
        ctx.logMessage("TensorTSNE: t-SNE computation failed");
        return nullptr;
    }

    if (ctx.shouldCancel()) {
        return nullptr;
    }
    ctx.reportProgress(90);

    // Generate column names: tSNE1, tSNE2, ...
    std::vector<std::string> col_names;
    col_names.reserve(n_components);
    for (std::size_t i = 0; i < n_components; ++i) {
        col_names.push_back("tSNE" + std::to_string(i + 1));
    }

    // Delegate output construction to shared builder
    auto output = buildDimReductionOutput(
            result, input, filter_result.valid_row_indices,
            nan_policy, n_components, col_names);
    if (output != nullptr && ctx.output_mapping != nullptr &&
        nan_policy == NaNPolicy::Drop && filter_result.rows_dropped > 0U) {
        *ctx.output_mapping =
                Neuralyzer::Entity::Lineage::BitmaskSurvivor1To1::fromSurvivorIndices(
                        num_rows, filter_result.valid_row_indices);
    }

    ctx.reportProgress(100);
    return output;
}

}// namespace Neuralyzer::Transforms::V2::Examples
