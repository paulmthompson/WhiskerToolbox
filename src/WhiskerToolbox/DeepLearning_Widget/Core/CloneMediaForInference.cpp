/**
 * @file CloneMediaForInference.cpp
 * @brief Implementation of inference MediaData cloning.
 */

#include "CloneMediaForInference.hpp"

#include "Media/Media_Data.hpp"

#include <spdlog/spdlog.h>

#include <memory>

std::shared_ptr<MediaData> cloneMediaForInference(MediaData const & source) {
    if (source.getStorageType() == MediaStorageType::Empty) {
        spdlog::error("cloneMediaForInference: cannot clone empty media source");
        return nullptr;
    }

    auto clone = source.cloneForWorker();
    if (!clone) {
        spdlog::error("cloneMediaForInference: failed to clone media source");
    }
    return clone;
}
