/**
 * @file register_datasynthesizer_commands.cpp
 * @brief Registers DataSynthesizer-owned commands with the CommandRegistry singleton
 */

#include "DataSynthesizer/register_datasynthesizer_commands.hpp"

#include "Commands/Core/CommandRegistry.hpp"
#include "DataSynthesizer/Commands/SynthesizeData.hpp"
#include "ParameterSchema/ParameterSchema.hpp"

namespace Neuralyzer::DataSynthesizer {

namespace {

void annotateSynthesizeDataSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "output_key").tooltip =
            "DataManager key under which to store the synthesized data object";
    requireField(schema, "generator_name").tooltip =
            "Name of the registered generator in GeneratorRegistry (e.g. \"SineWave\")";
    requireField(schema, "output_type").tooltip =
            "Canonical output container type produced by the selected generator";
    requireField(schema, "parameters").tooltip =
            "Generator-specific parameter object matching GeneratorRegistry::getSchema(generator_name)";

    auto & time_key = requireField(schema, "time_key");
    time_key.tooltip = "Target TimeFrame key (defaults to \"<output_key>_time\" when omitted)";
    time_key.is_advanced = true;

    auto & time_frame_mode = requireField(schema, "time_frame_mode");
    time_frame_mode.tooltip =
            R"(TimeFrame lifecycle policy: "create_new" (default), "use_existing", or "overwrite")";
    time_frame_mode.allowed_values = {"create_new", "use_existing", "overwrite"};
    time_frame_mode.is_advanced = true;
}

}// namespace

void register_datasynthesizer_commands() {
    auto & reg = commands::CommandRegistry::instance();

    if (reg.isKnown("SynthesizeData")) {
        return;
    }

    commands::registerTypedCommand<commands::SynthesizeData, commands::SynthesizeDataParams>(
            reg,
            "SynthesizeData",
            {.name = "SynthesizeData",
             .description = "Generate synthetic data using a registered generator and store it in DataManager",
             .category = "data_generation",
             .supports_undo = false,
             .supported_data_types = {
                     "AnalogTimeSeries",
                     "DigitalEventSeries",
                     "DigitalIntervalSeries",
                     "PointData",
                     "LineData",
                     "MaskData"},
             .parameter_schema = {}},
            annotateSynthesizeDataSchema);
}

}// namespace Neuralyzer::DataSynthesizer
