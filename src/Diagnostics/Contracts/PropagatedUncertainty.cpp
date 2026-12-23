/**
 * @file PropagatedUncertainty.cpp
 * @brief Out-of-line structural validation and accessor helpers for PropagatedUncertainty.
 */

#include "Diagnostics/Contracts/PropagatedUncertainty.hpp"

#include "Tensors/TensorData.hpp"

#include <cmath>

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

bool isValid(IntervalTensor const & interval) noexcept {
    if (!interval.bounds || !interval.nominal) {
        return false;
    }
    if (!std::isfinite(interval.nominal_confidence_level) ||
        interval.nominal_confidence_level <= 0.0 ||
        interval.nominal_confidence_level >= 1.0) {
        return false;
    }
    if (interval.bounds->ndim() != 3 || interval.nominal->ndim() != 2) {
        return false;
    }
    auto const shape = interval.bounds->shape();
    if (shape.size() != 3 || shape[0] != 3 || shape[1] == 0 || shape[2] == 0) {
        return false;
    }
    return shape[1] == interval.nominal->numRows() &&
           shape[2] == interval.nominal->numColumns();
}

bool isValid(PropagatedUncertainty const & uncertainty) noexcept {
    if (auto const * rep = std::get_if<EnsembleTensor>(&uncertainty)) {
        return isValid(*rep);
    }
    if (auto const * rep = std::get_if<IntervalTensor>(&uncertainty)) {
        return isValid(*rep);
    }
    return false;
}

std::shared_ptr<TensorData const> nominalTensor(
        PropagatedUncertainty const & uncertainty) noexcept {
    if (auto const * rep = std::get_if<EnsembleTensor>(&uncertainty)) {
        return rep->nominal;
    }
    if (auto const * rep = std::get_if<IntervalTensor>(&uncertainty)) {
        return rep->nominal;
    }
    return nullptr;
}

std::shared_ptr<TensorData const> rawCubeTensor(
        PropagatedUncertainty const & uncertainty) noexcept {
    if (auto const * rep = std::get_if<EnsembleTensor>(&uncertainty)) {
        return rep->draws;
    }
    if (auto const * rep = std::get_if<IntervalTensor>(&uncertainty)) {
        return rep->bounds;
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
