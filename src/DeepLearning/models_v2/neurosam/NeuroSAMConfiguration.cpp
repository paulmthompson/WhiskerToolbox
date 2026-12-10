/**
 * @file NeuroSAMConfiguration.cpp
 * @brief Implementation of NeuroSAMModel configuration helpers.
 */

#include "NeuroSAMConfiguration.hpp"

#include "NeuroSAMModel.hpp"

#include <rfl/DefaultIfMissing.hpp>
#include <rfl/json.hpp>

namespace dl {

void applyNeuroSAMConfiguration(
        NeuroSAMModel & model,
        NeuroSAMModelParams const & params) {
    model.setCacheMemoryEmbeddings(params.cache_memory_embeddings);
}

bool neurosamConfigurationComplete(
        NeuroSAMModelParams const & params) noexcept {
    (void) params;
    return true;
}

std::string neurosamFormJsonFromStored(std::string const & stored_json) {
    auto parsed =
            rfl::json::read<NeuroSAMModelParams, rfl::DefaultIfMissing>(
                    stored_json);
    if (!parsed) {
        return rfl::json::write(NeuroSAMModelParams{});
    }
    return rfl::json::write(*parsed);
}

std::string neurosamStoredJsonFromForm(
        std::string const & form_json,
        bool applied) {
    (void) applied;
    auto parsed =
            rfl::json::read<NeuroSAMModelParams, rfl::DefaultIfMissing>(
                    form_json);
    if (!parsed) {
        return form_json;
    }
    return rfl::json::write(*parsed);
}

}// namespace dl
