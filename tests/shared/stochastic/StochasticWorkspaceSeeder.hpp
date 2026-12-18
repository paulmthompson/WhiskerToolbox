/**
 * @file StochasticWorkspaceSeeder.hpp
 * @brief Reusable DataManager multi-clock and multi-family workspace seeder for integration fuzzers
 *
 * Populates a DataManager with two synchronized TimeFrame clocks ("time" at 10-tick stride and
 * "fast_clk" at 5-tick stride) and SSO-sized (`<= 10` char) container families across all 7
 * DataObject types. Zero dependency on ShadowOracle.
 */
#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_WORKSPACE_SEEDER_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_WORKSPACE_SEEDER_HPP

#include "DataTypeEnum/DM_DataType.hpp"

#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <vector>

class DataManager;
class TimeFrame;

namespace Neuralyzer::TestStochastic {

/**
 * @brief Metadata for a container key registered into a fuzzed DataManager workspace.
 */
struct HostedDataSlot {
    std::string_view key{};
    DM_DataType data_type{DM_DataType::Unknown};
};

/**
 * @brief Pair of registered TimeFrame clocks seeded by seedTwoClockWorkspace().
 */
struct TwoClockHandles {
    std::shared_ptr<TimeFrame> primary_clock;  ///< Registered under TimeKey("time") (40 ticks, stride 10)
    std::shared_ptr<TimeFrame> secondary_clock;///< Registered under TimeKey("fast_clk") (80 ticks, stride 5)
};

/**
 * @brief Seed "time" and "fast_clk" TimeFrames into @p dm.
 */
[[nodiscard]] TwoClockHandles seedTwoClockWorkspace(DataManager & dm);

/**
 * @brief Seed one DM_DataType family into @p dm using canonical SSO-friendly (`<= 10` char) keys
 *        and append the newly hosted container slots to @p out_slots.
 *
 * Hosted keys per family:
 * - `Points`: `"pts_a"`, `"pts_b"`
 * - `Line`: `"line_a"`, `"line_b"`
 * - `Mask`: `"mask_a"`, `"mask_b"`
 * - `DigitalEvent`: `"ev_a"`, `"ev_b"`
 * - `DigitalInterval`: `"iv_dis_a"`, `"iv_dis_b"` (`Disjoint`), `"iv_ovl_a"`, `"iv_ovl_b"` (`Overlapping`)
 * - `Analog`: `"ana_dense"`, `"ana_sparse"`
 * - `Tensor`: `"ten_ord"`, `"ten_iv"`, `"ten_time"`, `"ten_eid"`, `"ten_lazy"`
 */
void seedWorkspaceFamily(
        DataManager & dm,
        DM_DataType family,
        std::shared_ptr<TimeFrame> const & primary_clock,
        std::mt19937_64 & rng,
        std::uint64_t & next_payload_serial,
        std::vector<HostedDataSlot> & out_slots);

/**
 * @brief Return the sibling container key for cross-container move/copy on RaggedTimeSeries or DigitalEventSeries.
 */
[[nodiscard]] std::string siblingDiscreteContainerKey(std::string const & primary_key);

/**
 * @brief Pick a distinct sibling DigitalIntervalSeries key across Disjoint and Overlapping pairs.
 */
[[nodiscard]] std::string siblingIntervalContainerKey(
        std::string const & primary_key,
        std::mt19937_64 & rng);

}// namespace Neuralyzer::TestStochastic

#endif// NEURALYZER_TESTS_SHARED_STOCHASTIC_WORKSPACE_SEEDER_HPP
