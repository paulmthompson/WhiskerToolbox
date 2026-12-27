#include "DataManager/DataManager.hpp"
#include "Media/Media_Data.hpp"
#include "TimeScrollBar.hpp"

int TimeScrollBar::_getSnapFrame(int current_frame) {
    auto media = _data_manager->getData<MediaData>("media");
    if (media) {
        return media->findNearestSnapFrame(current_frame);
    }
    return current_frame;
}
