#include "SlotAssembler.hpp"

#include "DeepLearning/bindings/BindingParamSchemas.hpp"
#include "DeepLearning_Widget/Inference/BatchInferenceResult.hpp"

#include "DataManager/DataManager.hpp"
#include "DeepLearning/bindings/DeepLearningBindingData.hpp"
#include "DeepLearning/channel_decoding/ChannelDecoder.hpp"
#include "DeepLearning/channel_decoding/DecoderDispatch.hpp"
#include "DeepLearning/channel_decoding/DecoderFactory.hpp"
#include "DeepLearning/channel_encoding/ChannelEncoder.hpp"
#include "DeepLearning/channel_encoding/EncoderDispatch.hpp"
#include "DeepLearning/channel_encoding/EncoderFactory.hpp"
#include "DeepLearning/device/DeviceManager.hpp"
#include "DeepLearning/models_v2/ModelBase.hpp"
#include "DeepLearning/models_v2/TensorDTypeUtils.hpp"
#include "DeepLearning/models_v2/TensorSlotDescriptor.hpp"
#include "DeepLearning/models_v2/neurosam/NeuroSAMModel.hpp"
#include "DeepLearning/post_encoder/PostEncoderModule.hpp"
#include "DeepLearning/post_encoder/PostEncoderModuleRegistry.hpp"
#include "DeepLearning/post_encoder/PostEncoderOutputTransform.hpp"
#include "DeepLearning/post_encoder/SpatialPointExtractModule.hpp"
#include "DeepLearning/registry/ModelRegistry.hpp"
#include "DeepLearning/storage/DataBank.hpp"
#include "DeepLearning/storage/DataBankEncode.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <spdlog/spdlog.h>

#include <ATen/core/Tensor.h>// at::Tensor
#pragma push_macro("slots")
#undef slots
#include <ATen/ops/zeros.h>// at::zeros
#pragma pop_macro("slots")
#include <c10/core/Device.h>  // Device, kCPU, kCUDA
#include <c10/core/GradMode.h>// c10::NoGradGuard

#include <algorithm>
#include <atomic>
#include <cassert>
#include <filesystem>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>

// ════════════════════════════════════════════════════════════════════════════
// PIMPL
// ════════════════════════════════════════════════════════════════════════════

struct SlotAssembler::Impl {
    std::unique_ptr<dl::ModelBase> model;
    std::string model_id;
    std::unique_ptr<dl::PostEncoderModule> post_encoder_module;

    /// Cached tensors for recurrent (feedback) inputs.
    /// Key: "recurrent:input_slot_name" (from recurrentCacheKey()).
    /// Stores the output tensor from the previous frame that will be
    /// injected into the input slot on the next frame.
    std::unordered_map<std::string, at::Tensor> recurrent_cache;

    /// Named library of geometry sources and channel-encoded tensors.
    std::unique_ptr<dl::DataBank> data_bank;
};

// ════════════════════════════════════════════════════════════════════════════
// Anonymous helpers
// ════════════════════════════════════════════════════════════════════════════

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

[[nodiscard]] std::vector<dl::TensorSlotDescriptor>
effectiveOutputSlotsFor(
        dl::ModelBase const * model,
        dl::PostEncoderModule const * post_encoder) {
    if (!model) {
        return {};
    }
    return dl::effectiveOutputSlots(model->outputSlots(), post_encoder);
}

[[nodiscard]] std::unordered_map<std::string, at::Tensor>
runModelAndPostEncoder(
        dl::ModelBase & model,
        dl::PostEncoderModule const * post_encoder,
        std::unordered_map<std::string, at::Tensor> const & inputs) {
    auto outputs = model.forward(inputs);
    return dl::applyPostEncoderToFirstOutputSlot(
            std::move(outputs),
            model.outputSlots(),
            post_encoder);
}

[[nodiscard]] bool requiresSingleFrameBatch(
        dl::PostEncoderModule const * post_encoder) {
    if (!post_encoder) {
        return false;
    }
    return dynamic_cast<dl::SpatialPointExtractModule const *>(post_encoder) !=
           nullptr;
}

dl::TensorSlotDescriptor const *
findSlot(std::vector<dl::TensorSlotDescriptor> const & slot_vec,
         std::string const & name) {
    for (auto const & s: slot_vec) {
        if (s.name == name) return &s;
    }
    return nullptr;
}

/// Get the sequence length from a slot's shape.
///
/// @pre slot.hasSequenceDim() must be true; without it, slot.sequence_dim is
///      negative and the cast to std::size_t wraps to a huge index, causing
///      out-of-bounds access on slot.shape
///      (enforcement: assert) [CRITICAL]
int64_t sequenceLength(dl::TensorSlotDescriptor const & slot) {
    assert(slot.hasSequenceDim() && "sequenceLength: slot must have a sequence dim");
    return slot.shape[static_cast<std::size_t>(slot.sequence_dim)];
}

dl::EncoderContext makeDynamicSlotEncoderContext(
        dl::TensorSlotDescriptor const & slot,
        int batch_index) {

    dl::EncoderContext ctx;
    ctx.target_channel = 0;
    ctx.batch_index = batch_index;

    if (slot.shape.size() >= 2) {
        ctx.height = static_cast<int>(slot.shape[slot.shape.size() - 2]);
        ctx.width = static_cast<int>(slot.shape[slot.shape.size() - 1]);
    } else if (slot.shape.size() == 1) {
        ctx.height = 1;
        ctx.width = static_cast<int>(slot.shape[0]);
    }

    return ctx;
}

/// Expand a batch-1 tensor along dimension 0 when batch_size > 1.
[[nodiscard]] at::Tensor expandLeadingBatchDim(
        at::Tensor tensor, int batch_size) {
    if (batch_size > 1 && tensor.size(0) == 1) {
        std::vector<int64_t> expand_sizes(
                static_cast<std::size_t>(tensor.dim()), -1);
        expand_sizes[0] = batch_size;
        return tensor.expand(expand_sizes);
    }
    return tensor;
}

/// Fetch raw encoding source from DataManager without writing a tensor.
[[nodiscard]] std::optional<dl::EncodingSourceVariant> fetchEncodingSource(
        DataManager & dm,
        SlotBindingData const & binding,
        int frame,
        MediaOverrides const * media_overrides = nullptr) {

    return binding.encoder.visit(
            [&](auto const & params) -> std::optional<dl::EncodingSourceVariant> {
                using ParamsT = std::decay_t<decltype(params)>;

                if constexpr (std::is_same_v<ParamsT, dl::ImageEncoderParams>) {
                    std::shared_ptr<MediaData> media;
                    if (media_overrides) {
                        auto ov_it = media_overrides->find(binding.data_key);
                        if (ov_it != media_overrides->end()) {
                            media = ov_it->second;
                        }
                    }
                    if (!media) {
                        media = dm.getData<MediaData>(binding.data_key);
                    }
                    if (!media) {
                        spdlog::error(
                                "SlotAssembler: MediaData not found for key '{}'",
                                binding.data_key);
                        return std::nullopt;
                    }
                    media->LoadFrame(frame);

                    int const channels =
                            (media->getFormat() == MediaData::DisplayFormat::Color)
                                    ? 3
                                    : 1;

                    dl::ImageEncodingSource source;
                    source.size = media->getImageSize();
                    source.channels = channels;
                    if (params.use_media_processing_chain) {
                        if (media->is8Bit()) {
                            source.is_8bit = true;
                            source.data_u8 = media->getProcessedData8(frame);
                        } else {
                            source.is_8bit = false;
                            source.data_f32 = media->getProcessedData32(frame);
                        }
                    } else if (media->is8Bit()) {
                        source.is_8bit = true;
                        source.data_u8 = media->getRawData8(frame);
                    } else {
                        source.is_8bit = false;
                        source.data_f32 = media->getRawData32(frame);
                    }
                    return source;

                } else if constexpr (std::is_same_v<ParamsT,
                                                    dl::Point2DEncoderParams>) {
                    auto point_data = dm.getData<PointData>(binding.data_key);
                    if (!point_data) {
                        return std::nullopt;
                    }

                    auto const ticks = resolveInferenceFrameToClockTicks(
                            dm, TimeFrameIndex(frame));
                    auto points_at_frame = point_data->getAtTime(ticks);
                    std::vector<Point2D<float>> points_vec;
                    points_vec.reserve(
                            static_cast<std::size_t>(points_at_frame.size()));
                    for (auto const & pt: points_at_frame) {
                        points_vec.push_back(pt);
                    }
                    return points_vec;

                } else if constexpr (std::is_same_v<ParamsT,
                                                    dl::Mask2DEncoderParams>) {
                    auto mask_data = dm.getData<MaskData>(binding.data_key);
                    if (!mask_data) {
                        return std::nullopt;
                    }

                    auto const ticks = resolveInferenceFrameToClockTicks(
                            dm, TimeFrameIndex(frame));
                    auto masks_at_frame = mask_data->getAtTime(ticks);
                    Mask2D mask_to_encode;
                    for (auto const & m: masks_at_frame) {
                        mask_to_encode = m;
                        break;
                    }
                    return mask_to_encode;

                } else if constexpr (std::is_same_v<ParamsT,
                                                    dl::Line2DEncoderParams>) {
                    auto line_data = dm.getData<LineData>(binding.data_key);
                    if (!line_data) {
                        return std::nullopt;
                    }

                    auto const ticks = resolveInferenceFrameToClockTicks(
                            dm, TimeFrameIndex(frame));
                    auto lines_at_frame = line_data->getAtTime(ticks);
                    Line2D line_to_encode;
                    for (auto const & l: lines_at_frame) {
                        line_to_encode = l;
                        break;
                    }
                    return line_to_encode;
                } else {
                    return std::nullopt;
                }
            });
}

