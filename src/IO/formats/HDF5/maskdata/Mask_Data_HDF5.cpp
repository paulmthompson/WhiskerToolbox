#include "Mask_Data_HDF5.hpp"

#include "CoreGeometry/ImageSize.hpp"
#include "Masks/Mask_Data.hpp"
#include "hdf5_loaders.hpp"

std::shared_ptr<MaskData> load(std::string const & filepath, HDF5MaskLoadFormat const & format) {

    auto frames = Loader::read_array_hdf5({filepath, format.frame_key});
    // auto probs = Loader::read_ragged_hdf5({filepath, "probs"}); // Probs not used currently
    auto x_coords = Loader::read_ragged_hdf5({filepath, format.x_key});
    auto y_coords = Loader::read_ragged_hdf5({filepath, format.y_key});

    auto mask_data_ptr = std::make_shared<MaskData>();

    for (std::size_t i = 0; i < frames.size(); i++) {
        if (i < x_coords.size() && i < y_coords.size()) {
            auto mask = Mask2D(std::move(x_coords[i]), std::move(y_coords[i]));
            mask_data_ptr->addAtTime(TimeFrameIndex(frames[i]),
                                     std::move(mask),
                                     NotifyObservers::No);
        }
    }

    if (format.width.has_value() && format.height.has_value()) {
        mask_data_ptr->setImageSize(ImageSize{format.width->value, format.height->value});
    }

    return mask_data_ptr;
}

std::shared_ptr<MaskData> load(HDF5MaskLoaderOptions & opts) {
    HDF5MaskLoadFormat fmt;
    fmt.frame_key = opts.frame_key;
    fmt.x_key = opts.x_key;
    fmt.y_key = opts.y_key;
    return load(opts.filename, fmt);
}
