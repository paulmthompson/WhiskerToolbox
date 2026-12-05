/// @file DynamicInputSlotWidget.cpp
/// @brief Implementation of DynamicInputSlotWidget.

#include "DynamicInputSlotWidget.hpp"

#include "DeepLearning_Widget/Core/SlotAssembler.hpp"
#include "DeepLearning_Widget/UI/Helpers/DataSourceComboHelper.hpp"

#include "AutoParamWidget/AutoParamWidget.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/utils/DataManagerKeys.hpp"
#include "DeepLearning/channel_encoding/ChannelEncoder.hpp"
#include "DeepLearning/channel_encoding/EncoderDispatch.hpp"
#include "Media/Media_Data.hpp"
#include "DeepLearning/channel_encoding/EncoderParamSchemas.hpp"
#include "DeepLearning/models_v2/TensorSlotDescriptor.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

#include <QGroupBox>
#include <QLabel>
#include <QVBoxLayout>

#include <rfl/json.hpp>

#include <cassert>
#include <type_traits>

namespace dl::widget {

DynamicInputSlotWidget::DynamicInputSlotWidget(
        dl::TensorSlotDescriptor const & slot,
        std::shared_ptr<DataManager> dm,
        QWidget * parent)
    : QWidget(parent),
      _slot_name(slot.name),
      _dm(std::move(dm)),
      _recommended_encoder(slot.recommended_encoder) {

    assert(_dm && "DynamicInputSlotWidget: DataManager must not be null");

    auto * main_layout = new QVBoxLayout(this);
    main_layout->setContentsMargins(0, 0, 0, 0);

    auto * group = new QGroupBox(QString::fromStdString(slot.name), this);
    main_layout->addWidget(group);

    auto * group_layout = new QVBoxLayout(group);

    if (!slot.description.empty()) {
        group->setToolTip(QString::fromStdString(slot.description));
    }

    QString shape_str;
    for (std::size_t i = 0; i < slot.shape.size(); ++i) {
        if (i > 0) shape_str += QStringLiteral(" \u00D7 ");
        shape_str += QString::number(slot.shape[i]);
    }
    auto const dtype_label =
            QString::fromStdString(dl::tensorDTypeDisplayName(slot.dtype));
    auto * shape_label = new QLabel(
            tr("Shape: %1  |  Dtype: %2").arg(shape_str, dtype_label),
            group);
    group_layout->addWidget(shape_label);

    if (slot.dtype == dl::TensorDType::Byte &&
        slot.recommended_encoder == "ImageEncoder") {
        auto * dtype_info = new QLabel(
                tr("This slot expects uint8 image tensors. The model applies "
                   "pixel scaling internally; the ImageEncoder Normalize "
                   "option is not used for uint8 outputs."),
                group);
        dtype_info->setWordWrap(true);
        dtype_info->setStyleSheet(QStringLiteral("color: gray; font-size: 10px;"));
        group_layout->addWidget(dtype_info);
    }

    _pixel_source_hint = new QLabel(group);
    _pixel_source_hint->setWordWrap(true);
    _pixel_source_hint->setStyleSheet(QStringLiteral("color: gray; font-size: 10px;"));
    group_layout->addWidget(_pixel_source_hint);

    _auto_param = new AutoParamWidget(group);
    group_layout->addWidget(_auto_param);

    auto schema = extractParameterSchema<DynamicInputBindingForm>();
    dl::applyDynamicInputSlotSchemaConstraints(schema, slot);
    _auto_param->setSchema(schema);

    if (!_recommended_encoder.empty()) {
        DynamicInputBindingForm initial;
        dl::assignEncoderFromFactoryName(initial.encoder, _recommended_encoder);
        _setForm(initial);
    }

    _refreshSourceCombo();

    connect(_auto_param, &AutoParamWidget::parametersChanged,
            this, [this]() {
                auto const current = _form();
                auto const type_hint =
                        SlotAssembler::dataTypeForEncoder(current.encoder);
                if (!type_hint.empty()) {
                    auto const types =
                            DataSourceComboHelper::typesFromHint(type_hint);
                    auto const keys = getKeysForTypes(*_dm, types);
                    _auto_param->updateAllowedValues("data_key", keys);
                }
                _updatePixelSourceHint();
                emit bindingChanged();
            });

    _updatePixelSourceHint();
}

DynamicInputSlotWidget::~DynamicInputSlotWidget() = default;

SlotBindingData DynamicInputSlotWidget::binding() const {
    return toSlotBindingData(_slot_name, _form());
}

void DynamicInputSlotWidget::setBinding(SlotBindingData const & binding) {
    _refreshSourceCombo();
    _setForm(fromSlotBindingData(binding));
    _updatePixelSourceHint();
}

void DynamicInputSlotWidget::refreshDataSources() {
    _refreshSourceCombo();
    _updatePixelSourceHint();
}

std::string const & DynamicInputSlotWidget::slotName() const {
    return _slot_name;
}

DynamicInputBindingForm DynamicInputSlotWidget::_form() const {
    auto json_str = _auto_param->toJson();
    auto result = rfl::json::read<DynamicInputBindingForm>(json_str);
    if (result) {
        return result.value();
    }
    return {};
}

void DynamicInputSlotWidget::_setForm(DynamicInputBindingForm const & form) {
    auto json = rfl::json::write(form);
    _auto_param->fromJson(json);
}

void DynamicInputSlotWidget::_refreshSourceCombo() {
    if (!_dm) return;

    auto const all_types = std::vector<DM_DataType>{
            DM_DataType::Video, DM_DataType::Images,
            DM_DataType::Points, DM_DataType::Mask,
            DM_DataType::Line};
    auto const keys = getKeysForTypes(*_dm, all_types);
    _auto_param->updateAllowedValues("data_key", keys);
}

void DynamicInputSlotWidget::_updatePixelSourceHint() {
    if (_pixel_source_hint == nullptr) {
        return;
    }

    auto const form = _form();
    if (!dl::isImageEncoder(form.encoder)) {
        _pixel_source_hint->hide();
        return;
    }

    bool use_chain = true;
    form.encoder.visit([&](auto const & params) {
        using ParamsT = std::decay_t<decltype(params)>;
        if constexpr (std::is_same_v<ParamsT, dl::ImageEncoderParams>) {
            use_chain = params.use_media_processing_chain;
        }
    });

    std::size_t step_count = 0;
    if (!form.data_key.empty() && _dm) {
        if (auto media = _dm->getData<MediaData>(form.data_key)) {
            step_count = media->getProcessingStepCount();
        }
    }

    if (use_chain) {
        if (step_count > 0) {
            _pixel_source_hint->setText(
                    tr("%1 Media processing step(s) will be applied (same chain as "
                       "the Media preview for this key).")
                            .arg(static_cast<qulonglong>(step_count)));
        } else {
            _pixel_source_hint->setText(
                    tr("Media processing chain enabled; no steps are active on this "
                       "key (pixels match raw decode)."));
        }
    } else {
        _pixel_source_hint->setText(
                tr("Using raw decoded pixels. The Media preview may differ if a "
                   "processing chain is active."));
    }
    _pixel_source_hint->show();
}

}// namespace dl::widget
