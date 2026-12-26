/**
 * @file ResultProcessor.cpp
 * @brief Implementation of result merging for batch inference.
 */

#include "ResultProcessor.hpp"

#include "DeepLearning_Widget/Core/DeepLearningState.hpp"
#include "DeepLearning_Widget/Inference/WriteReservation.hpp"

#include "DataManager/DataManager.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <QTimer>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <exception>
#include <set>

namespace {

/// Resolve an inference frame index on the primary media clock to physical ClockTicks.
/// Prefers the TimeFrame attached to the `"media"` MediaData (when present and non-empty),
/// then `TimeKey("media")`, then the default DataManager clock, and falls back to the raw
/// frame index only when no non-empty TimeFrame is registered.
[[nodiscard]] ClockTicks resolveInferenceFrameToClockTicks(
        DataManager & dm,
        TimeFrameIndex frame) {
    if (auto const media = dm.getData<MediaData>("media")) {
        if (auto const media_tf = media->getTimeFrame();
            media_tf && media_tf->getTotalFrameCount() > 0) {
            return media_tf->getTimeAtIndex(frame);
        }
    }
    if (auto const media_tf = dm.getTime(TimeKey("media"));
        media_tf && media_tf->getTotalFrameCount() > 0) {
        return media_tf->getTimeAtIndex(frame);
    }
    if (auto const default_tf = dm.getTime();
        default_tf && default_tf->getTotalFrameCount() > 0) {
        return default_tf->getTimeAtIndex(frame);
    }
    return ClockTicks{frame.getValue()};
}

}// namespace

// ════════════════════════════════════════════════════════════════════════════
// ResultProcessor::Impl
// ════════════════════════════════════════════════════════════════════════════

struct ResultProcessor::Impl {
    std::shared_ptr<DataManager> _dm;
    std::shared_ptr<DeepLearningState> _state;
    std::shared_ptr<WriteReservation> _write_reservation;
    QTimer * _merge_timer = nullptr;
    ImageSize _source_image_size{.width = -1, .height = -1};

    std::set<std::string> _pending_notify_keys;
    std::map<std::string, std::vector<std::pair<int, std::vector<float>>>>
            _pending_feature_rows;
};

// ════════════════════════════════════════════════════════════════════════════
// ResultProcessor
// ════════════════════════════════════════════════════════════════════════════

ResultProcessor::ResultProcessor(std::shared_ptr<DataManager> dm,
                                 std::shared_ptr<DeepLearningState> state,
                                 QObject * parent)
    : QObject(parent),
      _impl(std::make_unique<Impl>()) {
    _impl->_dm = std::move(dm);
    _impl->_state = std::move(state);
}

ResultProcessor::~ResultProcessor() {
    try {
        stopMergeTimer();
    } catch (std::exception const & e) {
        spdlog::error("ResultProcessor::~ResultProcessor: {}", e.what());
    } catch (...) {
        spdlog::error("ResultProcessor::~ResultProcessor: unknown exception");
    }
}

void ResultProcessor::acceptResults(std::vector<FrameResult> results,
                                    NotifyObservers const notify) {
    std::set<std::string> affected_keys;

    for (auto & fr: results) {
        auto const ticks = resolveInferenceFrameToClockTicks(
                *_impl->_dm, TimeFrameIndex(fr.frame_index));
        std::visit(
                [&](auto && decoded) {
                    using T = std::decay_t<decltype(decoded)>;
                    if constexpr (std::is_same_v<T, Mask2D>) {
                        auto mask_data =
                                _impl->_dm->getData<MaskData>(fr.data_key);
                        if (!mask_data) {
                            _impl->_dm->setData<MaskData>(fr.data_key,
                                                          TimeKey("media"));
                            mask_data =
                                    _impl->_dm->getData<MaskData>(fr.data_key);
                        }
                        if (mask_data) {
                            if (!mask_data->getImageSize().isDefined() &&
                                _impl->_source_image_size.isDefined()) {
                                mask_data->setImageSize(_impl->_source_image_size);
                            }
                            mask_data->addAtTime(
                                    ticks,
                                    std::forward<decltype(decoded)>(decoded),
                                    NotifyObservers::No);
                            affected_keys.insert(fr.data_key);
                        }
                    } else if constexpr (std::is_same_v<T, Point2D<float>>) {
                        auto point_data =
                                _impl->_dm->getData<PointData>(fr.data_key);
                        if (!point_data) {
                            _impl->_dm->setData<PointData>(fr.data_key,
                                                           TimeKey("media"));
                            point_data =
                                    _impl->_dm->getData<PointData>(fr.data_key);
                        }
                        if (point_data) {
                            point_data->addAtTime(
                                    ticks,
                                    std::forward<decltype(decoded)>(decoded),
                                    NotifyObservers::No);
                            affected_keys.insert(fr.data_key);
                        }
                    } else if constexpr (std::is_same_v<T, Line2D>) {
                        auto line_data =
                                _impl->_dm->getData<LineData>(fr.data_key);
                        if (!line_data) {
                            _impl->_dm->setData<LineData>(fr.data_key,
                                                          TimeKey("media"));
                            line_data =
                                    _impl->_dm->getData<LineData>(fr.data_key);
                        }
                        if (line_data) {
                            line_data->addAtTime(
                                    ticks,
                                    std::forward<decltype(decoded)>(decoded),
                                    NotifyObservers::No);
                            affected_keys.insert(fr.data_key);
                        }
                    } else if constexpr (std::is_same_v<T, std::vector<float>>) {
                        _impl->_pending_feature_rows[fr.data_key].emplace_back(
                                fr.frame_index,
                                std::forward<decltype(decoded)>(decoded));
                    }
                },
                fr.data);
    }

    if (!affected_keys.empty()) {
        _impl->_pending_notify_keys.insert(
                affected_keys.begin(), affected_keys.end());
    }

    if (notify == NotifyObservers::Yes) {
        flushPendingNotifications();
    }

    if (!affected_keys.empty()) {
        emit resultsWritten(static_cast<int>(affected_keys.size()));
    }
}

