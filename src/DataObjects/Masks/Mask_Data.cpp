#include "Mask_Data.hpp"

#include "Entity/EntityRegistry.hpp"
#include "Masks/utils/mask_utils.hpp"

#include <iostream>

template class OwningRaggedStorage<Mask2D>;
template class ViewRaggedStorage<Mask2D>;
template class RaggedStorageWrapper<Mask2D>;
template class RaggedTimeSeries<Mask2D>;
template class RaggedTimeSeriesView<Mask2D>;
template class SpatialRaggedTimeSeries<Mask2D>;

// ========== Constructors ==========


// ========== Image Size ==========

void MaskData::changeImageSize(ImageSize const & image_size) {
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

    ImageSize const old_size = _image_size;

    if (!_storage.empty()) {
        _invalidateStorageCache();
        for (size_t i = 0; i < _storage.size(); ++i) {
            Mask2D & mask = _storage.getMutableData(i);
            if (mask.empty()) {
                continue;
            }
            mask = resize_mask(mask, old_size, image_size);
        }
        _updateStorageCache();
        if (LockedEntityRegistry const reg = acquireContainerRegistry(_identity)) {
            reg->bumpVersions(this->owningEntityIdsSpan());
        }
    }
    _image_size = image_size;
    _identity.bumpVersion();
}
