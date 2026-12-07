/**
 * @file Spike2PythonFormatLoader.hpp
 * @brief Optional Spike2 loader skeleton backed by embedded Python and CED SonPy.
 */

#ifndef SPIKE2_PYTHON_FORMAT_LOADER_HPP
#define SPIKE2_PYTHON_FORMAT_LOADER_HPP

#include "IO/core/IFormatLoader.hpp"
#include "ParameterSchema/FieldTypes.hpp"

#include <optional>
#include <string>
#include <vector>

class PythonEngine;

/**
 * @brief Analog preprocessing options for Spike2 ADC waveform channels.
 */
struct Spike2ProcessingOptions {
    bool invert{false};
    bool subtract_mean{false};
};

/**
 * @brief Path-free format options for Spike2/SonPy loader entries.
 *
 * Each entry selects one channel and output type. Use ``channel``,
 * ``processing``, and optional ``threshold`` for ADC-derived outputs.
 */
struct Spike2SonPyLoadFormat {
    std::optional<parameter_schema::NonNegativeInt> channel;
    Spike2ProcessingOptions processing;
    std::optional<float> threshold;
};

/**
 * @brief Legacy loader options for Spike2/SonPy JSON entries (bundles filepath).
 */
struct Spike2SonPyLoaderOptions {
    std::string filepath;
    std::optional<int> channel;
    Spike2ProcessingOptions processing;
    std::optional<float> threshold;
};

/**
 * @brief Optional format loader for Spike2 files via Python SonPy.
 *
 * Phase 2 is a registration and dependency skeleton: it supports discovery,
 * batch loading metadata, and clear errors when SonPy or the extraction helper
 * is unavailable. Actual `.smr`/`.smrx` extraction is implemented in later
 * phases.
 */
class Spike2PythonFormatLoader final : public IFormatLoader {
public:
    explicit Spike2PythonFormatLoader(PythonEngine & engine);
    ~Spike2PythonFormatLoader() override = default;

    LoadResult load(std::string const & filepath,
                    DM_DataType dataType,
                    nlohmann::json const & config) const override;

    bool supportsBatchLoading(std::string const & format,
                              DM_DataType dataType) const override;

    BatchLoadResult loadBatch(std::string const & filepath,
                              DM_DataType dataType,
                              nlohmann::json const & config) const override;

    bool supportsFormat(std::string const & format, DM_DataType dataType) const override;

    std::string getLoaderName() const override;

    [[nodiscard]] std::vector<LoaderInfo> getLoaderInfo() const override;

private:
    [[nodiscard]] BatchLoadResult loadFromPythonPayload(std::string const & filepath,
                                                        DM_DataType dataType,
                                                        nlohmann::json const & config) const;

    PythonEngine & _engine;
};

#endif// SPIKE2_PYTHON_FORMAT_LOADER_HPP
