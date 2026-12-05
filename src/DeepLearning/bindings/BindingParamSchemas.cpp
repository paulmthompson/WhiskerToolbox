/// @file BindingParamSchemas.cpp
/// @brief ParameterSchema extraction and UI annotations for slot binding form structs.

#include "bindings/BindingParamSchemas.hpp"

#include "channel_decoding/DecoderParamSchemas.hpp"
#include "channel_encoding/EncoderParamSchemas.hpp"
#include "models_v2/TensorSlotDescriptor.hpp"

#include "ParameterSchema/ExtractParameterSchema.hpp"

#include <cassert>
#include <cstdlib>
#include <iostream>
#include <string_view>

namespace {

template<typename Annotator>
void annotateVariantAlternative(
        ParameterFieldDescriptor & variant_field,
        std::string_view tag,
        Annotator && annotate) {
    assert(variant_field.is_variant && "Expected a variant field descriptor");
    for (auto & alt: variant_field.variant_alternatives) {
        if (alt.tag == tag && alt.schema) {
            annotate(*alt.schema);
            return;
        }
    }
    assert(false && "Variant annotator referenced unknown alternative tag");
    std::cerr << "Fatal: ParameterSchema annotator referenced unknown variant tag '"
              << tag << "' on field '" << variant_field.name << "'" << std::endl;
    std::abort();
}

void annotateDataManagerStaticSourceSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & data_key = requireField(schema, "data_key");
    data_key.display_name = "Data Source";
    data_key.tooltip = "DataManager key to re-encode each run";
    data_key.dynamic_combo = true;
    data_key.include_none_sentinel = true;

    requireField(schema, "time_offset").tooltip = "Temporal offset from the current frame";
}

void annotateDataBankStaticSourceSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & bank_entry = requireField(schema, "bank_entry_id");
    bank_entry.display_name = "Bank Entry";
    bank_entry.tooltip = "Named DataBank entry with a pre-encoded tensor";
    bank_entry.dynamic_combo = true;
    bank_entry.include_none_sentinel = true;
}

void annotateStaticCaptureInitSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & data_key = requireField(schema, "data_key");
    data_key.tooltip = "DataManager key for the static data source to encode";
    data_key.dynamic_combo = true;
    data_key.include_none_sentinel = true;

    requireField(schema, "frame").tooltip = "Frame index to capture for initialization";
}

}// namespace

void dl::applyDynamicInputSlotSchemaConstraints(
        ParameterSchema & schema,
        TensorSlotDescriptor const & slot) {

    if (slot.dtype != TensorDType::Byte) {
        return;
    }

    auto * const encoder_field = schema.field("encoder");
    if (encoder_field == nullptr || !encoder_field->is_variant) {
        return;
    }

    for (auto & alternative: encoder_field->variant_alternatives) {
        if (alternative.tag != "ImageEncoderParams" || !alternative.schema) {
            continue;
        }
        if (auto * normalize_field = alternative.schema->field("normalize")) {
            normalize_field->is_hidden = true;
            normalize_field->tooltip =
                    "Not used for uint8 image slots; scaling is performed inside "
                    "the model.";
        }
    }

    encoder_field->tooltip =
            "Encoder type and configuration for this input. "
            "This slot uses uint8 tensors; pixel scaling is performed inside "
            "the model (Normalize is only available for float32 image slots).";
}

ParameterSchema dl::getDynamicInputBindingFormSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<DynamicInputBindingForm>([](ParameterSchema & schema) {
        auto & data_key = requireField(schema, "data_key");
        data_key.display_name = "Data Source";
        data_key.tooltip = "DataManager key for the input data";
        data_key.dynamic_combo = true;
        data_key.include_none_sentinel = true;

        auto & encoder = requireField(schema, "encoder");
        encoder.tooltip = "Encoder type and configuration for this input";
        annotateVariantAlternative(encoder, "ImageEncoderParams", annotateImageEncoderParamsSchema);
        annotateVariantAlternative(
                encoder, "Point2DEncoderParams", annotatePoint2DEncoderParamsSchema);
        annotateVariantAlternative(
                encoder, "Mask2DEncoderParams", annotateMask2DEncoderParamsSchema);
        annotateVariantAlternative(
                encoder, "Line2DEncoderParams", annotateLine2DEncoderParamsSchema);

        auto & time_offset = requireField(schema, "time_offset");
        time_offset.display_name = "Time Offset";
        time_offset.tooltip =
                "Temporal offset applied to each frame during encoding.\n"
                "E.g. -1 reads one frame behind, +1 reads one frame ahead.";
    });
}

ParameterSchema dl::getOutputBindingFormSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<OutputBindingForm>([](ParameterSchema & schema) {
        auto & data_key = requireField(schema, "data_key");
        data_key.display_name = "Target";
        data_key.tooltip = "DataManager key where decoded results are written";
        data_key.dynamic_combo = true;
        data_key.include_none_sentinel = true;

        auto & decoder = requireField(schema, "decoder");
        decoder.tooltip = "Decoder type and configuration for this output";
        annotateVariantAlternative(decoder, "MaskDecoderParams", annotateMaskDecoderParamsSchema);
        annotateVariantAlternative(decoder, "PointDecoderParams", annotatePointDecoderParamsSchema);
        annotateVariantAlternative(decoder, "LineDecoderParams", annotateLineDecoderParamsSchema);
    });
}

ParameterSchema dl::getStaticFrameSourceFormSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<StaticFrameSourceForm>([](ParameterSchema & schema) {
        auto & source = requireField(schema, "source");
        source.display_name = "Source";
        source.tooltip = "DataManager-relative encoding or a pre-captured DataBank entry";
        annotateVariantAlternative(
                source, "DataManagerStaticSource", annotateDataManagerStaticSourceSchema);
        annotateVariantAlternative(
                source, "DataBankStaticSource", annotateDataBankStaticSourceSchema);
    });
}

ParameterSchema dl::getRecurrentFrameSourceFormSchema() {
    using parameter_schema::detail::extractParameterSchema;
    using parameter_schema::detail::requireField;

    return extractParameterSchema<RecurrentFrameSourceForm>([](ParameterSchema & schema) {
        auto & output_slot = requireField(schema, "output_slot_name");
        output_slot.display_name = "Output Slot";
        output_slot.tooltip =
                "Model output slot to feed back into this memory position at t+1";
        output_slot.dynamic_combo = true;
        output_slot.include_none_sentinel = true;

        auto & init = requireField(schema, "init");
        init.display_name = "Init Mode";
        init.tooltip =
                "How to initialize this input at t=0:\n"
                "• Zeros: all-zeros tensor\n"
                "• Static Capture: use a data source at a specific frame\n"
                "• First Output: run model once with zeros, use output as init";
        annotateVariantAlternative(init, "StaticCaptureInit", annotateStaticCaptureInitSchema);
    });
}
