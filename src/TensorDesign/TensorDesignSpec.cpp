/**
 * @file TensorDesignSpec.cpp
 * @brief `reflect-cpp` JSON parsing and serialization for declarative `DesignSpec` recipes
 */
#include "TensorDesign/TensorDesignSpec.hpp"

#include <rfl/DefaultIfMissing.hpp>
#include <rfl/json.hpp>

#include <utility>

namespace Neuralyzer::TensorDesign {

std::expected<DesignSpec, Transforms::V2::PipelineError>
parseDesignSpecJson(std::string_view const json) {
    auto parsed = rfl::json::read<DesignSpec, rfl::DefaultIfMissing>(std::string{json});
    if (!parsed) {
        return std::unexpected(Transforms::V2::PipelineError{
                .code = Transforms::V2::PipelineErrorCode::ParameterParseError,
                .operation_name = {},
                .message = parsed.error().what()});
    }
    return std::move(parsed.value());
}

std::string serializeDesignSpecJson(DesignSpec const & spec) {
    return rfl::json::write(spec);
}

}// namespace Neuralyzer::TensorDesign
