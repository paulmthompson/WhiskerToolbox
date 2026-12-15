#include "LoaderRegistry.hpp"

#include <algorithm>
#include <iostream>
#include <nlohmann/json.hpp>
#include <sstream>

void LoaderRegistry::registerLoader(std::unique_ptr<IFormatLoader> loader) {
    if (!loader) {
        std::cerr << "LoaderRegistry: Attempted to register null loader" << std::endl;
        return;
    }

    //std::cout << "LoaderRegistry: Registered loader '" << loader->getLoaderName() << "'" << std::endl;
    m_loaders.push_back(std::move(loader));
}

LoadResult LoaderRegistry::tryLoad(std::string const & format,
                                   DM_DataType dataType,
                                   std::string const & filepath,
                                   nlohmann::json const & config) {
    // Try each registered loader
    for (auto const & loader: m_loaders) {
        if (loader->supportsFormat(format, dataType)) {
            std::cout << "LoaderRegistry: Trying loader '" << loader->getLoaderName()
                      << "' for format '" << format << "'" << std::endl;

            try {
                LoadResult result = loader->load(filepath, dataType, config);
                if (result.success) {
                    std::cout << "LoaderRegistry: Successfully loaded with '"
                              << loader->getLoaderName() << "'" << std::endl;
                    return result;
                } else {
                    std::cout << "LoaderRegistry: Loader '" << loader->getLoaderName()
                              << "' failed: " << result.error_message << std::endl;
                }
            } catch (std::exception const & e) {
                std::cout << "LoaderRegistry: Loader '" << loader->getLoaderName()
                          << "' threw exception: " << e.what() << std::endl;
            } catch (...) {
                std::cout << "LoaderRegistry: Loader '" << loader->getLoaderName()
                          << "' threw unknown exception" << std::endl;
            }
        }
    }

    // No loader could handle this format
    std::ostringstream error_msg;
    error_msg << "No registered loader supports format '" << format
              << "' for data type " << static_cast<int>(dataType);
    return LoadResult(error_msg.str());
}

LoadResult LoaderRegistry::trySave(std::string const & format,
                                   DM_DataType dataType,
                                   std::string const & filepath,
                                   nlohmann::json const & config,
                                   void const * data) {
    if (!data) {
        return LoadResult("Data pointer is null");
    }

    // Try each registered loader
    for (auto const & loader: m_loaders) {
        if (loader->supportsFormat(format, dataType)) {
            std::cout << "LoaderRegistry: Trying to save with loader '" << loader->getLoaderName()
                      << "' for format '" << format << "'" << std::endl;

            try {
                LoadResult result = loader->save(filepath, dataType, config, data);
                if (result.success) {
                    std::cout << "LoaderRegistry: Successfully saved with '"
                              << loader->getLoaderName() << "'" << std::endl;
                    return result;
                } else {
                    std::cout << "LoaderRegistry: Saver '" << loader->getLoaderName()
                              << "' failed: " << result.error_message << std::endl;
                }
            } catch (std::exception const & e) {
                std::cout << "LoaderRegistry: Saver '" << loader->getLoaderName()
                          << "' threw exception: " << e.what() << std::endl;
            } catch (...) {
                std::cout << "LoaderRegistry: Saver '" << loader->getLoaderName()
                          << "' threw unknown exception" << std::endl;
            }
        }
    }

    // No loader could handle this format for saving
    std::ostringstream error_msg;
    error_msg << "No registered loader supports saving format '" << format
              << "' for data type " << static_cast<int>(dataType);
    return LoadResult(error_msg.str());
}

bool LoaderRegistry::isFormatSupported(std::string const & format, DM_DataType dataType) const {
    return std::ranges::any_of(m_loaders,
                               [&](auto const & loader) {
                                   return loader->supportsFormat(format, dataType);
                               });
}

BatchLoadResult LoaderRegistry::tryLoadBatch(std::string const & format,
                                             DM_DataType dataType,
                                             std::string const & filepath,
                                             nlohmann::json const & config) {
    // Try each registered loader
    for (auto const & loader: m_loaders) {
        if (loader->supportsFormat(format, dataType)) {
            std::cout << "LoaderRegistry: Trying batch loader '" << loader->getLoaderName()
                      << "' for format '" << format << "'" << std::endl;

            try {
                BatchLoadResult result;

                // Check if loader supports batch loading for this format/type
                if (loader->supportsBatchLoading(format, dataType)) {
                    std::cout << "LoaderRegistry: Using native batch loading" << std::endl;
                    result = loader->loadBatch(filepath, dataType, config);
                } else {
                    // Fall back to single load wrapped in batch
                    std::cout << "LoaderRegistry: Falling back to single load" << std::endl;
                    LoadResult single_result = loader->load(filepath, dataType, config);
                    if (single_result.success) {
                        result = BatchLoadResult::fromVector({std::move(single_result)});
                    } else {
                        result = BatchLoadResult::error(single_result.error_message);
                    }
                }

                if (result.success) {
                    std::cout << "LoaderRegistry: Successfully batch loaded " << result.results.size()
                              << " object(s) with '" << loader->getLoaderName() << "'" << std::endl;
                    return result;
                } else {
                    std::cout << "LoaderRegistry: Batch loader '" << loader->getLoaderName()
                              << "' failed: " << result.error_message << std::endl;
                }
            } catch (std::exception const & e) {
                std::cout << "LoaderRegistry: Batch loader '" << loader->getLoaderName()
                          << "' threw exception: " << e.what() << std::endl;
            } catch (...) {
                std::cout << "LoaderRegistry: Batch loader '" << loader->getLoaderName()
                          << "' threw unknown exception" << std::endl;
            }
        }
    }

    // No loader could handle this format
    std::ostringstream error_msg;
    error_msg << "No registered loader supports batch loading format '" << format
              << "' for data type " << static_cast<int>(dataType);
    return BatchLoadResult::error(error_msg.str());
}

