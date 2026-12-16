#include "Serialization.hpp"
#include "linedata/line_data.capnp.h"

// Include the actual LineData implementation
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/points.hpp"
#include "Lines/Line_Data.hpp"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace IO::CapnProto {

kj::Array<capnp::word> serializeLineData(LineData const * lineData) {
    capnp::MallocMessageBuilder message;
    LineDataProto::Builder lineDataProto = message.initRoot<LineDataProto>();

    // Build a time-grouped map from flattened data for serialization
    std::map<TimeFrameIndex, std::vector<Line2D const *>> time_to_lines;
    for (auto [time, entity_id, line_ref]: lineData->flattened_data()) {
        (void) entity_id;// Not serialized currently
        // line_ref is std::reference_wrapper<Line2D const>, use addressof after conversion
        time_to_lines[time].push_back(&static_cast<Line2D const &>(line_ref));
    }

    assert(time_to_lines.size() <= std::numeric_limits<unsigned int>::max());
    auto timeLinesList = lineDataProto.initTimeLines(static_cast<unsigned int>(time_to_lines.size()));

    unsigned int i = 0;
    for (auto const & [time, lines]: time_to_lines) {
        auto timeLine = timeLinesList[i];
        assert(time.getValue() >= std::numeric_limits<int32_t>::min() &&
               time.getValue() <= std::numeric_limits<int32_t>::max());
        timeLine.setTime(static_cast<int32_t>(time.getValue()));

        assert(lines.size() <= std::numeric_limits<unsigned int>::max());
        auto const num_lines = static_cast<unsigned int>(lines.size());
        auto linesList = timeLine.initLines(num_lines);

        for (unsigned int j = 0; j < num_lines; j++) {
            auto lineBuilder = linesList[j];
            auto const & line = *lines[j];
            assert(line.size() <= std::numeric_limits<unsigned int>::max());
            auto const num_points = static_cast<unsigned int>(line.size());
            auto pointsList = lineBuilder.initPoints(num_points);

            for (unsigned int k = 0; k < num_points; k++) {
                auto pointBuilder = pointsList[k];
                pointBuilder.setX(line[k].x);
                pointBuilder.setY(line[k].y);
            }
        }

        i++;
    }

    ImageSize const imgSize = lineData->getImageSize();
    if (imgSize.width > 0 && imgSize.height > 0) {
        lineDataProto.setImageWidth(static_cast<uint32_t>(imgSize.width));
        lineDataProto.setImageHeight(static_cast<uint32_t>(imgSize.height));
    }

    kj::Array<capnp::word> words = capnp::messageToFlatArray(message);
    return words;
}

std::shared_ptr<LineData> deserializeLineData(
        kj::ArrayPtr<capnp::word const> messageData,
        capnp::ReaderOptions const & options) {
    capnp::FlatArrayMessageReader message(messageData, options);
    LineDataProto::Reader lineDataProto = message.getRoot<LineDataProto>();

    std::map<TimeFrameIndex, std::vector<Line2D>> dataMap;
    for (auto timeLine: lineDataProto.getTimeLines()) {
        TimeFrameIndex const time = TimeFrameIndex(timeLine.getTime());
        std::vector<Line2D> lines;

        for (auto line: timeLine.getLines()) {
            Line2D currentLine;

            for (auto point: line.getPoints()) {
                currentLine.push_back(Point2D<float>{point.getX(), point.getY()});
            }

            lines.push_back(std::move(currentLine));
        }

        dataMap[time] = std::move(lines);
    }

    auto lineData = std::make_shared<LineData>(dataMap);

    uint32_t const width = lineDataProto.getImageWidth();
    uint32_t const height = lineDataProto.getImageHeight();
    if (width > 0 && height > 0) {
        lineData->setImageSize(ImageSize{static_cast<int>(width), static_cast<int>(height)});
    }

    return lineData;
}

}// namespace IO::CapnProto