/// Find a static memory frame matching slot name and memory index.
[[nodiscard]] dl::MemoryFrameBinding const * findStaticMemoryFrame(
        std::vector<dl::MemoryFrameBinding> const & memory_frames,
        std::string const & slot_name,
        int memory_index) {
    for (auto const & frame: memory_frames) {
        if (frame.slot_name == slot_name &&
            frame.memory_index == memory_index &&
            dl::isStaticFrame(frame)) {
            return &frame;
        }
    }
    return nullptr;
}

/// Resolve a pre-encoded tensor from the DataBank.
[[nodiscard]] std::optional<at::Tensor> getBankCachedTensor(
        dl::MemoryFrameBinding const & entry,
        dl::DataBank const & data_bank,
        int batch_size) {

    auto const bank_id = dl::resolvedBankEntryId(entry);
    if (bank_id.empty()) {
        return std::nullopt;
    }

    auto const cached = data_bank.getEncoded(bank_id);
    if (!cached) {
        spdlog::error(
                "SlotAssembler: bank entry '{}' has no encoded tensor for slot '{}'",
                bank_id,
                entry.slot_name);
        return std::nullopt;
    }

    return expandLeadingBatchDim(*cached, batch_size);
}

void encodeDynamicSlot(
        DataManager & dm,
        SlotBindingData const & binding,
        dl::TensorSlotDescriptor const & slot,
        at::Tensor & tensor,
        int frame,
        int batch_index,
        ImageSize const & source_image_size,
        MediaOverrides const * media_overrides);

/// Encode a static entry into a single-batch temp tensor (DataManager or DataBank source).
[[nodiscard]] bool encodeStaticEntryToTensor(
        DataManager & dm,
        dl::MemoryFrameBinding const & entry,
        dl::TensorSlotDescriptor const & encode_slot,
        dl::DataBank const & data_bank,
        at::Tensor & temp,
        int frame,
        ImageSize source_image_size,
        MediaOverrides const * media_overrides = nullptr) {

    if (dl::staticSourceType(entry) == StaticInputSource::DataBank) {
        auto const bank_id = dl::resolvedBankEntryId(entry);
        auto const source = data_bank.getSource(bank_id);
        if (!source) {
            spdlog::error(
                    "SlotAssembler: bank entry '{}' has no source for slot '{}'",
                    bank_id,
                    entry.slot_name);
            return false;
        }

        auto const encoder_params =
                dl::encoderParamsFromFactoryName(encode_slot.recommended_encoder);
        if (!encoder_params) {
            spdlog::error(
                    "SlotAssembler: unknown encoder '{}' for slot '{}'",
                    encode_slot.recommended_encoder,
                    entry.slot_name);
            return false;
        }

        ImageSize encode_image_size = source_image_size;
        if (auto const bank_entry = data_bank.get(bank_id)) {
            encode_image_size = bank_entry->metadata.source_image_size;
        }

        auto encoded = dl::encodeSourceToTensor(
                *source, encode_slot, *encoder_params, encode_image_size);
        if (!encoded) {
            spdlog::error(
                    "SlotAssembler: failed to encode bank entry '{}' for slot '{}'",
                    bank_id,
                    entry.slot_name);
            return false;
        }
        at::Tensor const write_target =
                temp.dim() > 0 && temp.size(0) > 1 ? temp.narrow(0, 0, 1) : temp;
        write_target.copy_(*encoded);
        return true;
    }

    if (dl::staticDataKey(entry).empty()) {
        return false;
    }

    SlotBindingData temp_binding;
    temp_binding.slot_name = encode_slot.name;
    temp_binding.data_key = dl::staticDataKey(entry);
    dl::assignEncoderFromFactoryName(
            temp_binding.encoder, encode_slot.recommended_encoder);
    encodeDynamicSlot(
            dm, temp_binding, encode_slot, temp, frame, 0,
            source_image_size, media_overrides);
    return true;
}

/// Encode a dynamic (per-frame) input slot into the tensor.
///
/// @param dm DataManager to fetch data from
/// @param binding Slot binding configuration
/// @param slot Tensor slot descriptor
/// @param tensor Output tensor to write to
/// @param frame Frame number to encode
/// @param batch_index Batch index in the tensor
/// @param source_image_size Original image dimensions (for coordinate scaling of masks/points/lines)
/// @param media_overrides Optional map of data_key -> cloned MediaData for
///        thread-safe frame reading (nullptr = use DataManager only)
///
/// @pre frame >= 0; for ImageEncoder, negative frames are passed directly to
///      MediaData::LoadFrame() whose behavior is implementation-defined and
///      potentially unsafe; for other encoders a negative TimeFrameIndex
///      returns empty data silently; all callers enforce via computeEncodingFrame()
///      clamping (enforcement: none) [IMPORTANT]
/// @pre batch_index >= 0; it is used inside encoder implementations to index
///      the batch dimension of tensor, causing out-of-bounds tensor access if
///      negative; all callers pass a loop variable b >= 0 or hardcoded 0
///      (enforcement: none) [CRITICAL]
void encodeDynamicSlot(
        DataManager & dm,
        SlotBindingData const & binding,
        dl::TensorSlotDescriptor const & slot,
        at::Tensor & tensor,
        int frame,
        int batch_index,
        ImageSize const & source_image_size,
        MediaOverrides const * media_overrides = nullptr) {

    auto const source = fetchEncodingSource(
            dm, binding, frame, media_overrides);
    if (!source) {
        return;
    }

    auto const ctx = makeDynamicSlotEncoderContext(slot, batch_index);
    binding.encoder.visit([&](auto const & params) {
        dl::encodeToTensor(*source, tensor, ctx, source_image_size, params);
    });
}

