/**
 * @file register_diagnostics_commands.cpp
 * @brief Registers Diagnostics-owned commands with CommandRegistry.
 */

#include "Diagnostics/register_diagnostics_commands.hpp"

#include "Commands/Core/CommandRegistry.hpp"
#include "Diagnostics/Commands/PropagateUncertainty.hpp"
#include "Diagnostics/Commands/PropagateUncertaintyUIHints.hpp"

namespace Neuralyzer::Diagnostics {

void register_diagnostics_commands() {
    auto & reg = commands::CommandRegistry::instance();

    if (!reg.isKnown("PropagateUncertainty")) {
        commands::registerTypedCommand<commands::PropagateUncertainty,
                                       commands::PropagateUncertaintyParams>(
                reg,
                "PropagateUncertainty",
                {.name = "PropagateUncertainty",
                 .description =
                         "Propagate upstream root measurement uncertainty across a derived container's provenance DAG",
                 .category = "diagnostics",
                 .supports_undo = false,
                 .supported_data_types = {"AnalogTimeSeries", "TensorData"}},
                commands::annotatePropagateUncertaintySchema);
    }
}

}// namespace Neuralyzer::Diagnostics