bool LoaderRegistry::isBatchLoadingSupported(std::string const & format, DM_DataType dataType) const {
    return std::ranges::any_of(m_loaders,
                               [&](auto const & loader) {
                                   return loader->supportsFormat(format, dataType) &&
                                          loader->supportsBatchLoading(format, dataType);
                               });
}

std::vector<std::string> LoaderRegistry::getSupportedFormats(DM_DataType dataType) const {
    std::vector<std::string> formats;

    auto addUnique = [&formats](std::string const & format) {
        if (!format.empty() &&
            std::ranges::find(formats, format) == formats.end()) {
            formats.push_back(format);
        }
    };

    for (auto const & loader: m_loaders) {
        for (auto const & info: loader->getLoaderInfo()) {
            if (info.data_type == dataType || loader->supportsFormat(info.format, dataType)) {
                addUnique(info.format);
            }
        }
        for (auto const & info: loader->getSaverInfo()) {
            if (info.data_type == dataType || loader->supportsFormat(info.format, dataType)) {
                addUnique(info.format);
            }
        }
    }

    return formats;
}

std::vector<SaverInfo> LoaderRegistry::getSupportedSaveFormats() const {
    std::vector<SaverInfo> all;
    for (auto const & loader: m_loaders) {
        auto infos = loader->getSaverInfo();
        all.insert(all.end(),
                   std::make_move_iterator(infos.begin()),
                   std::make_move_iterator(infos.end()));
    }
    return all;
}

std::vector<SaverInfo> LoaderRegistry::getSupportedSaveFormats(DM_DataType dataType) const {
    std::vector<SaverInfo> filtered;
    for (auto const & loader: m_loaders) {
        for (auto & info: loader->getSaverInfo()) {
            if (info.data_type == dataType) {
                filtered.push_back(std::move(info));
            }
        }
    }
    return filtered;
}

std::vector<LoaderInfo> LoaderRegistry::getSupportedLoadFormats() const {
    std::vector<LoaderInfo> all;
    for (auto const & loader: m_loaders) {
        auto infos = loader->getLoaderInfo();
        all.insert(all.end(),
                   std::make_move_iterator(infos.begin()),
                   std::make_move_iterator(infos.end()));
    }
    return all;
}

std::vector<LoaderInfo> LoaderRegistry::getSupportedLoadFormats(DM_DataType dataType) const {
    std::vector<LoaderInfo> filtered;
    for (auto const & loader: m_loaders) {
        for (auto & info: loader->getLoaderInfo()) {
            if (info.data_type == dataType) {
                filtered.push_back(std::move(info));
            }
        }
    }
    return filtered;
}

std::optional<std::string> LoaderRegistry::validateLoadConfig(
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config) const {
    if (!config.is_object() && !config.is_null()) {
        return "Load config must be a JSON object";
    }

    std::optional<std::string> first_error;
    bool matched_any = false;
    for (auto const & loader: m_loaders) {
        if (!loader->supportsFormat(format, dataType)) {
            continue;
        }
        matched_any = true;
        auto err = loader->validateLoadConfig(format, dataType, config);
        if (!err.has_value()) {
            return std::nullopt;
        }
        if (!first_error.has_value()) {
            first_error = std::move(err);
        }
    }

    if (!matched_any) {
        return "No registered loader supports format '" + format +
               "' for data type " + std::to_string(static_cast<int>(dataType));
    }
    return first_error;
}

std::optional<std::string> LoaderRegistry::validateSaveConfig(
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config) const {
    if (!config.is_object() && !config.is_null()) {
        return "Save config must be a JSON object";
    }

    std::optional<std::string> saver_error;
    std::optional<std::string> fallback_error;
    bool matched_any = false;

    for (auto const & loader: m_loaders) {
        if (!loader->supportsFormat(format, dataType)) {
            continue;
        }
        matched_any = true;
        auto err = loader->validateSaveConfig(format, dataType, config);
        if (!err.has_value()) {
            return std::nullopt;
        }

        bool const advertises_saver = !loader->getSaverInfo().empty();
        if (advertises_saver && !saver_error.has_value()) {
            saver_error = std::move(err);
        } else if (!fallback_error.has_value()) {
            fallback_error = std::move(err);
        }
    }

    if (!matched_any) {
        return "No registered loader supports saving format '" + format +
               "' for data type " + std::to_string(static_cast<int>(dataType));
    }
    return saver_error.has_value() ? saver_error : fallback_error;
}

LoaderRegistry & LoaderRegistry::getInstance() {
    static LoaderRegistry instance;
    return instance;
}