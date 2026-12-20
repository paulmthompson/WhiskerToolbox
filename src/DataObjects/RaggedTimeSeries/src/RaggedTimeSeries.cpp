/**
 * @file RaggedTimeSeries.cpp
 * @brief Explicit template instantiations of RaggedTimeSeries and its storage backends for Point2D<float>, Line2D, and Mask2D.
 */

#include "RaggedTimeSeries/RaggedTimeSeries.hpp"

template class OwningRaggedStorage<Point2D<float>>;
template class OwningRaggedStorage<Line2D>;
template class OwningRaggedStorage<Mask2D>;

template class ViewRaggedStorage<Point2D<float>>;
template class ViewRaggedStorage<Line2D>;
template class ViewRaggedStorage<Mask2D>;

template class RaggedStorageWrapper<Point2D<float>>;
template class RaggedStorageWrapper<Line2D>;
template class RaggedStorageWrapper<Mask2D>;

template class RaggedTimeSeries<Point2D<float>>;
template class RaggedTimeSeries<Line2D>;
template class RaggedTimeSeries<Mask2D>;

template class RaggedTimeSeriesView<Point2D<float>>;
template class RaggedTimeSeriesView<Line2D>;
template class RaggedTimeSeriesView<Mask2D>;
