#ifndef LINE_SAMPLING_MULTI_COMPUTER_H
#define LINE_SAMPLING_MULTI_COMPUTER_H

#include "CoreGeometry/line_geometry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Lines/Line_Data.hpp"
#include "utils/TableView/interfaces/IMultiColumnComputer.h"

#include <limits>
#include <memory>
#include <string>
#include <vector>

/**
 * @brief Multi-output computer that samples x and y at equally spaced positions along a line.
 *
 * Source type: LineData
 * Selector type: Timestamp
 * Output type: double
 * 
 * Given a line source and a Timestamp-based ExecutionPlan, divides the [0,1] fractional
 * length into (segments) equal parts, yielding (segments+1) sample positions. For each
 * position, outputs two columns: x and y, in that order, resulting in 2*(segments+1)
 * outputs.
 */
class LineSamplingMultiComputer : public IMultiColumnComputer<double> {
public:
    LineSamplingMultiComputer(std::shared_ptr<LineData> lineSource,
                              std::string sourceName,
                              std::shared_ptr<TimeFrame> sourceTimeFrame,
                              int segments)
        : m_lineSource(std::move(lineSource)),
          m_sourceName(std::move(sourceName)),
          m_sourceTimeFrame(std::move(sourceTimeFrame)),
          m_segments(segments < 1 ? 1 : segments) {}

    [[nodiscard]] std::pair<std::vector<std::vector<double>>, ColumnEntityIds> computeBatch(ExecutionPlan const & plan) const override {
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
        if (m_segments < 0) {
            return {};
        }
        std::size_t const positions = static_cast<std::size_t>(m_segments) + 1;
        if (positions > std::numeric_limits<std::size_t>::max() / 2) {
            return {};
        }
        std::size_t const outputs = positions * 2;// x then y per position

        std::vector<std::vector<double>> results(outputs);
        for (auto & vec: results) {
            vec.resize(rowCount);
        }

        // Precompute fractional positions
        std::vector<float> fractions;
        fractions.reserve(positions);
        for (int i = 0; i <= m_segments; ++i) {
            fractions.push_back(static_cast<float>(i) / static_cast<float>(m_segments));
        }

        // For each row, obtain the representative line and sample
        // Use the plan's timeframe (rows are expressed in this timeframe)
        auto targetTF = plan.getTimeFrame().get();

        std::vector<EntityId> entityIds;
        entityIds.reserve(rowCount);

        for (size_t r = 0; r < rowCount; ++r) {
            TimeFrameIndex const tfIndex = indices[r];
            ClockTicks const ticks = (targetTF != nullptr && targetTF->getTotalFrameCount() > 0)
                                             ? targetTF->getTimeAtIndex(tfIndex)
                                             : ClockTicks{tfIndex.getValue()};

            // Get all entries (Line2D + EntityId pairs) at this time
            auto entity_ids = m_lineSource->getEntityIdsAtTime(ticks);
            auto lines = m_lineSource->getAtTime(ticks);


            if (lines.empty()) {
                // No lines at this timestamp - fill with zeros
                for (std::size_t p = 0; p < positions; ++p) {
                    results[2 * p][r] = 0.0;
                    results[2 * p + 1][r] = 0.0;
                }
                entityIds.push_back(EntityId(0));
                continue;
            }

            // Select the appropriate entry based on entity index
            int const entry_index = entityIdx[r].value_or(0);
            auto const & line = lines[static_cast<size_t>(std::min(entry_index, static_cast<int>(lines.size()) - 1))];

            entityIds.push_back(entity_ids[static_cast<size_t>(std::min(entry_index, static_cast<int>(entity_ids.size()) - 1))]);
            for (std::size_t p = 0; p < positions; ++p) {
                auto optPoint = point_at_fractional_position(line, fractions[p], true);
                if (optPoint.has_value()) {
                    results[2 * p][r] = static_cast<double>(optPoint->x);
                    results[2 * p + 1][r] = static_cast<double>(optPoint->y);
                } else {
                    results[2 * p][r] = 0.0;
                    results[2 * p + 1][r] = 0.0;
                }
            }
        }

        return {results, entityIds};
    }

    [[nodiscard]] auto getOutputNames() const -> std::vector<std::string> override {
        std::vector<std::string> suffixes;
        int const positions = m_segments + 1;
        suffixes.reserve(static_cast<size_t>(positions * 2));
        for (int i = 0; i <= m_segments; ++i) {
            double frac = static_cast<double>(i) / static_cast<double>(m_segments);
            // Fixed width to 3 decimals for readability
            char buf[32];
            std::snprintf(buf, sizeof(buf), "@%.3f", frac);
            suffixes.emplace_back(std::string{".x"} + buf);
            suffixes.emplace_back(std::string{".y"} + buf);
        }
        return suffixes;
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
    int m_segments;
};

#endif// LINE_SAMPLING_MULTI_COMPUTER_H
