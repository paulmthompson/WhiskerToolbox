/**
 * @file register_tensordesign_commands.cpp
 * @brief Registers TensorDesign-owned commands with CommandRegistry.
 */
#include "TensorDesign/register_tensordesign_commands.hpp"

#include "Commands/Core/CommandRegistry.hpp"
#include "TensorDesign/Commands/BuildTensorDesign.hpp"
#include "TensorDesign/Commands/BuildTensorDesignUIHints.hpp"

namespace Neuralyzer::TensorDesign {

void register_tensordesign_commands() {
    auto & reg = commands::CommandRegistry::instance();

    if (!reg.isKnown("BuildTensorDesign")) {
        commands::registerTypedCommand<commands::BuildTensorDesign,
                                       commands::BuildTensorDesignParams>(
                reg,
                "BuildTensorDesign",
                {.name = "BuildTensorDesign",
                 .description =
                         "Assemble a multi-column TensorData from a declarative TensorDesign JSON specification",
                 .category = "tensors",
                 .supports_undo = false,
                 .supported_data_types = {"TensorData"}},
                commands::annotateBuildTensorDesignSchema);
    }
}

}// namespace Neuralyzer::TensorDesign