/// Build the full input tensor map for a model forward pass.
///
/// @pre current_frame >= 0; negative values are silently clamped to 0 by
///      every internal computeEncodingFrame() call, producing incorrect
///      temporal alignment (enforcement: none) [IMPORTANT]
/// @pre batch_size >= 1; batch_size=0 produces empty tensors that cause a
///      downstream error in model forward(); batch_size<0 throws from
///      LibTorch when creating tensors with a negative leading dimension;
///      all callers clamp to >= 1 before calling (enforcement: none) [IMPORTANT]
std::unordered_map<std::string, at::Tensor>
assembleInputs(
        DataManager & dm,
        dl::ModelBase const & model,
        std::vector<SlotBindingData> const & input_bindings,
        std::vector<dl::MemoryFrameBinding> const & memory_frames,
        dl::DataBank const & data_bank,
        int current_frame,
        int batch_size,
        MediaOverrides const * media_overrides = nullptr) {

    std::unordered_map<std::string, at::Tensor> result;
    auto const input_slot_vec = model.inputSlots();

    // ── Detect source image size from ImageEncoder binding ──
    // Masks, points, and lines are stored in original image coordinates,
    // so we need to know the original image dimensions for proper scaling.
    ImageSize source_image_size{.width = 0, .height = 0};
    for (auto const & binding: input_bindings) {
        if (dl::isImageEncoder(binding.encoder) && !binding.data_key.empty()) {
            // Check overrides first
            std::shared_ptr<MediaData> media;
            if (media_overrides) {
                auto ov_it = media_overrides->find(binding.data_key);
                if (ov_it != media_overrides->end()) media = ov_it->second;
            }
            if (!media) media = dm.getData<MediaData>(binding.data_key);
            if (media) {
                source_image_size = media->getImageSize();
                break;
            }
        }
    }

    // ── Determine max valid frame for clamping ──
    int max_frame = std::numeric_limits<int>::max();
    for (auto const & binding: input_bindings) {
        if (dl::isImageEncoder(binding.encoder) && !binding.data_key.empty()) {
            std::shared_ptr<MediaData> media;
            if (media_overrides) {
                auto ov_it = media_overrides->find(binding.data_key);
                if (ov_it != media_overrides->end()) media = ov_it->second;
            }
            if (!media) media = dm.getData<MediaData>(binding.data_key);
            if (media) {
                int const total = media->getTotalFrameCount();
                if (total > 0) {
                    max_frame = total - 1;
                }
                break;
            }
        }
    }

    // ── Dynamic (per-frame) inputs ──
    for (auto const & binding: input_bindings) {
        auto const * slot = findSlot(input_slot_vec, binding.slot_name);
        if (!slot || binding.data_key.empty()) continue;

        std::vector<int64_t> tensor_shape;
        tensor_shape.push_back(batch_size);
        tensor_shape.insert(tensor_shape.end(),
                            slot->shape.begin(), slot->shape.end());

        // Use dtype from slot descriptor (model specifies expected dtype)
        auto tensor = at::zeros(tensor_shape, toTorchDType(slot->dtype));
        for (int b = 0; b < batch_size; ++b) {
            int const frame = computeEncodingFrame(
                    current_frame, b, binding.time_offset, max_frame);
            encodeDynamicSlot(dm, binding, *slot, tensor,
                              frame, b, source_image_size,
                              media_overrides);
        }
        result[binding.slot_name] = std::move(tensor);
    }

    // ── Static (memory) inputs ──
    std::unordered_map<std::string, std::vector<dl::MemoryFrameBinding const *>> grouped;
    for (auto const & frame: memory_frames) {
        grouped[frame.slot_name].push_back(&frame);
    }

    // Process all static/memory input slots (including boolean masks)
    for (auto const & slot: input_slot_vec) {
        if (!slot.is_static) continue;// skip dynamic inputs

        auto const & entries = grouped[slot.name];// may be empty

        if (slot.is_boolean_mask) {
            // Boolean mask: always create, even if no entries
            std::vector<int64_t> shape = {batch_size};
            for (auto d: slot.shape) shape.push_back(d);
            auto tensor = at::zeros(shape, toTorchDType(slot.dtype));

            // Determine which dimension the memory_index indexes into.
            // For boolean masks with sequence_dim, use sequence_dim + 1
            // (accounting for the batch dim). Otherwise, use dim 1 (first
            // shape dimension).
            int const flag_dim = slot.hasSequenceDim()
                                         ? slot.sequence_dim + 1
                                         : 1;
            int64_t const flag_extent = slot.shape[slot.hasSequenceDim()
                                                           ? static_cast<std::size_t>(slot.sequence_dim)
                                                           : 0];

            for (auto const * entry: entries) {
                if (entry->active &&
                    entry->memory_index < static_cast<int>(flag_extent)) {
                    // Set the flag for all batch elements
                    for (int b = 0; b < batch_size; ++b) {
                        tensor[b].select(flag_dim - 1, entry->memory_index) = 1.0f;
                    }
                }
            }
            result[slot.name] = std::move(tensor);
        } else if (!entries.empty()) {
            // Memory frame slots: pull from DataBank or DataManager at time offsets
            // Only create if user has configured at least one entry
            if (slot.hasSequenceDim()) {
                std::vector<int64_t> tensor_shape = {batch_size};
                tensor_shape.insert(tensor_shape.end(),
                                    slot.shape.begin(), slot.shape.end());
                auto tensor = at::zeros(tensor_shape, toTorchDType(slot.dtype));

                // ── Sequence slot: place each entry at its memory_index ──
                // along the sequence axis. The full tensor dimension
                // for the sequence is sequence_dim + 1 (batch is dim 0).
                int const full_seq_dim = slot.sequence_dim + 1;
                auto const seq_len = sequenceLength(slot);
                auto const elem_shape = perElementShape(slot);

                // Build a temporary descriptor with per-element shape for encoding
                dl::TensorSlotDescriptor elem_slot = slot;
                elem_slot.shape = elem_shape;
                elem_slot.sequence_dim = -1;

                // Track which positions have been filled for gap warnings
                int filled_count = 0;

                for (auto const * entry: entries) {
                    if (dl::isRecurrentFrame(*entry) &&
                        dl::hasActiveRecurrentBinding(*entry)) {
                        ++filled_count;
                        continue;
                    }
                    if (!dl::hasActiveStaticSource(*entry)) {
                        continue;
                    }
                    if (entry->memory_index >= static_cast<int>(seq_len)) {
                        std::cerr << "SlotAssembler: memory_index "
                                  << entry->memory_index
                                  << " exceeds sequence length "
                                  << seq_len << " for slot '"
                                  << slot.name << "'\n";
                        continue;
                    }

                    auto target_slice = tensor.select(full_seq_dim, entry->memory_index);

                    if (dl::staticSourceType(*entry) == StaticInputSource::DataBank) {
                        if (auto cached = getBankCachedTensor(
                                    *entry, data_bank, batch_size)) {
                            target_slice.copy_(*cached);
                            ++filled_count;
                            continue;
                        }
                        continue;
                    }

                    std::vector<int64_t> temp_shape = {1};
                    temp_shape.insert(temp_shape.end(),
                                      elem_shape.begin(), elem_shape.end());
                    auto temp = at::zeros(temp_shape, toTorchDType(slot.dtype));

                    int const frame = computeEncodingFrame(
                            current_frame, 0, dl::staticTimeOffset(*entry), max_frame);
                    if (!encodeStaticEntryToTensor(
                                dm, *entry, elem_slot, data_bank, temp, frame,
                                source_image_size, media_overrides)) {
                        continue;
                    }

                    target_slice.copy_(expandLeadingBatchDim(temp, batch_size));
                    ++filled_count;
                }

                // Warn if not all sequence positions are filled
                if (filled_count < static_cast<int>(seq_len)) {
                    std::cerr << "SlotAssembler: slot '" << slot.name
                              << "' has " << filled_count << " of "
                              << seq_len
                              << " sequence positions filled; unfilled "
                                 "positions are zero-padded\n";
                }
                result[slot.name] = std::move(tensor);
            } else {
                // ── Non-sequence static slot ──
                int const target_static_batch =
                        model.prefersBatchOneStaticInputs() ? 1 : batch_size;

                std::optional<at::Tensor> assigned_tensor;
                for (auto const * entry: entries) {
                    if (!dl::hasActiveStaticSource(*entry)) {
                        continue;
                    }

                    if (dl::staticSourceType(*entry) == StaticInputSource::DataBank) {
                        if (target_static_batch == 1) {
                            // Forward [1, C, H, W] DataBank tensor handle zero-copy to
                            // preserve c10::StorageImpl pointer identity for O(1) cache hits.
                            auto const bank_id = dl::resolvedBankEntryId(*entry);
                            if (!bank_id.empty()) {
                                if (auto const cached = data_bank.getEncoded(bank_id)) {
                                    assigned_tensor = *cached;
                                } else {
                                    spdlog::error(
                                            "SlotAssembler: bank entry '{}' has no encoded tensor for slot '{}'",
                                            bank_id,
                                            entry->slot_name);
                                }
                            }
                        } else if (auto cached = getBankCachedTensor(
                                           *entry, data_bank, target_static_batch)) {
                            assigned_tensor = std::move(*cached);
                        }
                        continue;
                    }

                    // DataManagerStaticSource: encode into [1, ...] first, then expand if needed
                    // so batch elements 1..B-1 are properly populated instead of zeroed.
                    std::vector<int64_t> single_shape = {1};
                    single_shape.insert(single_shape.end(),
                                        slot.shape.begin(), slot.shape.end());
                    auto single_tensor = at::zeros(single_shape, toTorchDType(slot.dtype));

                    int const frame = computeEncodingFrame(
                            current_frame, 0, dl::staticTimeOffset(*entry), max_frame);
                    if (!encodeStaticEntryToTensor(
                                dm, *entry, slot, data_bank, single_tensor, frame,
                                source_image_size, media_overrides)) {
                        continue;
                    }

                    assigned_tensor = (target_static_batch == 1)
                                              ? std::move(single_tensor)
                                              : expandLeadingBatchDim(single_tensor, target_static_batch);
                }

                if (!assigned_tensor.has_value()) {
                    std::vector<int64_t> fallback_shape = {target_static_batch};
                    fallback_shape.insert(fallback_shape.end(),
                                          slot.shape.begin(), slot.shape.end());
                    assigned_tensor = at::zeros(fallback_shape, toTorchDType(slot.dtype));
                }
                result[slot.name] = std::move(*assigned_tensor);
            }
        }
    }

    return result;
}

