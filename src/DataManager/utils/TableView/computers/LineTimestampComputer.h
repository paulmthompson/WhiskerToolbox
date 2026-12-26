#ifndef LINE_TIMESTAMP_COMPUTER_H
#define LINE_TIMESTAMP_COMPUTER_H

#include "Lines/Line_Data.hpp"
#include "utils/TableView/interfaces/IColumnComputer.h"

#include <memory>
#include <string>

/**
 * @brief Computer that extracts timestamps from line data.
 *
 * Source type: LineData
 * Selector type: Timestamp
 * Output type: int64_t
 * 
 * Given a line source and a Timestamp-based ExecutionPlan, extracts the timestamp
 * value for each line. Multiple lines at the same timestamp are expanded into
 * separate rows, each with the same timestamp value.
 */
class LineTimestampComputer : public IColumnComputer<int64_t> {
public:
    LineTimestampComputer(std::shared_ptr<LineData> lineSource,
                          std::string sourceName,
                          std::shared_ptr<TimeFrame> sourceTimeFrame)
        : m_lineSource(std::move(lineSource)),
          m_sourceName(std::move(sourceName)),
          m_sourceTimeFrame(std::move(sourceTimeFrame)) {}

    [[nodiscard]] std::pair<std::vector<int64_t>, ColumnEntityIds> compute(ExecutionPlan const & plan) const override {
        // Determine rows: entity-expanded rows take precedence
        std::vector<TimeFrameIndex> indices;
        std::vector<std::optional<int>> entityIdx;
        if (!plan.getRows().empty()) {
            auto const & rows = plan.getRows();
            indices.reserve(rows.size());
            entityIdx.reserve(rows.size());
            for (auto const & r: rows) {
                indices.push_back(r.timeIndex);
                entityIdx.push_back(r.entityIndex);
            }
        } else if (plan.hasIndices()) {
            indices = plan.getIndices();
            entityIdx.resize(indices.size());
        } else {
            auto const & intervals = plan.getIntervals();
            indices.reserve(intervals.size());
            entityIdx.reserve(intervals.size());
            for (auto const & interval: intervals) {
                indices.push_back(interval.start);
                entityIdx.emplace_back(std::nullopt);
            }
        }

        size_t const rowCount = indices.size();
        std::vector<int64_t> results;
        results.reserve(rowCount);

        // Use the plan's timeframe (rows are expressed in this timeframe)
        auto targetTF = plan.getTimeFrame().get();
        std::vector<EntityId> entityIds;
        entityIds.reserve(rowCount);

        for (size_t r = 0; r < rowCount; ++r) {
            TimeFrameIndex const tfIndex = indices[r];
            ClockTicks const ticks = (targetTF != nullptr && targetTF->getTotalFrameCount() > 0)
                                             ? targetTF->getTimeAtIndex(tfIndex)
                                             : ClockTicks{tfIndex.getValue()};
            auto entity_ids_view = m_lineSource->getEntityIdsAtTime(ticks);
            std::vector<EntityId> this_time_entityIds(entity_ids_view.begin(), entity_ids_view.end());

            // Check if lines exist at this timestamp
            if (this_time_entityIds.empty()) {
                // No lines at this timestamp, return -1
                results.push_back(-1);
                entityIds.push_back(EntityId(0));
            } else {
                // Lines exist at this timestamp
                // Prefer direct entity access if entity index is present
                if (auto const opt_entity_idx = entityIdx[r];
                    opt_entity_idx.has_value() && *opt_entity_idx >= 0) {
                    auto const entity_index = static_cast<std::size_t>(*opt_entity_idx);
                    if (entity_index < this_time_entityIds.size()) {
                        entityIds.push_back(this_time_entityIds[entity_index]);
                    } else {
                        entityIds.push_back(EntityId(0));
                    }
                } else {
                    // Use first entity if no specific entity index
                    entityIds.push_back(this_time_entityIds[0]);
                }

                // Convert TimeFrameIndex to int64_t timestamp
                results.push_back(static_cast<int64_t>(tfIndex.getValue()));
            }
        }

        return {results, entityIds};
    }

    [[nodiscard]] auto getDependencies() const -> std::vector<std::string> override {
        return {};
    }

    [[nodiscard]] auto getSourceDependency() const -> std::string override {
        return m_sourceName;
    }

    [[nodiscard]] auto getEntityIdStructure() const -> EntityIdStructure override {
        return EntityIdStructure::Simple;
    }

private:
    std::shared_ptr<LineData> m_lineSource;
    std::string m_sourceName;
    std::shared_ptr<TimeFrame> m_sourceTimeFrame;
};

#endif// LINE_TIMESTAMP_COMPUTER_H
