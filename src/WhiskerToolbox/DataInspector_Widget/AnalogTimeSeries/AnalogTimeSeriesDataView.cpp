#include "AnalogTimeSeriesDataView.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager/DataManager.hpp"

#include <QLabel>
#include <QVBoxLayout>

AnalogTimeSeriesDataView::AnalogTimeSeriesDataView(
        std::shared_ptr<DataManager> data_manager,
        QWidget * parent)
    : BaseDataView(std::move(data_manager), parent) {
    _setupUi();
}

AnalogTimeSeriesDataView::~AnalogTimeSeriesDataView() {
    AnalogTimeSeriesDataView::removeCallbacks();
}

void AnalogTimeSeriesDataView::setActiveKey(std::string const & key) {
    _is_detached = false;
    _detached_data.reset();
    _active_key = key;
    _display_label = key;
    updateView();
}

void AnalogTimeSeriesDataView::setDataObjectImpl(DataViewObjectVariant const & data,
                                                 std::string const & label) {
    removeCallbacks();
    _active_key.clear();
    _is_detached = true;
    _display_label = label;
    if (auto const * ptr = std::get_if<std::shared_ptr<AnalogTimeSeries>>(&data)) {
        _detached_data = *ptr;
    } else {
        _detached_data.reset();
    }
    updateView();
}

void AnalogTimeSeriesDataView::removeCallbacks() {
    // AnalogTimeSeries view doesn't register callbacks currently
}

std::shared_ptr<AnalogTimeSeries> AnalogTimeSeriesDataView::_resolveData() const {
    if (_is_detached) {
        return _detached_data;
    }
    if (!dataManager() || _active_key.empty()) {
        return nullptr;
    }
    return dataManager()->getData<AnalogTimeSeries>(_active_key);
}

void AnalogTimeSeriesDataView::updateView() {
    if (!_info_label) {
        return;
    }

    if (!_is_detached && _active_key.empty()) {
        _info_label->setText(tr("No data selected"));
        return;
    }

    auto analog_data = _resolveData();
    if (!analog_data) {
        if (_is_detached) {
            _info_label->setText(tr("No analog data"));
        } else {
            _info_label->setText(tr("Data not found: %1").arg(QString::fromStdString(_active_key)));
        }
        return;
    }

    // Build info string
    QString info;
    info += tr("<b>Analog Time Series</b><br><br>");
    if (!_display_label.empty()) {
        info += (_is_detached ? tr("<b>Series:</b> %1<br>") : tr("<b>Key:</b> %1<br>"))
                        .arg(QString::fromStdString(_display_label));
    }

    auto const data = analog_data->getAnalogTimeSeries();
    info += tr("<b>Sample Count:</b> %1<br>").arg(analog_data->getNumSamples());

    if (!data.empty()) {
        // Calculate basic statistics
        float min_val = data[0];
        float max_val = data[0];
        double sum = 0.0;

        for (float const val: data) {
            if (val < min_val) min_val = val;
            if (val > max_val) max_val = val;
            sum += static_cast<double>(val);
        }

        double const mean = sum / static_cast<double>(data.size());
        auto const min_d = static_cast<double>(min_val);
        auto const max_d = static_cast<double>(max_val);

        info += tr("<br><b>Statistics:</b><br>");
        info += tr("  Min: %1<br>").arg(min_d, 0, 'f', 4);
        info += tr("  Max: %1<br>").arg(max_d, 0, 'f', 4);
        info += tr("  Mean: %1<br>").arg(mean, 0, 'f', 4);
        info += tr("  Range: %1<br>").arg(max_d - min_d, 0, 'f', 4);
    }

    info += tr("<br><i>Note: Analog time series data is continuous.<br>");
    info += tr("Use the Data Viewer widget for waveform visualization.</i>");

    _info_label->setText(info);
}

void AnalogTimeSeriesDataView::_setupUi() {
    _layout = new QVBoxLayout(this);
    _layout->setContentsMargins(20, 20, 20, 20);
    _layout->setSpacing(10);

    _info_label = new QLabel(this);
    _info_label->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    _info_label->setWordWrap(true);
    _info_label->setTextFormat(Qt::RichText);
    _info_label->setText(tr("No data selected"));

    _layout->addWidget(_info_label);
    _layout->addStretch();
}
