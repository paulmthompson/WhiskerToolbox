/**
 * @file DimReductionOutputBuilder.cpp
 * @brief Implementation of shared output tensor construction for dim reduction
 *
 * @see MLCore::DimReductionPipeline (DimReductionPipeline.cpp) for the
 *      equivalent buildOutputTensor() / filterRowTimes() used by the
 *      MLCore_Widget pathway.
 */

#include "DimReductionOutputBuilder.hpp"

#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"

#include <cmath>
#include <limits>

namespace Neuralyzer::Transforms::V2 {

namespace {

/// Convert reduced matrix (n_components × observations, mlpack layout) to row-major flat float data
std::vector<float> toRowMajorFlat(arma::mat const & reduced) {
    arma::fmat const output_fmat = arma::conv_to<arma::fmat>::from(reduced.t());
    auto const num_rows = output_fmat.n_rows;
    auto const num_cols = output_fmat.n_cols;

    std::vector<float> flat(output_fmat.n_elem);
    for (arma::uword r = 0; r < num_rows; ++r) {
        for (arma::uword c = 0; c < num_cols; ++c) {
            flat[r * num_cols + c] = output_fmat(r, c);
        }
    }
    return flat;
}

/// Build full-size flat data with NaN-filled rows for positions not in valid_indices
std::vector<float> buildPropagateFlat(
        arma::mat const & reduced,
        std::size_t total_rows,
        std::size_t n_components,
        std::vector<std::size_t> const & valid_indices) {

    float const nan_val = std::numeric_limits<float>::quiet_NaN();
    std::vector<float> flat(total_rows * n_components, nan_val);

    arma::fmat const output_fmat = arma::conv_to<arma::fmat>::from(reduced.t());

    for (std::size_t vi = 0; vi < valid_indices.size(); ++vi) {
        std::size_t const orig_row = valid_indices[vi];
        for (std::size_t c = 0; c < n_components; ++c) {
            flat[orig_row * n_components + c] = output_fmat(
                    static_cast<arma::uword>(vi),
                    static_cast<arma::uword>(c));
        }
    }
    return flat;
}

}// namespace

std::shared_ptr<TensorData> buildDimReductionOutput(
        arma::mat const & reduced,
        TensorData const & input,
        std::vector<std::size_t> const & valid_indices,
        NaNPolicy policy,
        std::size_t n_components,
        std::vector<std::string> const & col_names) {

    auto const & row_desc = input.rows();
    std::size_t const total_rows = input.numRows();
    bool const is_propagate = (policy == NaNPolicy::Propagate);

    if (is_propagate) {
        auto flat_data = buildPropagateFlat(reduced, total_rows, n_components, valid_indices);
        return std::make_shared<TensorData>(
                TensorData::create2D(
                        flat_data,
                        total_rows,
                        n_components,
                        row_desc,
                        col_names,
                        input.getTimeFrame()));
    }

    // Drop mode: move transposed matrix directly into ArmadilloTensorStorage
    // and filter RowDescriptor (O(1) zero-copy when valid_indices is identity).
    arma::fmat output_fmat = arma::conv_to<arma::fmat>::from(reduced.t());
    if (output_fmat.n_rows == 0 || output_fmat.n_cols == 0) {
        auto flat_data = toRowMajorFlat(reduced);
        return std::make_shared<TensorData>(
                TensorData::create2D(
                        flat_data,
                        valid_indices.size(),
                        n_components,
                        row_desc.filterRows(valid_indices),
                        col_names,
                        input.getTimeFrame()));
    }
    return std::make_shared<TensorData>(
            TensorData::create2D(
                    std::move(output_fmat),
                    row_desc.filterRows(valid_indices),
                    col_names,
                    input.getTimeFrame()));
}

}// namespace Neuralyzer::Transforms::V2