void ResultProcessor::flushPendingNotifications() {
    if (_impl->_pending_notify_keys.empty() || !_impl->_dm) {
        return;
    }

    std::set<std::string> keys_to_notify;
    keys_to_notify.swap(_impl->_pending_notify_keys);

    for (auto const & key: keys_to_notify) {
        if (auto d = _impl->_dm->getData<MaskData>(key)) d->notifyObservers();
        if (auto d = _impl->_dm->getData<PointData>(key)) d->notifyObservers();
        if (auto d = _impl->_dm->getData<LineData>(key)) d->notifyObservers();
    }
}

void ResultProcessor::flushFeatureVectors() {
    for (auto & [key, rows]: _impl->_pending_feature_rows) {
        if (rows.empty()) continue;
        std::ranges::sort(rows,
                          [](auto const & a, auto const & b) { return a.first < b.first; });

        // Get or create the TensorData for this key
        auto tensor = _impl->_dm->getData<TensorData>(key);
        if (!tensor) {
            _impl->_dm->setData<TensorData>(key, TimeKey("media"));
            tensor = _impl->_dm->getData<TensorData>(key);
        }
        if (tensor) {
            auto time_frame = _impl->_dm->getTime();
            tensor->upsertRows(rows, std::move(time_frame));
        }
    }
    _impl->_pending_feature_rows.clear();
}

void ResultProcessor::clear() {
    _impl->_pending_feature_rows.clear();
    _impl->_pending_notify_keys.clear();
    _impl->_source_image_size = {.width = -1, .height = -1};
}

void ResultProcessor::setSourceImageSize(ImageSize source_image_size) {
    _impl->_source_image_size = source_image_size;
}

void ResultProcessor::setReservation(
        std::shared_ptr<WriteReservation> reservation) {
    _impl->_write_reservation = std::move(reservation);
}

void ResultProcessor::startMergeTimer() {
    if (_impl->_merge_timer) return;

    _impl->_merge_timer = new QTimer(this);
    connect(_impl->_merge_timer, &QTimer::timeout, this, [this]() {
        if (!_impl->_write_reservation) return;

        auto pending = _impl->_write_reservation->drain();
        if (pending.empty()) return;

        // Write geometry progressively to bound WriteReservation memory, but
        // defer data-object notifyObservers() until stopMergeTimer() so views
        // (e.g., Media_Window) do not redraw on every 200 ms tick.
        acceptResults(std::move(pending), NotifyObservers::No);
    });
    _impl->_merge_timer->start(200);
}

void ResultProcessor::stopMergeTimer() {
    if (_impl->_merge_timer) {
        _impl->_merge_timer->stop();
        _impl->_merge_timer->deleteLater();
        _impl->_merge_timer = nullptr;
    }

    if (_impl->_write_reservation) {
        auto pending = _impl->_write_reservation->drain();
        if (!pending.empty()) {
            acceptResults(std::move(pending), NotifyObservers::No);
        }
        _impl->_write_reservation.reset();
    }

    flushPendingNotifications();
}
