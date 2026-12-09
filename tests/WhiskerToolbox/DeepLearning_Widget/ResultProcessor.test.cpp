/**
 * @file ResultProcessor.test.cpp
 * @brief Unit tests for ResultProcessor deferred observer notifications during batch merge.
 */

#include <catch2/catch_test_macros.hpp>

#include "DeepLearning_Widget/Core/DeepLearningState.hpp"
#include "DeepLearning_Widget/Inference/BatchInferenceResult.hpp"
#include "DeepLearning_Widget/Inference/ResultProcessor.hpp"
#include "DeepLearning_Widget/Inference/WriteReservation.hpp"

#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager/DataManager.hpp"
#include "Masks/Mask_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <QTest>

#include <cstdint>
#include <memory>
#include <vector>

namespace {

std::shared_ptr<DataManager> makeTestDm(int num_frames) {
    auto dm = std::make_shared<DataManager>();
    std::vector<int> times(static_cast<size_t>(num_frames));
    for (int i = 0; i < num_frames; ++i) {
        times[static_cast<size_t>(i)] = i;
    }
    dm->setTime(TimeKey("media"), std::make_shared<TimeFrame>(times));
    return dm;
}

}// namespace

TEST_CASE("ResultProcessor defers MaskData observer notifications during 200ms merge ticks until stopMergeTimer",
          "[dl_widget][result_processor]") {
    auto dm = makeTestDm(10);
    dm->setData<MaskData>("test", TimeKey("media"));
    auto mask_data = dm->getData<MaskData>("test");
    REQUIRE(mask_data != nullptr);

    int observer_fires = 0;
    auto const cb_id = mask_data->addObserver([&observer_fires]() {
        ++observer_fires;
    });

    auto state = std::make_shared<DeepLearningState>();
    ResultProcessor processor(dm, state);
    auto reservation = std::make_shared<WriteReservation>();

    processor.clear();
    processor.setSourceImageSize(ImageSize{.width = 64, .height = 64});
    processor.setReservation(reservation);
    processor.startMergeTimer();

    // Push frame 1 and frame 2 results and let the 200ms merge timer drain them.
    Mask2D const m1({Point2D<uint32_t>{2, 3}});
    Mask2D const m2({Point2D<uint32_t>{4, 5}});
    reservation->push({FrameResult{.frame_index = 1, .data = m1, .data_key = "test"}, FrameResult{.frame_index = 2, .data = m2, .data_key = "test"}});

    QTest::qWait(260);

    // Data MUST already be drained into MaskData, while observer notifications remain 0!
    CHECK_FALSE(reservation->hasPending());
    CHECK_FALSE(mask_data->getAtTime(TimeFrameIndex(1)).empty());
    CHECK_FALSE(mask_data->getAtTime(TimeFrameIndex(2)).empty());
    CHECK(observer_fires == 0);

    // Even when no further frames remain in WriteReservation at batch completion,
    // stopMergeTimer() MUST fire notifyObservers() exactly once for the modified key.
    processor.stopMergeTimer();
    CHECK(observer_fires == 1);

    // A second stopMergeTimer() call is a no-op.
    processor.stopMergeTimer();
    CHECK(observer_fires == 1);

    mask_data->removeObserver(cb_id);
}

TEST_CASE("ResultProcessor default acceptResults notifies immediately",
          "[dl_widget][result_processor]") {
    auto dm = makeTestDm(5);
    dm->setData<MaskData>("test", TimeKey("media"));
    auto mask_data = dm->getData<MaskData>("test");
    REQUIRE(mask_data != nullptr);

    int observer_fires = 0;
    auto const cb_id = mask_data->addObserver([&observer_fires]() {
        ++observer_fires;
    });

    auto state = std::make_shared<DeepLearningState>();
    ResultProcessor processor(dm, state);
    processor.acceptResults({FrameResult{.frame_index = 0, .data = Mask2D({Point2D<uint32_t>{1, 1}}), .data_key = "test"}});

    CHECK(observer_fires == 1);
    mask_data->removeObserver(cb_id);
}
