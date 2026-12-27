/**
 * @file MediaDataFactory.cpp
 * @brief Implementation of the runtime creator and file-loader registry for `MediaData`.
 */

#include "Media/MediaDataFactory.hpp"

#include <iostream>
#include <nlohmann/json.hpp>
#include <utility>

std::map<MediaData::MediaType, MediaDataFactory::MediaCreatorFunc> & MediaDataFactory::getCreatorRegistry() {
    static std::map<MediaData::MediaType, MediaCreatorFunc> registry;
    return registry;
}

std::map<MediaData::MediaType, MediaDataFactory::MediaLoaderFunc> & MediaDataFactory::getLoaderRegistry() {
    static std::map<MediaData::MediaType, MediaLoaderFunc> registry;
    return registry;
}

void MediaDataFactory::registerMediaType(MediaData::MediaType media_type, MediaCreatorFunc creator) {
    auto & registry = getCreatorRegistry();
    registry[media_type] = std::move(creator);
}

void MediaDataFactory::registerMediaLoader(MediaData::MediaType media_type, MediaLoaderFunc loader) {
    auto & registry = getLoaderRegistry();
    registry[media_type] = std::move(loader);
}

std::shared_ptr<MediaData> MediaDataFactory::createMediaData(MediaData::MediaType media_type) {
    auto & registry = getCreatorRegistry();
    auto it = registry.find(media_type);
    if (it != registry.end()) {
        return it->second();
    }
    std::cerr << "MediaDataFactory: No creator registered for media type " << static_cast<int>(media_type) << '\n';
    return nullptr;
}

std::shared_ptr<MediaData> MediaDataFactory::loadMediaData(
        MediaData::MediaType media_type,
        std::string const & file_path,
        nlohmann::json const & config) {
    auto & registry = getLoaderRegistry();
    auto it = registry.find(media_type);
    if (it != registry.end()) {
        return it->second(file_path, config);
    }
    std::cerr << "MediaDataFactory: No loader registered for media type " << static_cast<int>(media_type) << '\n';
    return nullptr;
}

bool MediaDataFactory::isMediaTypeAvailable(MediaData::MediaType media_type) {
    auto & registry = getCreatorRegistry();
    return registry.contains(media_type);
}

bool MediaDataFactory::isLoaderAvailable(MediaData::MediaType media_type) {
    auto & registry = getLoaderRegistry();
    return registry.contains(media_type);
}

std::vector<MediaData::MediaType> MediaDataFactory::getRegisteredMediaTypes() {
    auto & registry = getCreatorRegistry();
    std::vector<MediaData::MediaType> types;
    types.reserve(registry.size());
    for (auto const & [type, creator]: registry) {
        types.push_back(type);
    }
    return types;
}

std::vector<MediaData::MediaType> MediaDataFactory::getRegisteredLoaderTypes() {
    auto & registry = getLoaderRegistry();
    std::vector<MediaData::MediaType> types;
    types.reserve(registry.size());
    for (auto const & [type, loader]: registry) {
        types.push_back(type);
    }
    return types;
}