/// @brief Build decoder context from slot metadata and runtime state.
[[nodiscard]] dl::DecoderContext makeDecoderContext(
        dl::TensorSlotDescriptor const & slot,
        ImageSize source_image_size,
        int batch_index) {
    dl::DecoderContext ctx;
    ctx.source_channel = 0;
    ctx.batch_index = batch_index;
    ctx.target_image_size = source_image_size;

    if (slot.shape.size() >= 2) {
        ctx.height = static_cast<int>(slot.shape[slot.shape.size() - 2]);
        ctx.width = static_cast<int>(slot.shape[slot.shape.size() - 1]);
    }
    return ctx;
}

/**
 * @brief Decode one output binding when spatial rank requirements are satisfied.
 *
 * @returns Decoded geometry, or nullopt when skipped due to rank mismatch.
 */
[[nodiscard]] std::optional<dl::DecodedGeometryVariant> decodeBindingGeometry(
        OutputBindingData const & binding,
        at::Tensor const & tensor,
        dl::DecoderContext const & ctx,
        char const * log_prefix) {
    std::optional<dl::DecodedGeometryVariant> decoded;
    bool spatial_skip = false;

    binding.decoder.visit([&](auto const & params) {
        using ParamsT = std::decay_t<decltype(params)>;
        if constexpr (dl::isSpatialDecoderParams<ParamsT>()) {
            if (tensor.dim() < 4) {
                spatial_skip = true;
                std::cerr << log_prefix << ": spatial decoder '"
                          << dl::decoderFactoryName<ParamsT>()
                          << "' requires 4D tensor [B,C,H,W], got dim="
                          << tensor.dim()
                          << " (post-encoder reduces rank). Skipping.\n";
                return;
            }
        }
        decoded = dl::decodeToGeometry(tensor, ctx, params);
    });

    if (spatial_skip) {
        return std::nullopt;
    }
    return decoded;
}

/// @brief Verify the output data key is configured and already present in DataManager.
void assertOutputDataKeyReady(
        [[maybe_unused]] DataManager const & dm,
        [[maybe_unused]] std::string const & data_key) {
    assert(!data_key.empty() &&
           "writeDecodedGeometryToDataManager: data_key must be set before inference");
    assert(dm.getType(data_key) != DM_DataType::Unknown &&
           "writeDecodedGeometryToDataManager: data_key must exist in DataManager");
}

/**
 * @brief Write decoded geometry into DataManager at the given frame.
 *
 * @pre data_key is non-empty and refers to an existing object of the matching type.
 */
void ensureMaskDataImageSize(MaskData & mask_data, ImageSize const & source_image_size) {
    if (!mask_data.getImageSize().isDefined() &&
        source_image_size.width > 0 && source_image_size.height > 0) {
        mask_data.setImageSize(source_image_size);
    }
}

void writeDecodedGeometryToDataManager(
        DataManager & dm,
        std::string const & data_key,
        TimeFrameIndex const frame_idx,
        dl::DecodedGeometryVariant decoded,
        ImageSize source_image_size) {
    assertOutputDataKeyReady(dm, data_key);
    auto const ticks = resolveInferenceFrameToClockTicks(dm, frame_idx);

    std::visit(
            [&](auto && geometry) {
                using GeometryT = std::decay_t<decltype(geometry)>;
                if constexpr (std::is_same_v<GeometryT, Mask2D>) {
                    if (geometry.empty()) {
                        return;
                    }
                    auto mask_data = dm.getData<MaskData>(data_key);
                    if (!mask_data) {
                        return;
                    }
                    ensureMaskDataImageSize(*mask_data, source_image_size);
                    mask_data->addAtTime(
                            ticks,
                            std::forward<decltype(geometry)>(geometry),
                            NotifyObservers::Yes);
                } else if constexpr (std::is_same_v<GeometryT, Point2D<float>>) {
                    auto point_data = dm.getData<PointData>(data_key);
                    if (!point_data) {
                        return;
                    }
                    point_data->addAtTime(
                            ticks,
                            std::forward<decltype(geometry)>(geometry),
                            NotifyObservers::Yes);
                } else if constexpr (std::is_same_v<GeometryT, Line2D>) {
                    if (geometry.empty()) {
                        return;
                    }
                    auto line_data = dm.getData<LineData>(data_key);
                    if (!line_data) {
                        return;
                    }
                    line_data->addAtTime(
                            ticks,
                            std::forward<decltype(geometry)>(geometry),
                            NotifyObservers::Yes);
                } else if constexpr (std::is_same_v<GeometryT, std::vector<float>>) {
                    if (geometry.empty()) {
                        return;
                    }
                    auto tensor_data = dm.getData<TensorData>(data_key);
                    if (!tensor_data) {
                        return;
                    }
                    auto time_frame = dm.getTime();
                    std::vector<std::pair<int, std::vector<float>>> rows;
                    rows.emplace_back(
                            static_cast<int>(frame_idx.getValue()),
                            std::forward<decltype(geometry)>(geometry));
                    tensor_data->upsertRows(
                            rows, std::move(time_frame));
                }
            },
            std::move(decoded));
}

/// @brief Convert decoded geometry to a FrameResult when non-empty.
[[nodiscard]] std::optional<FrameResult> toFrameResult(
        int current_frame,
        std::string const & data_key,
        dl::DecodedGeometryVariant decoded) {
    return std::visit(
            [&](auto && geometry) -> std::optional<FrameResult> {
                using GeometryT = std::decay_t<decltype(geometry)>;
                if constexpr (std::is_same_v<GeometryT, Point2D<float>>) {
                    return FrameResult{
                            current_frame,
                            geometry,
                            data_key};
                } else {
                    if (geometry.empty()) {
                        return std::nullopt;
                    }
                    return FrameResult{
                            current_frame,
                            std::forward<decltype(geometry)>(geometry),
                            data_key};
                }
            },
            std::move(decoded));
}

