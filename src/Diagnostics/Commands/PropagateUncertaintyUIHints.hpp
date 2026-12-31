/**
 * @file PropagateUncertaintyUIHints.hpp
 * @brief ParameterSchema annotations for `PropagateUncertaintyParams`.
 *
 * Supplies tooltips, numeric bounds, and allowed-value hints for the extracted
 * `PropagateUncertaintyParams` schema without introducing UI widget dependencies.
 *
 * @note Owns only declarative schema metadata enrichment over `ParameterSchema`.
 */

#ifndef NEURALYZER_DIAGNOSTICS_COMMANDS_PROPAGATE_UNCERTAINTY_UI_HINTS_HPP
#define NEURALYZER_DIAGNOSTICS_COMMANDS_PROPAGATE_UNCERTAINTY_UI_HINTS_HPP

#include "ParameterSchema/ParameterSchema.hpp"

namespace commands {

/**
 * @brief Annotate an extracted `ParameterSchema` for `PropagateUncertaintyParams`.
 *
 * @param schema Schema extracted from `PropagateUncertaintyParams` to enrich in place.
 *
 * @pre `schema` was extracted from `PropagateUncertaintyParams` so all expected fields exist.
 */
inline void annotatePropagateUncertaintySchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & target = requireField(schema, "target_key");
    target.tooltip = "DataManager key of the derived target container to evaluate";
    target.dynamic_combo = true;

    auto & strategy = requireField(schema, "strategy");
    strategy.tooltip = "Propagation strategy identifier ('ensemble' or 'interval')";
    strategy.allowed_values = {"ensemble", "interval"};

    auto & num_draws = requireField(schema, "num_draws");
    num_draws.tooltip = "Number of Monte Carlo draws to execute";
    num_draws.min_value = 1.0;

    requireField(schema, "seed").tooltip = "Deterministic master PRNG seed";

    auto & conf = requireField(schema, "confidence_level");
    conf.tooltip = "Confidence interval coverage probability strictly inside (0, 1)";
    conf.min_value = 0.01;
    conf.max_value = 0.999;

    auto & fcol = requireField(schema, "feature_col");
    fcol.tooltip = "0-based feature column index of the target to summarize";
    fcol.min_value = 0.0;

    requireField(schema, "root_uncertainties").tooltip =
            "Upstream root container keys and their isotropic Gaussian standard deviations";

    requireField(schema, "output_key").tooltip =
            "Destination DataManager key for the 2D summary TensorData (nominal, lower, upper, sd, bias)";

    requireField(schema, "output_draws_key").tooltip =
            "Optional destination DataManager key for the raw 3D draws TensorData [K, N, C]";

    requireField(schema, "source_label").tooltip =
            "Semantic uncertainty budget label recorded in the provenance OpNode (e.g. 'input_measurement')";
}

}// namespace commands

#endif// NEURALYZER_DIAGNOSTICS_COMMANDS_PROPAGATE_UNCERTAINTY_UI_HINTS_HPP
