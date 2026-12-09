/**
 * @file NeuroSAMParamSchemas.hpp
 * @brief ParameterSchema UI-hint annotator for NeuroSAMModelParams.
 */

#ifndef NEURALYZER_NEUROSAM_PARAM_SCHEMAS_HPP
#define NEURALYZER_NEUROSAM_PARAM_SCHEMAS_HPP

#include "ParameterSchema/ParameterSchema.hpp"

namespace dl {

/**
 * @brief Populate human-readable display name and tooltip hints for @c NeuroSAMModelParams.
 */
inline void annotateNeuroSAMModelSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & cache_mem = requireField(schema, "cache_memory_embeddings");
    cache_mem.display_name = "Cache Memory & Query Embeddings";
    cache_mem.tooltip =
            "When 3-stage NeuroSAM weights (encode_image, encode_memory, decode) are loaded, "
            "encode static reference memory frame/mask pairs once and reuse cached embeddings "
            "across frames, and reuse N-frame query image encodings across multiple object prompts.";
}

}// namespace dl

#endif// NEURALYZER_NEUROSAM_PARAM_SCHEMAS_HPP
