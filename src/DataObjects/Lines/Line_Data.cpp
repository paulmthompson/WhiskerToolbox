#include "Line_Data.hpp"

#include "CoreGeometry/points.hpp"
#include "Entity/EntityRegistry.hpp"

#include <cmath>
#include <iostream>
#include <ranges>

template class OwningRaggedStorage<Line2D>;
template class ViewRaggedStorage<Line2D>;
template class RaggedStorageWrapper<Line2D>;
template class RaggedTimeSeries<Line2D>;
template class RaggedTimeSeriesView<Line2D>;
template class SpatialRaggedTimeSeries<Line2D>;

// ========== Constructors ==========

LineData::LineData(std::map<TimeFrameIndex, std::vector<Line2D>> const & data) {
    // Convert old format to new SoA storage
    for (auto const & [time, lines]: data) {
        for (auto const & line: lines) {
            _storage.append(time, line, EntityId(0));// EntityId will be 0 initially
        }
    }
    _updateStorageCache();
}

// ========== Image Size ==========

void LineData::changeImageSize(ImageSize const & image_size) {
    if (!isStorageContiguous()) {
        throw std::runtime_error("Cannot changeImageSize on view or lazy storage");
    }
    if (_image_size.width <= 0 || _image_size.height <= 0) {
        std::cout << "No size set for current image. "
                  << " Please set a valid image size before trying to scale" << std::endl;
        setImageSize(image_size);
        return;
    }

    if (_image_size.width == image_size.width && _image_size.height == image_size.height) {
        std::cout << "Image size is the same. No need to scale" << std::endl;
        return;
    }

    float const scale_x = static_cast<float>(image_size.width) / static_cast<float>(_image_size.width);
    float const scale_y = static_cast<float>(image_size.height) / static_cast<float>(_image_size.height);

    if (!_storage.empty()) {
        _invalidateStorageCache();
        for (size_t i = 0; i < _storage.size(); ++i) {
            Line2D & line = _storage.getMutableData(i);
            for (auto & point: line) {
                point.x *= scale_x;
                point.y *= scale_y;
            }
        }
        _updateStorageCache();
        if (LockedEntityRegistry const reg = acquireContainerRegistry(_identity)) {
            reg->bumpVersions(this->owningEntityIdsSpan());
        }
    }
    _image_size = image_size;
    _identity.bumpVersion();
}
