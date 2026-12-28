#ifndef MEDIA_OVERRIDES_HPP
#define MEDIA_OVERRIDES_HPP

/**
 * @file MediaOverrides.hpp
 * @brief Type alias for a map of worker-cloned `MediaData` overrides.
 *
 * Maps `DataManager` media keys to independent per-worker `MediaData` handles used during
 * background inference so decoding does not contend with GUI frame access.
 *
 * @note Owns only the alias type; worker cloning lives on `MediaData::cloneForWorker()`.
 */


class MediaData;

#include <memory>
#include <string>
#include <unordered_map>

using MediaOverrides = std::unordered_map<std::string, std::shared_ptr<MediaData>>;

#endif