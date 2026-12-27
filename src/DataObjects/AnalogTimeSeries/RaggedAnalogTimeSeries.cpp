/**
 * @file RaggedAnalogTimeSeries.cpp
 * @brief Explicit template instantiations for `RaggedAnalogTimeSeries`.
 */

#include "RaggedAnalogTimeSeries.hpp"

template class OwningRaggedStorage<float, false>;
template class ViewRaggedStorage<float, false>;
template class RaggedStorageWrapper<float, false>;
template class RaggedTimeSeries<float, false>;
template class RaggedTimeSeriesView<float, false>;