/// Decode model output tensors and write results into DataManager.
///
/// @pre current_frame >= 0; a negative value is stored as a negative-indexed
///      key in the data objects, producing silently mislabeled output frames;
///      all callers derive current_frame from start_frame >= 0
///      (enforcement: none) [IMPORTANT]
/// @pre batch_index >= 0; it is passed to decoder internals as a tensor
///      batch-dimension index, causing out-of-bounds tensor access if negative;
///      all callers pass a loop variable b >= 0 or the default 0
///      (enforcement: none) [CRITICAL]
void decodeOutputs(
        DataManager & dm,
        std::unordered_map<std::string, at::Tensor> const & outputs,
        std::vector<OutputBindingData> const & output_bindings,
        std::vector<dl::TensorSlotDescriptor> const & output_slots,
        int current_frame,
        ImageSize source_image_size,
        int batch_index = 0) {

    TimeFrameIndex const frame_idx(current_frame);

    for (auto const & binding: output_bindings) {
        if (binding.data_key.empty()) continue;
        auto it = outputs.find(binding.slot_name);
        if (it == outputs.end()) continue;

        auto const * slot = findSlot(output_slots, binding.slot_name);
        if (!slot) continue;

        auto const ctx =
                makeDecoderContext(*slot, source_image_size, batch_index);
        auto decoded = decodeBindingGeometry(
                binding, it->second, ctx, "SlotAssembler");
        if (!decoded) continue;

        writeDecodedGeometryToDataManager(
                dm, binding.data_key, frame_idx, std::move(*decoded), source_image_size);
    }
}

// ────────────────────────────────────────────────────────────────────────────
// Offline (worker-thread) helpers
// ────────────────────────────────────────────────────────────────────────────

/// Decode model outputs into FrameResult entries instead of writing to
/// DataManager. Returns a vector of decoded results for the given frame.
///
/// @pre current_frame >= 0; a negative value is stored directly in
///      FrameResult.frame, silently mislabeling the result frame;
///      the sole caller derives current_frame from chunk_start >= 0
///      (enforcement: none) [IMPORTANT]
/// @pre batch_index >= 0; it is passed to decoder internals as a tensor
///      batch-dimension index, causing out-of-bounds tensor access if negative;
///      the sole caller passes loop variable b >= 0
///      (enforcement: none) [CRITICAL]
std::vector<FrameResult> decodeOutputsToBuffer(
        std::unordered_map<std::string, at::Tensor> const & outputs,
        std::vector<OutputBindingData> const & output_bindings,
        std::vector<dl::TensorSlotDescriptor> const & output_slots,
        int current_frame,
        ImageSize source_image_size,
        int batch_index = 0) {

    std::vector<FrameResult> frame_results;

    for (auto const & binding: output_bindings) {
        if (binding.data_key.empty()) continue;
        auto it = outputs.find(binding.slot_name);
        if (it == outputs.end()) continue;

        auto const * slot = findSlot(output_slots, binding.slot_name);
        if (!slot) continue;

        auto const ctx =
                makeDecoderContext(*slot, source_image_size, batch_index);
        auto decoded = decodeBindingGeometry(
                binding, it->second, ctx, "SlotAssembler(offline)");
        if (!decoded) continue;

        if (auto frame_result =
                    toFrameResult(current_frame, binding.data_key, std::move(*decoded))) {
            frame_results.push_back(std::move(*frame_result));
        }
    }

    return frame_results;
}

}// anonymous namespace

// ════════════════════════════════════════════════════════════════════════════
// Construction / destruction / move
// ════════════════════════════════════════════════════════════════════════════

SlotAssembler::SlotAssembler()
    : _impl(std::make_unique<Impl>()) {
    _impl->data_bank = std::make_unique<dl::DataBank>();
}

SlotAssembler::~SlotAssembler() = default;

SlotAssembler::SlotAssembler(SlotAssembler &&) noexcept = default;
SlotAssembler & SlotAssembler::operator=(SlotAssembler &&) noexcept = default;

// ════════════════════════════════════════════════════════════════════════════
// Instance: model lifecycle
// ════════════════════════════════════════════════════════════════════════════

bool SlotAssembler::loadModel(std::string const & model_id) {
    _impl->model.reset();
    _impl->model_id.clear();
    _impl->post_encoder_module.reset();

    if (model_id.empty()) return false;

    auto model = dl::ModelRegistry::instance().create(model_id);
    if (!model) return false;

    _impl->model = std::move(model);
    _impl->model_id = model_id;
    return true;
}

bool SlotAssembler::loadWeights(std::string const & weights_path) {
    if (!_impl->model) return false;
    if (weights_path.empty()) return false;

    std::filesystem::path const p(weights_path);
    if (!std::filesystem::exists(p)) return false;

    try {
        _impl->model->loadWeights(p);
        return true;
    } catch (std::exception const & e) {
        std::cerr << "SlotAssembler::loadWeights: " << e.what() << '\n';
        return false;
    }
}

std::string SlotAssembler::validateWeights() {
    if (!isModelReady()) {
        return "Model not loaded or weights not applied";
    }

    auto const input_slots = _impl->model->inputSlots();
    std::unordered_map<std::string, at::Tensor> dummy_inputs;
    dummy_inputs.reserve(input_slots.size());

    for (auto const & slot: input_slots) {
        std::vector<int64_t> shape;
        shape.reserve(slot.shape.size() + 1);
        shape.push_back(1);// batch_size = 1
        shape.insert(shape.end(), slot.shape.begin(), slot.shape.end());
        dummy_inputs[slot.name] =
                at::zeros(shape, dl::toTorchDType(slot.dtype));
    }

    try {
        c10::NoGradGuard const no_grad;
        auto const outputs = runModelAndPostEncoder(
                *_impl->model,
                _impl->post_encoder_module.get(),
                dummy_inputs);
        _impl->model->clearCaches();

        auto const effective_slots = effectiveOutputSlotsFor(
                _impl->model.get(),
                _impl->post_encoder_module.get());

        // Verify all expected output slots are present and non-empty.
        for (auto const & expected: effective_slots) {
            auto it = outputs.find(expected.name);
            if (it == outputs.end()) {
                return "Missing output slot '" + expected.name + "'";
            }
            if (it->second.numel() == 0) {
                return "Output slot '" + expected.name + "' returned empty tensor";
            }
        }
        return {};// success
    } catch (std::exception const & e) {
        _impl->model->clearCaches();
        return e.what();
    } catch (...) {
        _impl->model->clearCaches();
        return "Unknown error during weight validation";
    }
}

bool SlotAssembler::isModelReady() const {
    return _impl->model && _impl->model->isReady();
}

std::string SlotAssembler::weightsStatusAnnotation() const {
    if (!isModelReady()) {
        return {};
    }
    if (auto const * neurosam =
                dynamic_cast<dl::NeuroSAMModel const *>(_impl->model.get())) {
        if (neurosam->isSplitExport()) {
            return neurosam->cacheMemoryEmbeddings()
                           ? "3-stage, embedding cache active"
                           : "3-stage, caching off";
        }
        return neurosam->cacheMemoryEmbeddings()
                       ? "monolithic weights \xe2\x80\x94 caching requires 3-stage export"
                       : "monolithic";
    }
    return {};
}

std::string const & SlotAssembler::currentModelId() const {
    return _impl->model_id;
}

void SlotAssembler::resetModel() {
    _impl->model.reset();
    _impl->model_id.clear();
    _impl->post_encoder_module.reset();
    _impl->recurrent_cache.clear();
}

dl::DataBank & SlotAssembler::dataBank() {
    return *_impl->data_bank;
}

dl::DataBank const & SlotAssembler::dataBank() const {
    return *_impl->data_bank;
}

void SlotAssembler::clearDataBank() {
    _impl->data_bank->clear();
}

// ════════════════════════════════════════════════════════════════════════════
// Device context
// ════════════════════════════════════════════════════════════════════════════

