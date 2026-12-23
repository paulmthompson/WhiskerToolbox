/**
 * @file PropagatedUncertainty.cpp
 * @brief Out-of-line structural validation and accessor helpers for PropagatedUncertainty.
 */

#include "Diagnostics/Contracts/PropagatedUncertainty.hpp"

#include "Tensors/TensorData.hpp"

namespace Neuralyzer::Diagnostics {

bool isValid(EnsembleTensor const & ensemble) noexcept {
    if (!ensemble.draws || !ensemble.nominal) {
        return false;
    }
    if (ensemble.draws->ndim() != 3 || ensemble.nominal->ndim() != 2) {
        return false;
    }
    auto const draw_shape = ensemble.draws->shape();
    if (draw_shape.size() != 3 || draw_shape[0] == 0 || draw_shape[1] == 0 || draw_shape[2] == 0) {
        return false;
    }
    return draw_shape[1] == ensemble.nominal->numRows() &&
           draw_shape[2] == ensemble.nominal->numColumns();
}

bool isValid(PropagatedUncertainty const & uncertainty) noexcept {
    if (auto const * rep = std::get_if<EnsembleTensor>(&uncertainty)) {
        return isValid(*rep);
    }
    return false;
}

std::shared_ptr<TensorData const> nominalTensor(
        PropagatedUncertainty const & uncertainty) noexcept {
    if (auto const * rep = std::get_if<EnsembleTensor>(&uncertainty)) {
        return rep->nominal;
    }
    return nullptr;
}

std::shared_ptr<TensorData const> rawCubeTensor(
        PropagatedUncertainty const & uncertainty) noexcept {
    if (auto const * rep = std::get_if<EnsembleTensor>(&uncertainty)) {
        return rep->draws;
    }
    return nullptr;
}

std::size_t numRows(PropagatedUncertainty const & uncertainty) noexcept {
    if (!isValid(uncertainty)) {
        return 0;
    }
    auto const nom = nominalTensor(uncertainty);
    return nom ? nom->numRows() : 0;
}

std::size_t numFeatures(PropagatedUncertainty const & uncertainty) noexcept {
    if (!isValid(uncertainty)) {
        return 0;
    }
    auto const nom = nominalTensor(uncertainty);
    return nom ? nom->numColumns() : 0;
}

}// namespace Neuralyzer::Diagnostics
