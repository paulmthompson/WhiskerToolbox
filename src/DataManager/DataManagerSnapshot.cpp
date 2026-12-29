/**
 * @file DataManagerSnapshot.cpp
 * @brief Implementation of DataManager state snapshotting for golden trace tests
 */

#include "DataManagerSnapshot.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "utils/DataTypeIndexBridge.hpp"

#include <cstdint>
#include <cstring>
#include <iomanip>
#include <sstream>

namespace {

// FNV-1a 64-bit hash
constexpr uint64_t fnv_offset_basis = 14695981039346656037ULL;
constexpr uint64_t fnv_prime = 1099511628211ULL;

class FnvHasher {
public:
    void feedBytes(void const * data, std::size_t len) {
        auto const * ptr = static_cast<uint8_t const *>(data);
        for (std::size_t i = 0; i < len; ++i) {
            _hash ^= ptr[i];
            _hash *= fnv_prime;
        }
    }

    void feedFloat(float v) {
        // Normalise negative zero to positive zero for determinism
        if (v == 0.0f) v = 0.0f;
        feedBytes(&v, sizeof(v));
    }

    void feedInt64(int64_t v) { feedBytes(&v, sizeof(v)); }

    void feedUint64(uint64_t v) { feedBytes(&v, sizeof(v)); }

    [[nodiscard]] std::string hexDigest() const {
        std::ostringstream ss;
        ss << std::hex << std::setfill('0') << std::setw(16) << _hash;
        return ss.str();
    }

private:
    uint64_t _hash = fnv_offset_basis;
};

// ---------- Content hash helpers ----------

std::string contentHash(std::shared_ptr<PointData> const & d) {
    FnvHasher h;
    if (!d) return h.hexDigest();
    for (auto const elem: d->elements()) {
        h.feedInt64(elem.time().getValue());
        h.feedFloat(elem.data().x);
        h.feedFloat(elem.data().y);
    }
    return h.hexDigest();
}

std::string contentHash(std::shared_ptr<LineData> const & d) {
    FnvHasher h;
    if (!d) return h.hexDigest();
    for (auto const elem: d->elements()) {
        h.feedInt64(elem.time().getValue());
        for (auto const & pt: elem.data()) {
            h.feedFloat(pt.x);
            h.feedFloat(pt.y);
        }
    }
    return h.hexDigest();
}

std::string contentHash(std::shared_ptr<MaskData> const & d) {
    FnvHasher h;
    if (!d) return h.hexDigest();
    for (auto const elem: d->elements()) {
        h.feedInt64(elem.time().getValue());
        for (auto const & pt: elem.data()) {
            auto x = static_cast<uint32_t>(pt.x);
            auto y = static_cast<uint32_t>(pt.y);
            h.feedBytes(&x, sizeof(x));
            h.feedBytes(&y, sizeof(y));
        }
    }
    return h.hexDigest();
}

std::string contentHash(std::shared_ptr<AnalogTimeSeries> const & d) {
    FnvHasher h;
    if (!d) return h.hexDigest();
    for (auto const & sample: d->view()) {
        h.feedInt64(sample.time().getValue());
        h.feedFloat(sample.value());
    }
    return h.hexDigest();
}

std::string contentHash(std::shared_ptr<RaggedAnalogTimeSeries> const & d) {
    FnvHasher h;
    if (!d) return h.hexDigest();
    for (auto const elem: d->elementsView()) {
        h.feedInt64(elem.time().getValue());
        h.feedFloat(elem.value());
    }
    return h.hexDigest();
}

std::string contentHash(std::shared_ptr<DigitalEventSeries> const & d) {
    FnvHasher h;
    if (!d) return h.hexDigest();
    for (auto const & elem: d->view()) {
        h.feedInt64(elem.time().getValue());
    }
    return h.hexDigest();
}

std::string contentHash(std::shared_ptr<DigitalIntervalSeries> const & d) {
    FnvHasher h;
    if (!d) return h.hexDigest();
    for (auto const & elem: d->view()) {
        h.feedInt64(elem.value().start.getValue());
        h.feedInt64(elem.value().end.getValue());
    }
    return h.hexDigest();
}

std::string contentHash(std::shared_ptr<TensorData> const & d) {
    FnvHasher h;
    if (!d) return h.hexDigest();
    // Hash rows × columns values
    auto rows = d->numRows();
    auto cols = d->numColumns();
    h.feedUint64(rows);
    h.feedUint64(cols);
    // TensorData row-level access is complex; hash the row/column counts
    // as a lightweight fingerprint for now
    return h.hexDigest();
}

}// namespace

DataManagerSnapshot snapshotDataManager(DataManager & dm) {
    DataManagerSnapshot snap;

    auto const keys = dm.getAllKeys();
    for (auto const & key: keys) {
        // Skip the default media key — it's always present and not command-managed
        if (key == "media") continue;

        auto const type = dm.getType(key);
        snap.key_type[key] = convert_data_type_to_string(type);

        auto const var = dm.getDataVariant(key);
        snap.key_entity_count[key] =
                var.has_value() ? Neuralyzer::TypeTraits::variantElementCount(*var).value_or(0U) : 0U;

        switch (type) {
            case DM_DataType::Points:
                snap.key_content_hash[key] = contentHash(dm.getData<PointData>(key));
                break;
            case DM_DataType::Line:
                snap.key_content_hash[key] = contentHash(dm.getData<LineData>(key));
                break;
            case DM_DataType::Mask:
                snap.key_content_hash[key] = contentHash(dm.getData<MaskData>(key));
                break;
            case DM_DataType::Analog:
                snap.key_content_hash[key] = contentHash(dm.getData<AnalogTimeSeries>(key));
                break;
            case DM_DataType::RaggedAnalog:
                snap.key_content_hash[key] = contentHash(dm.getData<RaggedAnalogTimeSeries>(key));
                break;
            case DM_DataType::DigitalEvent:
                snap.key_content_hash[key] = contentHash(dm.getData<DigitalEventSeries>(key));
                break;
            case DM_DataType::DigitalInterval:
                snap.key_content_hash[key] = contentHash(dm.getData<DigitalIntervalSeries>(key));
                break;
            case DM_DataType::Tensor:
                snap.key_content_hash[key] = contentHash(dm.getData<TensorData>(key));
                break;
            default:
                // Media, Time, Unknown — record type but skip content hash
                snap.key_content_hash[key] = "";
                break;
        }
    }

    return snap;
}
