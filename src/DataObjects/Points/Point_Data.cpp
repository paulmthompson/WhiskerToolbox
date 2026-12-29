#include "Point_Data.hpp"

#include "Entity/EntityRegistry.hpp"

#include <algorithm>
#include <iostream>
#include <ranges>

template class OwningRaggedStorage<Point2D<float>>;
template class ViewRaggedStorage<Point2D<float>>;
template class RaggedStorageWrapper<Point2D<float>>;
template class RaggedTimeSeries<Point2D<float>>;
template class RaggedTimeSeriesView<Point2D<float>>;
template class SpatialRaggedTimeSeries<Point2D<float>>;

// ========== Constructors ==========

PointData::PointData(std::map<TimeFrameIndex, Point2D<float>> const & data) {
    _storage.reserve(data.size());
    for (auto const & [time, point]: data) {
        _storage.append(time, point, EntityId(0));
    }
    _updateStorageCache();
}

PointData::PointData(std::map<TimeFrameIndex, std::vector<Point2D<float>>> const & data) {
    for (auto const & [time, points]: data) {
        for (auto const & p: points) {
            _storage.append(time, p, EntityId(0));
        }
    }
    _updateStorageCache();
}

// ========== Image Size ==========

void PointData::changeImageSize(ImageSize const & image_size) {
    if (!isStorageContiguous()) {
        throw std::runtime_error("Cannot changeImageSize on view or lazy storage");
    }
    if (_image_size.width == -1 || _image_size.height == -1) {
        std::cout << "No size set for current image. "
                  << " Please set a valid image size before trying to scale" << std::endl;
        setImageSize(image_size);// Set the image size if it wasn't set before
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
            Point2D<float> & point = _storage.getMutableData(i);
            point.x *= scale_x;
            point.y *= scale_y;
        }
        _updateStorageCache();
        if (LockedEntityRegistry const reg = acquireContainerRegistry(_identity)) {
            reg->bumpVersions(this->owningEntityIdsSpan());
        }
    }
    _image_size = image_size;
    _identity.bumpVersion();
}
