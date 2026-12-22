/**
 * @file PipelineOutputBuilder.hpp
 * @brief Bulk Structure-of-Arrays container assembly and survivor bitmask tracking for transform pipelines
 *
 * Buffers produced `(TimeFrameIndex, Element)` pairs in contiguous parallel vectors (`times_`,
 * `values_`) and constructs the target container in a single bulk pass during `finalize()`,
 * avoiding per-element `addAtTime` observer/CoW/cache churn and per-float temporary vector
 * allocations. For empty-filterable spatial outputs (`Mask2D`, `Line2D`), empty results are
 * dropped while lazily recording a `BitmaskSurvivor1To1` mapping (or `16 B` `AffineBijection1To1`
 * when every candidate element survives).
 *
 * @note Owns output buffering and survivor-index bookkeeping during a single pipeline pass;
 *       `EntityRegistry` binding and `OpNode` commitment belong to bound caller endpoints.
 */
#ifndef PIPELINE_OUTPUT_BUILDER_HPP
#define PIPELINE_OUTPUT_BUILDER_HPP

#include "Entity/Lineage/IndexMappings.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <concepts>
#include <cstddef>
#include <memory>
#include <ranges>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace Neuralyzer::Transforms::V2 {

template<typename>
inline constexpr bool always_false = false;

/**
 * @brief Helper for adding a single element to an existing container instance when incremental
 *        mutation is explicitly requested by legacy callers.
 */
template<typename Container, typename Element>
void addElementToContainer(Container & container, TimeFrameIndex time, Element && element) {
    if constexpr (requires { container.appendAtTime(time, std::vector<Element>{}, NotifyObservers::No); }) {
        container.appendAtTime(time, std::vector<Element>{std::forward<Element>(element)}, NotifyObservers::No);
    } else if constexpr (requires { container.addAtTime(time, std::forward<Element>(element), NotifyObservers::No); }) {
        container.addAtTime(time, std::forward<Element>(element), NotifyObservers::No);
    } else {
        static_assert(always_false<Container>, "Container type does not support addAtTime or appendAtTime");
    }
}

/**
 * @brief Bulk SoA output container builder with zero-overhead survivor bitmask capture.
 */
template<typename Container, typename Element>
class PipelineOutputBuilder {
public:
    static constexpr bool filters_empty_elements =
            requires(Element const & e) {
                { e.empty() } -> std::convertible_to<bool>;
            };

    explicit PipelineOutputBuilder(std::shared_ptr<TimeFrame> tf, std::size_t reserve_hint = 0U)
        : tf_(std::move(tf)) {
        if (reserve_hint > 0U) {
            reserve(reserve_hint);
        }
    }

    void reserve(std::size_t capacity) {
        times_.reserve(capacity);
        values_.reserve(capacity);
    }

    /**
     * @brief Record a candidate output element (or skip it when empty for spatial geometry outputs).
     */
    void add(TimeFrameIndex time, Element element) {
        if constexpr (filters_empty_elements) {
            if (element.empty()) {
                recordCandidateOutcome(false);
                return;
            }
        }
        recordCandidateOutcome(true);
        times_.push_back(time);
        values_.push_back(std::move(element));
    }

    /**
     * @brief Record an explicit dropped candidate at the current input position (e.g., an input
     *        element skipped before transformation because a secondary zipped stream lacked data).
     */
    void recordSkippedInput() {
        recordCandidateOutcome(false);
    }

    /**
     * @brief Ingest a contiguous chunk of `(times, elements)` in bulk.
     *
     * @pre times.size() == elements.size()
     */
    void addBatch(std::span<TimeFrameIndex const> times, std::span<Element> elements) {
        for (std::size_t i = 0U; i < elements.size(); ++i) {
            add(times[i], std::move(elements[i]));
        }
    }

    [[nodiscard]] std::size_t size() const noexcept { return values_.size(); }
    [[nodiscard]] std::size_t candidateCount() const noexcept { return candidate_count_; }
    [[nodiscard]] bool hasDroppedElements() const noexcept { return has_drops_; }

    /**
     * @brief Return the exact flat-index mapping from candidate inputs to surviving output elements.
     *
     * Collapses to a `16 B` `AffineBijection1To1` whenever `0` candidates were dropped, and builds
     * a compact `BitmaskSurvivor1To1` (`<= 27 KB` at `200,000` elements) otherwise.
     */
    [[nodiscard]] Neuralyzer::Entity::Lineage::MappingDescriptor buildElementMapping() const {
        if (!has_drops_) {
            return Neuralyzer::Entity::Lineage::AffineBijection1To1{
                    .element_count = values_.size(),
                    .src_offset = 0};
        }
        auto copy = survivor_builder_;
        return std::move(copy).finish();
    }

    /**
     * @brief Construct the output container in a single bulk SoA pass.
     */
    std::shared_ptr<Container> finalize() {
        if constexpr (std::is_constructible_v<
                              Container,
                              std::vector<Element> &&,
                              std::vector<TimeFrameIndex> &&>) {
            auto container = std::make_shared<Container>(std::move(values_), std::move(times_));
            if constexpr (requires { container->setTimeFrame(tf_); }) {
                container->setTimeFrame(tf_);
            }
            return container;
        } else {
            auto paired = std::views::iota(std::size_t{0}, times_.size()) |
                          std::views::transform([this](std::size_t idx) {
                              return std::pair<TimeFrameIndex, Element>{
                                      times_[idx], std::move(values_[idx])};
                          });
            auto container = std::make_shared<Container>(paired);
            if constexpr (requires { container->setTimeFrame(tf_); }) {
                container->setTimeFrame(tf_);
            }
            times_.clear();
            values_.clear();
            return container;
        }
    }

private:
    void recordCandidateOutcome(bool survived) {
        if (!survived && !has_drops_) {
            has_drops_ = true;
            survivor_builder_ = Neuralyzer::Entity::Lineage::BitmaskSurvivorBuilder(
                    candidate_count_ + 64U);
            for (std::size_t i = 0U; i < candidate_count_; ++i) {
                survivor_builder_.push(true);
            }
        }
        if (has_drops_) {
            survivor_builder_.push(survived);
        }
        ++candidate_count_;
    }

    std::shared_ptr<TimeFrame> tf_;
    std::vector<TimeFrameIndex> times_;
    std::vector<Element> values_;
    std::size_t candidate_count_{0U};
    bool has_drops_{false};
    Neuralyzer::Entity::Lineage::BitmaskSurvivorBuilder survivor_builder_;
};

}// namespace Neuralyzer::Transforms::V2

#endif// PIPELINE_OUTPUT_BUILDER_HPP