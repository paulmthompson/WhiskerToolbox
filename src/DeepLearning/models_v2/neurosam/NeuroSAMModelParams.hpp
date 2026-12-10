/**
 * @file NeuroSAMModelParams.hpp
 * @brief Serializable configuration parameters for NeuroSAMModel.
 */

#ifndef NEURALYZER_NEUROSAM_MODEL_PARAMS_HPP
#define NEURALYZER_NEUROSAM_MODEL_PARAMS_HPP

namespace dl {

/**
 * @brief User-configurable parameters for @c NeuroSAMModel.
 *
 * Persisted in workspace state under @c model_configurations["neurosam"].
 */
struct NeuroSAMModelParams {
    /// Encode and cache reference memory frame/mask embeddings (and reuse query encodings across prompts) when 3-stage weights are loaded.
    bool cache_memory_embeddings = false;
};

}// namespace dl

#endif// NEURALYZER_NEUROSAM_MODEL_PARAMS_HPP
