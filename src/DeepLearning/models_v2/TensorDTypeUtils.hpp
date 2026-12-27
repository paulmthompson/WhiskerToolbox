/**
 * @file TensorDTypeUtils.hpp
 * @brief Lightweight conversion from `dl::TensorDType` to `c10::ScalarType`.
 *
 * Keeps scalar-type translation independent of monolithic `<torch/types.h>` and
 * `<ATen/Functions.h>` headers so callers do not parse full ATen operator
 * declarations just to map a dtype enum.
 *
 * @note Owns only enum-to-`c10::ScalarType` mapping; tensor allocation and
 *       backend execution live in callers and model backends.
 */
#ifndef NEURALYZER_TENSOR_DTYPE_UTILS_HPP
#define NEURALYZER_TENSOR_DTYPE_UTILS_HPP

#include "TensorSlotDescriptor.hpp"

#include <c10/core/ScalarType.h>

namespace dl {

/// Convert TensorDType enum to c10::ScalarType (identical to at::ScalarType / torch::ScalarType).
[[nodiscard]] inline c10::ScalarType toTorchDType(TensorDType dtype) noexcept {
    switch (dtype) {
        case TensorDType::Float32:
            return c10::ScalarType::Float;
        case TensorDType::Float64:
            return c10::ScalarType::Double;
        case TensorDType::Byte:
            return c10::ScalarType::Byte;
        case TensorDType::Int32:
            return c10::ScalarType::Int;
        case TensorDType::Int64:
            return c10::ScalarType::Long;
        default:
            return c10::ScalarType::Float;
    }
}

}// namespace dl

#endif// NEURALYZER_TENSOR_DTYPE_UTILS_HPP
