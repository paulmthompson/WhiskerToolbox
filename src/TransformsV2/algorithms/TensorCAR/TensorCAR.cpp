/**
 * @file TensorCAR.cpp
 * @brief Implementation of Common Average Reference container transform
 */

#include "TensorCAR.hpp"

#include "ParameterSchema/ParameterSchema.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/TensorStorageBase.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TransformsV2/core/ComputeContext.hpp"

#include <armadillo>

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <limits>
#include <set>
#include <string>
#include <vector>

#ifdef TENSOR_BACKEND_LIBTORCH
#include "Tensors/storage/LibTorchTensorStorage.hpp"
#include "Tensors/storage/TensorStorageWrapper.hpp"

#pragma push_macro("CHECK")
#include <ATen/core/Tensor.h>// at::Tensor
#include <ATen/ops/full_like.h>
#include <ATen/ops/tensor.h>// at::tensor
#include <ATen/ops/where.h>
#include <c10/core/Device.h>// Device, kCPU, kCUDA
#include <torch/cuda.h>     // torch::cuda::is_available
#pragma pop_macro("CHECK")
#endif

namespace Neuralyzer::Transforms::V2::Examples {

#ifdef TENSOR_BACKEND_LIBTORCH

namespace {

/**
 * @brief Build a TensorData result from a CPU at::Tensor preserving the
 *        RowDescriptor and column names from the original input.
 *
 * @pre result_tensor is contiguous, float32, on CPU, shape [num_rows, num_cols]
 */
auto buildResultFromTorch(
        at::Tensor result_tensor,
        TensorData const & input,
        std::vector<std::string> const & col_names) -> std::shared_ptr<TensorData> {
    auto storage = TensorStorageWrapper{
            LibTorchTensorStorage{std::move(result_tensor)}};
    return std::make_shared<TensorData>(
            TensorData::create2DFromStorage(
                    std::move(storage),
                    input.rows(),
                    col_names,
                    input.getTimeFrame()));
}

/**
 * @brief LibTorch compute path for Common Average Reference.
 *
 * If the input is already LibTorch-backed, uses its tensor directly (no
 * conversion). Otherwise converts via toLibTorch(). Optionally moves to
 * CUDA when use_gpu is true.
 *
 * @param input      2D TensorData
 * @param params     CAR parameters
 * @param ctx        Compute context
 * @param use_cuda   Whether to attempt CUDA device transfer
 */
auto tensorCARLibTorch(
        TensorData const & input,
        TensorCARParams const & params,
        ComputeContext const & ctx,
        bool use_cuda) -> std::shared_ptr<TensorData> {

    auto const num_cols = input.numColumns();

    // Obtain a at::Tensor from the input.
    // If already LibTorch-backed, use it directly (zero-copy handle).
    // For CUDA: use toLibTorchStrided() to get a non-contiguous column-major
    // view, then upload + make contiguous on GPU (transpose at ~900 GB/s GPU
    // bandwidth instead of ~30 GB/s CPU bandwidth).
    // For CPU: use toLibTorch() which returns a contiguous row-major tensor.
    auto const * lt_storage =
            input.storage().getAsChecked<LibTorchTensorStorage>(
                    TensorStorageType::LibTorch);

    // Keep converted TensorData alive if we need to create one
    std::optional<TensorData> converted;
    at::Tensor t;

    auto device = at::kCPU;
    bool const cuda_available = use_cuda && torch::cuda::is_available();
    if (use_cuda && !cuda_available) {
        ctx.logMessage("TensorCAR: CUDA not available; using LibTorch CPU");
    }

    if (lt_storage) {
        // Already LibTorch-backed — zero-copy handle
        t = lt_storage->tensor();
        if (cuda_available) {
            device = at::kCUDA;
            t = t.to(device);
        }
    } else if (cuda_available) {
        // Armadillo/Dense → strided column-major view → upload to GPU →
        // make contiguous on GPU (transpose runs on GPU memory bandwidth).
        device = at::kCUDA;
        converted.emplace(input.toLibTorchStrided());
        lt_storage = converted->storage().getAsChecked<LibTorchTensorStorage>(
                TensorStorageType::LibTorch);
        assert(lt_storage && "toLibTorchStrided() must produce LibTorchTensorStorage");
        t = lt_storage->tensor().to(device).contiguous();
        ctx.logMessage("TensorCAR: Using CUDA device");
    } else {
        // CPU path: contiguous row-major tensor
        converted.emplace(input.toLibTorch());
        lt_storage = converted->storage().getAsChecked<LibTorchTensorStorage>(
                TensorStorageType::LibTorch);
        assert(lt_storage && "toLibTorch() must produce LibTorchTensorStorage");
        t = lt_storage->tensor();
    }

    ctx.reportProgress(20);

    // Build included-column index list (matching Armadillo path semantics):
    // out-of-bounds entries in exclude_channels are ignored, and excluding every
    // valid channel returns nullptr rather than falling back to all channels.
    std::set<int> const excluded_set(
            params.exclude_channels.begin(),
            params.exclude_channels.end());

    std::vector<int64_t> included_indices;
    included_indices.reserve(num_cols);
    for (std::size_t c = 0; c < num_cols; ++c) {
        if (excluded_set.find(static_cast<int>(c)) == excluded_set.end()) {
            included_indices.push_back(static_cast<int64_t>(c));
        }
    }

    if (included_indices.empty()) {
        ctx.logMessage("TensorCAR: All channels are excluded — no reference to compute");
        return nullptr;
    }

    auto const compute_torch_row_median = [](at::Tensor const & mat) -> at::Tensor {
        int64_t const k = mat.size(1);
        auto const sorted = std::get<0>(mat.sort(/*dim=*/1));
        at::Tensor med =
                ((k % 2) == 1)
                        ? sorted.narrow(1, k / 2, 1)
                        : sorted.narrow(1, (k / 2) - 1, 1).add(sorted.narrow(1, k / 2, 1)).mul(0.5F);
        auto const has_nan = mat.isnan().any(/*dim=*/1, /*keepdim=*/true);
        return at::where(
                has_nan,
                at::full_like(med, std::numeric_limits<float>::quiet_NaN()),
                med);
    };

    bool const all_included = (included_indices.size() == num_cols);

    // Compute reference signal: shape [num_rows, 1]
    at::Tensor ref;
    if (all_included) {
        if (params.method == CARMethod::Mean) {
            ref = t.mean(/*dim=*/1, /*keepdim=*/true);
        } else {
            ref = compute_torch_row_median(t);
        }
    } else {
        auto idx = at::tensor(included_indices, at::kLong).to(device);
        auto ref_source = t.index_select(/*dim=*/1, idx);
        if (params.method == CARMethod::Mean) {
            ref = ref_source.mean(/*dim=*/1, /*keepdim=*/true);
        } else {
            ref = compute_torch_row_median(ref_source);
        }
    }

    ctx.reportProgress(50);

    if (ctx.shouldCancel()) {
        return nullptr;
    }

    // Subtract reference from all channels
    at::Tensor result = t.sub(ref);

    ctx.reportProgress(80);

    if (ctx.shouldCancel()) {
        return nullptr;
    }

    // Download to CPU if on CUDA
    if (result.device().type() == at::kCUDA) {
        result = result.to(at::kCPU);

        // Release intermediate CUDA tensor handles so the caching allocator
        // can reuse the GPU memory on subsequent transforms.
        t.reset();
        ref.reset();
        // NOTE: Do NOT call emptyCache() here. The caching allocator reuses
        // freed blocks instantly; flushing forces expensive cudaMalloc on
        // the next run (5-15s for multi-GB allocations).
    }

    // Preserve column names
    auto const & src_col_names = input.columnNames();
    std::vector<std::string> const col_names(src_col_names.begin(), src_col_names.end());

    ctx.reportProgress(100);

    return buildResultFromTorch(std::move(result), input, col_names);
}

}// namespace

#endif// TENSOR_BACKEND_LIBTORCH

auto tensorCAR(
        TensorData const & input,
        TensorCARParams const & params,
        ComputeContext const & ctx) -> std::shared_ptr<TensorData> {

    // --- Validation ---
    if (input.ndim() != 2) {
        ctx.logMessage("TensorCAR: Input must be 2D, got " +
                       std::to_string(input.ndim()) + "D");
        return nullptr;
    }

    std::size_t const num_rows = input.numRows();
    std::size_t const num_cols = input.numColumns();

    if (num_rows == 0) {
        ctx.logMessage("TensorCAR: Input has no rows");
        return nullptr;
    }

    if (num_cols == 0) {
        ctx.logMessage("TensorCAR: Input has no channels");
        return nullptr;
    }

    // --- Backend dispatch ---
    // Detect storage type and route to the matching compute path to avoid
    // unnecessary conversions. use_gpu only controls CUDA vs CPU within
    // the LibTorch path.
    auto const storage_type = input.storage().getStorageType();

#ifdef TENSOR_BACKEND_LIBTORCH
    // If data is already LibTorch-backed, always use the LibTorch path
    // (avoids expensive LibTorch → Armadillo materialization)
    if (storage_type == TensorStorageType::LibTorch) {
        bool const use_cuda = params.use_gpu;
        return tensorCARLibTorch(input, params, ctx, use_cuda);
    }
    // If user explicitly requests GPU, convert to LibTorch
    if (params.use_gpu) {
        return tensorCARLibTorch(input, params, ctx, /*use_cuda=*/true);
    }
#else
    if (params.use_gpu) {
        ctx.logMessage("TensorCAR: use_gpu=true but LibTorch not available; "
                       "falling back to CPU (Armadillo).");
    }
#endif
    // For non-Armadillo, non-LibTorch backends (Dense, Lazy, Mmap, etc.),
    // materialize to Armadillo and use the Armadillo CPU path.
    (void) storage_type;

    ctx.reportProgress(0);

    // --- Build included-column index set ---
    // Excluded channels are not used when computing the reference, but
    // the reference is still subtracted from them.
    std::set<int> const excluded_set(
            params.exclude_channels.begin(),
            params.exclude_channels.end());

    std::vector<arma::uword> included_col_indices;
    included_col_indices.reserve(num_cols);
    for (std::size_t c = 0; c < num_cols; ++c) {
        if (excluded_set.find(static_cast<int>(c)) == excluded_set.end()) {
            included_col_indices.push_back(static_cast<arma::uword>(c));
        }
    }

    if (included_col_indices.empty()) {
        ctx.logMessage("TensorCAR: All channels are excluded — no reference to compute");
        return nullptr;
    }

    // --- Retrieve Armadillo matrix ---
    // If already Armadillo-backed, this is zero-copy. Otherwise materializes.
    auto const arma_data = input.toArmadillo();
    arma::fmat const & input_mat = arma_data.asArmadilloMatrix();
    // input_mat shape: (num_rows, num_cols) — column-major

    ctx.reportProgress(10);

    // --- Compute row-wise reference signal ---
    // ref[t] = mean or median of included channels at time point t.
    // Note: Armadillo's arma::median throws std::runtime_error("median(): detected NaN") if any
    // element in the matrix is NaN, so fall back to row-wise NaN-propagating median when NaNs exist.
    auto const compute_row_median = [](arma::fmat const & mat) -> arma::fmat {
        if (!mat.has_nan()) {
            return arma::median(mat, 1);
        }
        arma::fmat out_col(mat.n_rows, 1);
        std::vector<float> row_buf(mat.n_cols);
        for (arma::uword r = 0; r < mat.n_rows; ++r) {
            bool row_has_nan = false;
            for (arma::uword c = 0; c < mat.n_cols; ++c) {
                float const val = mat(r, c);
                if (std::isnan(val)) {
                    row_has_nan = true;
                    break;
                }
                row_buf[c] = val;
            }
            if (row_has_nan) {
                out_col(r, 0) = std::numeric_limits<float>::quiet_NaN();
            } else {
                std::size_t const mid = row_buf.size() / 2U;
                auto const mid_it = row_buf.begin() + static_cast<std::ptrdiff_t>(mid);
                std::ranges::nth_element(row_buf, mid_it);
                float median_val = *mid_it;
                if ((row_buf.size() % 2U) == 0U) {
                    float const lower_max = *std::max_element(row_buf.begin(), mid_it);
                    median_val = 0.5f * (lower_max + median_val);
                }
                out_col(r, 0) = median_val;
            }
        }
        return out_col;
    };

    arma::fmat ref_col;// shape: (num_rows, 1)

    bool const all_included = (included_col_indices.size() == num_cols);

    if (all_included) {
        // Operate on the full matrix — no sub-matrix needed
        if (params.method == CARMethod::Mean) {
            ref_col = arma::mean(input_mat, 1);
        } else {
            ref_col = compute_row_median(input_mat);
        }
    } else {
        arma::uvec const include_uvec(included_col_indices);
        arma::fmat const ref_source = input_mat.cols(include_uvec);
        if (params.method == CARMethod::Mean) {
            ref_col = arma::mean(ref_source, 1);
        } else {
            ref_col = compute_row_median(ref_source);
        }
    }

    assert(ref_col.n_rows == num_rows && "Reference vector length must equal num_rows");

    ctx.reportProgress(50);

    if (ctx.shouldCancel()) {
        return nullptr;
    }

    // --- Subtract reference from all channels ---
    // result.each_col() -= ref_col  →  result[t, c] -= ref_col[t]  for all t, c
    arma::fmat result_mat = input_mat;
    result_mat.each_col() -= ref_col;

    ctx.reportProgress(80);

    if (ctx.shouldCancel()) {
        return nullptr;
    }

    // --- Preserve column names ---
    auto const & src_col_names = input.columnNames();
    std::vector<std::string> const col_names(src_col_names.begin(), src_col_names.end());

    // --- Reconstruct TensorData preserving RowDescriptor ---
    ctx.reportProgress(100);

    return std::make_shared<TensorData>(
            TensorData::create2D(
                    std::move(result_mat),
                    input.rows(),
                    col_names,
                    input.getTimeFrame()));
}

void annotateTensorCARSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "method").tooltip =
            "Mean: arithmetic mean across channels. "
            "Median: more robust to outlier channels (recommended).";
    requireField(schema, "exclude_channels").tooltip =
            "0-based channel indices to exclude from reference computation. "
            "Excluded channels still have the reference subtracted.";
    requireField(schema, "use_gpu").tooltip =
            "Request CUDA GPU acceleration. When unchecked, the compute "
            "path auto-detects the storage backend (LibTorch CPU or Armadillo CPU).";
}

}// namespace Neuralyzer::Transforms::V2::Examples
