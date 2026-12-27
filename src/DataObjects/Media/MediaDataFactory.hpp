/**
 * @file MediaDataFactory.hpp
 * @brief Runtime creator and file-loader registry for `MediaData` storage backends.
 *
 * Maps `MediaData::MediaType` (`Video`, `Images`, `HDF5`) to creator and JSON-configured
 * loader callables registered during static initialization based on compile-time codec flags.
 * Keeping both creator and loader registries keyed on `MediaData::MediaType` isolates media
 * backend selection from external container-type enums and optional third-party headers.
 *
 * @note Owns only the static creator/loader maps and registration macros; does not include
 *       codec headers (`ffmpeg_wrapper`, OpenCV, HDF5) or parse workspace-level JSON schemas.
 */

#ifndef NEURALYZER_MEDIA_DATA_FACTORY_HPP
#define NEURALYZER_MEDIA_DATA_FACTORY_HPP

#include "Media/Media_Data.hpp"

#include <nlohmann/json_fwd.hpp>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

/**
 * @brief Runtime factory for creating and loading storage-backed `MediaData` instances.
 */
class MediaDataFactory {
public:
    using MediaCreatorFunc = std::function<std::shared_ptr<MediaData>()>;
    using MediaLoaderFunc = std::function<std::shared_ptr<MediaData>(std::string const &, nlohmann::json const &)>;

    /**
     * @brief Register a creator function for a `MediaData::MediaType`.
     * @param media_type The media backend category to register.
     * @param creator Callable returning a newly constructed `MediaData` for @p media_type.
     */
    static void registerMediaType(MediaData::MediaType media_type, MediaCreatorFunc creator);

    /**
     * @brief Register a file/directory loader function for a `MediaData::MediaType`.
     * @param media_type The media backend category to register.
     * @param loader Callable loading media from a path and JSON config into a `MediaData`.
     */
    static void registerMediaLoader(MediaData::MediaType media_type, MediaLoaderFunc loader);

    /**
     * @brief Create an empty `MediaData` instance backed by the requested @p media_type storage.
     * @param media_type The storage backend category to construct.
     * @return Shared pointer to the created `MediaData`, or `nullptr` if @p media_type is not registered.
     */
    [[nodiscard]] static std::shared_ptr<MediaData> createMediaData(MediaData::MediaType media_type);

    /**
     * @brief Load media from disk using the registered loader for @p media_type.
     * @param media_type The storage backend category to load.
     * @param file_path Path to the media file or directory.
     * @param config JSON configuration options forwarded to the backend loader.
     * @return Shared pointer to the loaded `MediaData`, or `nullptr` if no loader is registered.
     */
    [[nodiscard]] static std::shared_ptr<MediaData> loadMediaData(
            MediaData::MediaType media_type,
            std::string const & file_path,
            nlohmann::json const & config);

    /**
     * @brief Check whether a creator is registered for @p media_type.
     * @param media_type The media backend category to query.
     * @return `true` if a creator is registered, `false` otherwise.
     */
    [[nodiscard]] static bool isMediaTypeAvailable(MediaData::MediaType media_type);

    /**
     * @brief Check whether a file/directory loader is registered for @p media_type.
     * @param media_type The media backend category to query.
     * @return `true` if a loader is registered, `false` otherwise.
     */
    [[nodiscard]] static bool isLoaderAvailable(MediaData::MediaType media_type);

    /**
     * @brief Return all `MediaData::MediaType` values with registered creators.
     */
    [[nodiscard]] static std::vector<MediaData::MediaType> getRegisteredMediaTypes();

    /**
     * @brief Return all `MediaData::MediaType` values with registered loaders.
     */
    [[nodiscard]] static std::vector<MediaData::MediaType> getRegisteredLoaderTypes();

private:
    static std::map<MediaData::MediaType, MediaCreatorFunc> & getCreatorRegistry();
    static std::map<MediaData::MediaType, MediaLoaderFunc> & getLoaderRegistry();
};

/**
 * @brief RAII helper registering a `MediaData` creator during static initialization.
 */
template<MediaData::MediaType Type>
class MediaTypeRegistrar {
public:
    explicit MediaTypeRegistrar(MediaDataFactory::MediaCreatorFunc creator) {
        MediaDataFactory::registerMediaType(Type, std::move(creator));
    }
};

/**
 * @brief RAII helper registering a `MediaData` loader during static initialization.
 */
template<MediaData::MediaType Type>
class MediaLoaderRegistrar {
public:
    explicit MediaLoaderRegistrar(MediaDataFactory::MediaLoaderFunc loader) {
        MediaDataFactory::registerMediaLoader(Type, std::move(loader));
    }
};

// Convenience macros for static registration
#define REGISTER_MEDIA_TYPE(type, creator_func) \
    static MediaTypeRegistrar<MediaData::MediaType::type> type##_registrar(creator_func)

#define REGISTER_MEDIA_LOADER(type, loader_func) \
    static MediaLoaderRegistrar<MediaData::MediaType::type> type##_loader_registrar(loader_func)

#endif// NEURALYZER_MEDIA_DATA_FACTORY_HPP
