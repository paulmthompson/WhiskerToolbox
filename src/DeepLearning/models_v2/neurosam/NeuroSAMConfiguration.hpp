/**
 * @file NeuroSAMConfiguration.hpp
 * @brief Apply and validate NeuroSAMModelParams against NeuroSAMModel.
 */

#ifndef NEURALYZER_NEUROSAM_CONFIGURATION_HPP
#define NEURALYZER_NEUROSAM_CONFIGURATION_HPP

#include "NeuroSAMModelParams.hpp"

#include <string>

namespace dl {

class NeuroSAMModel;

/**
 * @brief Apply persisted configuration parameters to a live @c NeuroSAMModel instance.
 */
void applyNeuroSAMConfiguration(
        NeuroSAMModel & model,
        NeuroSAMModelParams const & params);

/**
 * @brief Whether @c NeuroSAMModelParams is complete enough to allow weight loading.
 *
 * Always returns @c true because all @c NeuroSAMModelParams fields have valid defaults
 * and weight loading does not require pre-applying mandatory dimensions.
 */
[[nodiscard]] bool
neurosamConfigurationComplete(NeuroSAMModelParams const & params) noexcept;

/**
 * @brief Normalize stored configuration JSON into canonical form JSON for @c AutoParamWidget.
 */
[[nodiscard]] std::string
neurosamFormJsonFromStored(std::string const & stored_json);

/**
 * @brief Convert form JSON from @c AutoParamWidget into canonical stored configuration JSON.
 */
[[nodiscard]] std::string
neurosamStoredJsonFromForm(std::string const & form_json, bool applied);

}// namespace dl

#endif// NEURALYZER_NEUROSAM_CONFIGURATION_HPP