bool SlotAssembler::isCudaAvailable() {
    return dl::DeviceManager::cudaAvailable();
}

std::string SlotAssembler::currentDeviceName() {
    auto const & dev = dl::DeviceManager::instance().device();
    if (dev.type() == at::kCUDA) {
        return "GPU (CUDA)";
    }
    return "CPU";
}

void SlotAssembler::setDeviceByName(std::string const & name) {
    if (name == "cuda") {
        dl::DeviceManager::instance().setDevice(at::Device(at::kCUDA));
    } else {
        dl::DeviceManager::instance().setDevice(at::Device(at::kCPU));
    }
}

void SlotAssembler::initDeviceForCurrentThread() {
    auto const & dev = dl::DeviceManager::instance().device();
    if (dev.type() != at::kCPU) {
        // Allocating a small tensor on the target device forces the CUDA
        // runtime to initialize its per-thread context.
        (void) at::zeros({1}, at::TensorOptions().device(dev));
    }
}

bool SlotAssembler::captureToBank(
        DataManager & dm,
        std::string const & bank_entry_id,
        dl::MemoryFrameBinding const & entry,
        int frame,
        ImageSize source_image_size) {

    if (!_impl->model) {
        return false;
    }
    if (dl::staticDataKey(entry).empty()) {
        return false;
    }
    if (auto const err = dl::validateEntryId(bank_entry_id)) {
        spdlog::error("SlotAssembler::captureToBank: {}", *err);
        return false;
    }

    auto const input_slot_vec = _impl->model->inputSlots();
    auto const * slot = findSlot(input_slot_vec, entry.slot_name);
    if (!slot || !slot->is_static) {
        return false;
    }

    std::vector<int64_t> encode_shape;
    if (slot->hasSequenceDim()) {
        encode_shape = perElementShape(*slot);
    } else {
        encode_shape = slot->shape;
    }

    dl::TensorSlotDescriptor encode_slot = *slot;
    encode_slot.shape = encode_shape;
    encode_slot.sequence_dim = -1;

    SlotBindingData temp_binding;
    temp_binding.slot_name = slot->name;
    temp_binding.data_key = dl::staticDataKey(entry);
    dl::assignEncoderFromFactoryName(
            temp_binding.encoder, slot->recommended_encoder);

    auto const source = fetchEncodingSource(dm, temp_binding, frame);
    if (!source) {
        return false;
    }

    dl::DataBankEntryMetadata metadata;
    metadata.data_key = dl::staticDataKey(entry);
    metadata.captured_frame = frame;
    metadata.source_image_size = source_image_size;
    metadata.encoder_factory_name = slot->recommended_encoder;
    metadata.use_media_processing_chain = temp_binding.encoder.visit([](auto const & enc_params) {
        using ParamsT = std::decay_t<decltype(enc_params)>;
        if constexpr (std::is_same_v<ParamsT, dl::ImageEncoderParams>) {
            return enc_params.use_media_processing_chain;
        } else {
            return true;
        }
    });
    if (auto const media = dm.getData<MediaData>(metadata.data_key)) {
        metadata.processing_step_count_at_capture =
                static_cast<int>(media->getProcessingStepCount());
    }

    if (!_impl->data_bank->putSource(bank_entry_id, *source, metadata)) {
        return false;
    }

    auto const encoder_params =
            dl::encoderParamsFromFactoryName(slot->recommended_encoder);
    if (!encoder_params) {
        spdlog::error(
                "SlotAssembler::captureToBank: unknown encoder '{}' for slot '{}'",
                slot->recommended_encoder,
                entry.slot_name);
        return false;
    }

    return _impl->data_bank->encodeEntry(
            bank_entry_id, encode_slot, *encoder_params);
}

bool SlotAssembler::captureStaticInput(
        DataManager & dm,
        dl::MemoryFrameBinding const & entry,
        int frame,
        ImageSize source_image_size) {

    std::string const bank_id = dl::resolvedBankEntryId(entry);
    if (bank_id.empty()) {
        return false;
    }

    return captureToBank(dm, bank_id, entry, frame, source_image_size);
}

// ════════════════════════════════════════════════════════════════════════════
// Instance: inference
// ════════════════════════════════════════════════════════════════════════════

void SlotAssembler::runSingleFrame(
        DataManager & dm,
        std::vector<SlotBindingData> const & input_bindings,
        std::vector<dl::MemoryFrameBinding> const & memory_frames,
        std::vector<OutputBindingData> const & output_bindings,
        int current_frame,
        ImageSize source_image_size) {

    if (!isModelReady()) {
        throw std::runtime_error("SlotAssembler::runSingleFrame: "
                                 "model not loaded or weights missing");
    }

    c10::NoGradGuard const no_grad;

    _updateSpatialPoint(dm, current_frame);

    auto inputs = assembleInputs(
            dm, *_impl->model,
            input_bindings, memory_frames,
            *_impl->data_bank,
            current_frame, /*batch_size=*/1);

    auto const effective_slots = effectiveOutputSlotsFor(
            _impl->model.get(),
            _impl->post_encoder_module.get());
    auto outputs = runModelAndPostEncoder(
            *_impl->model,
            _impl->post_encoder_module.get(),
            inputs);

    decodeOutputs(
            dm, outputs, output_bindings,
            effective_slots, current_frame, source_image_size);
}

// ════════════════════════════════════════════════════════════════════════════
// Instance: batch range inference
// ════════════════════════════════════════════════════════════════════════════

void SlotAssembler::runBatchRange(
        DataManager & dm,
        std::vector<SlotBindingData> const & input_bindings,
        std::vector<dl::MemoryFrameBinding> const & memory_frames,
        std::vector<OutputBindingData> const & output_bindings,
        int start_frame,
        int end_frame,
        ImageSize source_image_size,
        int batch_size,
        ProgressCallback const & progress) {

    if (!isModelReady()) {
        throw std::runtime_error("SlotAssembler::runBatchRange: "
                                 "model not loaded or weights missing");
    }

    c10::NoGradGuard const no_grad;

    if (end_frame < start_frame) {
        throw std::runtime_error("SlotAssembler::runBatchRange: "
                                 "end_frame must be >= start_frame");
    }
    if (batch_size < 1) batch_size = 1;

    if (requiresSingleFrameBatch(_impl->post_encoder_module.get())) {
        batch_size = 1;
    }

    auto const effective_slots = effectiveOutputSlotsFor(
            _impl->model.get(),
            _impl->post_encoder_module.get());
    int const total_frames = end_frame - start_frame + 1;
    int frames_processed = 0;

    for (int chunk_start = start_frame; chunk_start <= end_frame;
         chunk_start += batch_size) {

        int const chunk_end = std::min(chunk_start + batch_size - 1, end_frame);
        int const chunk_size = chunk_end - chunk_start + 1;

        if (progress) {
            progress(frames_processed, total_frames);
        }

        _updateSpatialPoint(dm, chunk_start);

        auto inputs = assembleInputs(
                dm, *_impl->model,
                input_bindings, memory_frames,
                *_impl->data_bank,
                chunk_start, /*batch_size=*/chunk_size);

        auto outputs = runModelAndPostEncoder(
                *_impl->model,
                _impl->post_encoder_module.get(),
                inputs);

        // Decode each batch element individually
        for (int b = 0; b < chunk_size; ++b) {
            int const frame = chunk_start + b;
            decodeOutputs(
                    dm, outputs, output_bindings,
                    effective_slots, frame, source_image_size, b);
        }

        frames_processed += chunk_size;
    }

    _impl->model->clearQueryCache();

    if (progress) {
        progress(total_frames, total_frames);
    }
}

// ════════════════════════════════════════════════════════════════════════════
// Instance: offline batch range inference (worker-thread safe)
// ════════════════════════════════════════════════════════════════════════════

BatchInferenceResult SlotAssembler::runBatchRangeOffline(
        DataManager & dm,
        MediaOverrides const & media_overrides,
        std::vector<SlotBindingData> const & input_bindings,
        std::vector<dl::MemoryFrameBinding> const & memory_frames,
        std::vector<OutputBindingData> const & output_bindings,
        int start_frame,
        int end_frame,
        ImageSize source_image_size,
        std::atomic<bool> const & cancel_requested,
        int batch_size,
        ProgressCallback const & progress,
        ResultCallback const & result_callback) {

    BatchInferenceResult batch_result;

    if (!isModelReady()) {
        batch_result.success = false;
        batch_result.error_message =
                "SlotAssembler::runBatchRangeOffline: "
                "model not loaded or weights missing";
        return batch_result;
    }

    c10::NoGradGuard const no_grad;

    if (end_frame < start_frame) {
        batch_result.success = false;
        batch_result.error_message =
                "SlotAssembler::runBatchRangeOffline: "
                "end_frame must be >= start_frame";
        return batch_result;
    }
    if (batch_size < 1) batch_size = 1;

    if (requiresSingleFrameBatch(_impl->post_encoder_module.get())) {
        batch_size = 1;
    }

    auto const effective_slots = effectiveOutputSlotsFor(
            _impl->model.get(),
            _impl->post_encoder_module.get());
    int const total_frames = end_frame - start_frame + 1;
    int frames_processed = 0;

    for (int chunk_start = start_frame; chunk_start <= end_frame;
         chunk_start += batch_size) {

        if (cancel_requested.load(std::memory_order_relaxed)) {
            break;
        }

        int const chunk_end = std::min(chunk_start + batch_size - 1, end_frame);
        int const chunk_size = chunk_end - chunk_start + 1;

        if (progress) {
            progress(frames_processed, total_frames);
        }

        try {
            _updateSpatialPoint(dm, chunk_start);

            auto inputs = assembleInputs(
                    dm, *_impl->model,
                    input_bindings, memory_frames,
                    *_impl->data_bank,
                    chunk_start, /*batch_size=*/chunk_size,
                    &media_overrides);

            auto outputs = runModelAndPostEncoder(
                    *_impl->model,
                    _impl->post_encoder_module.get(),
                    inputs);

            // Decode each batch element individually
            for (int b = 0; b < chunk_size; ++b) {
                int const frame = chunk_start + b;
                auto frame_results = decodeOutputsToBuffer(
                        outputs, output_bindings,
                        effective_slots, frame, source_image_size, b);

                if (result_callback) {
                    result_callback(std::move(frame_results));
                } else {
                    batch_result.results.insert(
                            batch_result.results.end(),
                            std::make_move_iterator(frame_results.begin()),
                            std::make_move_iterator(frame_results.end()));
                }
            }
        } catch (std::exception const & e) {
            batch_result.success = false;
            batch_result.error_message = e.what();
            break;
        }

        frames_processed += chunk_size;
    }

    _impl->model->clearQueryCache();

    if (progress) {
        progress(total_frames, total_frames);
    }

    return batch_result;
}

// ════════════════════════════════════════════════════════════════════════════
// Instance: recurrent tensor cache
// ════════════════════════════════════════════════════════════════════════════

void SlotAssembler::clearRecurrentCache() {
    _impl->recurrent_cache.clear();
}

// ════════════════════════════════════════════════════════════════════════════
// Instance: recurrent sequence inference
// ════════════════════════════════════════════════════════════════════════════

void SlotAssembler::runRecurrentSequence(
        DataManager & dm,
        std::vector<SlotBindingData> const & input_bindings,
        std::vector<dl::MemoryFrameBinding> const & memory_frames,
        std::vector<OutputBindingData> const & output_bindings,
        int start_frame,
        int frame_count,
        ImageSize source_image_size,
        ProgressCallback const & progress) {

    if (!isModelReady()) {
        throw std::runtime_error("SlotAssembler::runRecurrentSequence: "
                                 "model not loaded or weights missing");
    }

    c10::NoGradGuard const no_grad;

    std::vector<dl::MemoryFrameBinding const *> recurrent_frames;
    for (auto const & frame: memory_frames) {
        if (dl::hasActiveRecurrentBinding(frame)) {
            recurrent_frames.push_back(&frame);
        }
    }

    if (recurrent_frames.empty()) {
        throw std::runtime_error("SlotAssembler::runRecurrentSequence: "
                                 "no recurrent memory frames configured");
    }

    auto const input_slot_vec = _impl->model->inputSlots();
    auto const output_slot_vec = _impl->model->outputSlots();

    // ── t=0 initialization: populate recurrent cache ──
    for (auto const * frame: recurrent_frames) {
        auto const key = recurrentCacheKey(frame->slot_name);
        auto const mode = dl::recurrentInitMode(*frame);

        auto const * input_slot = findSlot(input_slot_vec, frame->slot_name);
        if (!input_slot) {
            throw std::runtime_error(
                    "SlotAssembler::runRecurrentSequence: unknown input slot '" +
                    frame->slot_name + "'");
        }

        std::vector<int64_t> init_shape = {1};
        if (input_slot->hasSequenceDim()) {
            auto const elem = perElementShape(*input_slot);
            init_shape.insert(init_shape.end(), elem.begin(), elem.end());
        } else {
            init_shape.insert(init_shape.end(),
                              input_slot->shape.begin(),
                              input_slot->shape.end());
        }

        if (mode == RecurrentInitMode::Zeros) {
            _impl->recurrent_cache[key] =
                    at::zeros(init_shape, toTorchDType(input_slot->dtype));

        } else if (mode == RecurrentInitMode::StaticCapture) {
            int const mem_idx = frame->memory_index;

            std::optional<at::Tensor> init_tensor;
            if (auto const * static_entry = findStaticMemoryFrame(
                        memory_frames, frame->slot_name, mem_idx)) {
                if (dl::staticSourceType(*static_entry) ==
                    StaticInputSource::DataBank) {
                    init_tensor = getBankCachedTensor(
                            *static_entry, *_impl->data_bank, /*batch_size=*/1);
                }
            }
            if (!init_tensor) {
                auto const bank_id =
                        defaultBankEntryId(frame->slot_name, mem_idx);
                init_tensor = _impl->data_bank->getEncoded(bank_id);
            }

            auto const capture_key = dl::staticCaptureDataKey(*frame);
            auto const capture_frame = dl::staticCaptureFrame(*frame);
            if (init_tensor) {
                _impl->recurrent_cache[key] = init_tensor->clone();
            } else if (!capture_key.empty() && capture_frame >= 0) {
                auto temp_entry = dl::makeCaptureBinding(
                        frame->slot_name, mem_idx, capture_key);

                if (captureStaticInput(dm, temp_entry, capture_frame,
                                       source_image_size)) {
                    if (auto encoded = _impl->data_bank->getEncoded(
                                defaultBankEntryId(frame->slot_name, mem_idx))) {
                        _impl->recurrent_cache[key] = encoded->clone();
                    }
                }
            }

            if (!_impl->recurrent_cache.contains(key)) {
                spdlog::warn(
                        "SlotAssembler: StaticCapture init failed for '{}', "
                        "falling back to zeros",
                        frame->slot_name);
                _impl->recurrent_cache[key] =
                        at::zeros(init_shape, toTorchDType(input_slot->dtype));
            }

        } else if (mode == RecurrentInitMode::FirstOutput) {
            _impl->recurrent_cache[key] =
                    at::zeros(init_shape, toTorchDType(input_slot->dtype));
        }
    }

    // ── Validate sequence-position recurrent frames ──
    for (auto const * frame: recurrent_frames) {
        auto const * input_slot = findSlot(input_slot_vec, frame->slot_name);
        if (!input_slot || !input_slot->hasSequenceDim()) {
            continue;
        }

        auto const seq_len = sequenceLength(*input_slot);
        if (frame->memory_index >= static_cast<int>(seq_len)) {
            std::cerr << "SlotAssembler: recurrent memory_index "
                      << frame->memory_index
                      << " exceeds sequence length " << seq_len
                      << " for slot '" << frame->slot_name << "'\n";
        }

        auto const * output_slot =
                findSlot(output_slot_vec, dl::recurrentOutputSlot(*frame));
        if (output_slot) {
            auto const elem = perElementShape(*input_slot);
            if (output_slot->shape != elem) {
                std::cerr << "SlotAssembler: shape mismatch — output slot '"
                          << dl::recurrentOutputSlot(*frame)
                          << "' shape does not match per-element shape of input slot '"
                          << frame->slot_name << "' at position "
                          << frame->memory_index << "\n";
            }
        }
    }

    // ── Sequential frame loop ──
    for (int f = 0; f < frame_count; ++f) {
        int const frame = start_frame + f;

        if (progress) {
            progress(f, frame_count);
        }

        _updateSpatialPoint(dm, frame);

        auto inputs = assembleInputs(
                dm, *_impl->model,
                input_bindings, memory_frames,
                *_impl->data_bank,
                frame, /*batch_size=*/1);

        for (auto const * mem_frame: recurrent_frames) {
            auto const key = recurrentCacheKey(mem_frame->slot_name);
            auto cache_it = _impl->recurrent_cache.find(key);
            if (cache_it == _impl->recurrent_cache.end()) continue;

            auto const * input_slot = findSlot(input_slot_vec, mem_frame->slot_name);
            if (!input_slot) continue;

            if (input_slot->hasSequenceDim()) {
                auto slot_it = inputs.find(mem_frame->slot_name);
                if (slot_it == inputs.end()) continue;

                int const full_seq_dim = input_slot->sequence_dim + 1;
                auto target_slice = slot_it->second.select(
                        full_seq_dim, mem_frame->memory_index);
                target_slice.copy_(cache_it->second);
            } else {
                inputs[mem_frame->slot_name] = cache_it->second;
            }
        }

        auto outputs = runModelAndPostEncoder(
                *_impl->model,
                _impl->post_encoder_module.get(),
                inputs);
        auto const effective_slots = effectiveOutputSlotsFor(
                _impl->model.get(),
                _impl->post_encoder_module.get());

        if (f == 0) {
            bool has_first_output = false;
            for (auto const * mem_frame: recurrent_frames) {
                if (dl::recurrentInitMode(*mem_frame) ==
                    RecurrentInitMode::FirstOutput) {
                    has_first_output = true;
                    break;
                }
            }
            if (has_first_output) {
                for (auto const * mem_frame: recurrent_frames) {
                    if (dl::recurrentInitMode(*mem_frame) ==
                        RecurrentInitMode::FirstOutput) {
                        auto out_it = outputs.find(
                                dl::recurrentOutputSlot(*mem_frame));
                        if (out_it != outputs.end()) {
                            auto const rkey =
                                    recurrentCacheKey(mem_frame->slot_name);
                            _impl->recurrent_cache[rkey] =
                                    out_it->second.detach();
                        }
                    }
                }
                for (auto const * mem_frame: recurrent_frames) {
                    if (dl::recurrentInitMode(*mem_frame) !=
                        RecurrentInitMode::FirstOutput) {
                        auto out_it = outputs.find(
                                dl::recurrentOutputSlot(*mem_frame));
                        if (out_it != outputs.end()) {
                            auto const rkey =
                                    recurrentCacheKey(mem_frame->slot_name);
                            _impl->recurrent_cache[rkey] =
                                    out_it->second.detach();
                        }
                    }
                }
                continue;
            }
        }

        decodeOutputs(
                dm, outputs, output_bindings,
                effective_slots, frame, source_image_size);

        for (auto const * mem_frame: recurrent_frames) {
            auto out_it = outputs.find(dl::recurrentOutputSlot(*mem_frame));
            if (out_it != outputs.end()) {
                auto const rkey = recurrentCacheKey(mem_frame->slot_name);
                _impl->recurrent_cache[rkey] = out_it->second.detach();
            }
        }
    }

    if (progress) {
        progress(frame_count, frame_count);
    }
}

// ════════════════════════════════════════════════════════════════════════════
// Static: registry queries
// ════════════════════════════════════════════════════════════════════════════

std::vector<std::string> SlotAssembler::availableModelIds() {
    return dl::ModelRegistry::instance().availableModels();
}

std::optional<dl::ModelInfo> SlotAssembler::getModelInfo(
        std::string const & model_id) {

    return dl::ModelRegistry::instance().getModelInfo(model_id);
}

std::optional<dl::ModelInfo> SlotAssembler::currentModelInfo() const {
    if (!_impl || !_impl->model) return std::nullopt;

    auto const & model = *_impl->model;
    dl::ModelInfo info;
    info.model_id = model.modelId();
    info.display_name = model.displayName();
    info.description = model.description();
    info.inputs = model.inputSlots();
    info.outputs = effectiveOutputSlotsFor(
            _impl->model.get(),
            _impl->post_encoder_module.get());
    info.preferred_batch_size = model.preferredBatchSize();
    info.max_batch_size = model.maxBatchSize();
    info.batch_mode = model.batchMode();
    info.recommended_post_encoder = model.recommendedPostEncoderModule();
    return info;
}

// ════════════════════════════════════════════════════════════════════════════
// Static: encoder / decoder queries
// ════════════════════════════════════════════════════════════════════════════

std::vector<std::string> SlotAssembler::availableEncoders() {
    return dl::EncoderFactory::availableEncoders();
}

std::vector<std::string> SlotAssembler::availableDecoders() {
    return dl::DecoderFactory::availableDecoders();
}

std::string SlotAssembler::dataTypeForEncoder(
        dl::EncoderVariant const & encoder) {
    return dl::dataTypeForEncoder(encoder);
}

std::string SlotAssembler::dataTypeForEncoder(std::string const & factory_name) {
    if (auto const params = dl::encoderParamsFromFactoryName(factory_name)) {
        return dl::dataTypeForEncoder(*params);
    }
    return {};
}

std::string SlotAssembler::dataTypeForDecoder(
        dl::DecoderVariant const & decoder) {
    return dl::dataTypeForDecoder(decoder);
}

std::string SlotAssembler::dataTypeForDecoder(
        std::string const & decoder_factory_name) {
    if (auto const params = dl::decoderParamsFromFactoryName(decoder_factory_name)) {
        return dl::dataTypeForDecoder(*params);
    }
    return {};
}

// ════════════════════════════════════════════════════════════════════════════
// Post-encoder configuration
// ════════════════════════════════════════════════════════════════════════════

void SlotAssembler::configurePostEncoderModule(
        dl::PostEncoderStepDescriptor const & params,
        ImageSize source_image_size) {
    if (!_impl || !_impl->model) return;

    _impl->post_encoder_module = dl::PostEncoderModuleRegistry::instance().create(
            params.module_key,
            params.parameters_json,
            source_image_size);
}

void SlotAssembler::_updateSpatialPoint(DataManager & dm, int frame) {
    if (!_impl || !_impl->model) return;

    auto * module = _impl->post_encoder_module.get();
    if (!module || module->name() != "spatial_point") return;

    auto * sp = dynamic_cast<dl::SpatialPointExtractModule *>(module);
    if (!sp) return;

    auto const & point_key = sp->pointKey();
    if (point_key.empty()) return;

    auto point_data = dm.getData<PointData>(point_key);
    if (!point_data) return;

    auto const ticks = resolveInferenceFrameToClockTicks(dm, TimeFrameIndex(frame));
    auto points = point_data->getAtTime(ticks);
    if (!points.empty()) {
        sp->setPoint(*points.begin());
    }
}

// ════════════════════════════════════════════════════════════════════════════
// Model configuration
// ════════════════════════════════════════════════════════════════════════════

void SlotAssembler::applyModelConfiguration(std::string const & configuration_json) {
    if (!_impl || !_impl->model || _impl->model_id.empty()) {
        return;
    }

    dl::ModelRegistry::instance().applyConfiguration(
            _impl->model_id,
            *_impl->model,
            configuration_json);
}
