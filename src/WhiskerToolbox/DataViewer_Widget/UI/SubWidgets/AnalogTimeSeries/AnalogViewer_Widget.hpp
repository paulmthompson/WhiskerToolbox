/**
 * @file AnalogViewer_Widget.hpp
 * @brief Per-series display controls (color, amplitude scale, thickness, ClockTicks gap handling,
 *        and min–max decimation) for an active analog trace in `DataViewer_Widget`.
 *
 * Reads and updates `AnalogSeriesOptionsData` inside `DataViewerState::seriesOptions()`,
 * notifying `OpenGLWidget` via `SeriesOptionsRegistry::notifyChanged` whenever gap handling
 * or rendering controls change.
 *
 * @note Tier-3 Qt inspector sub-widget; does not own series data or GPU rendering state.
 */
#ifndef ANALOGVIEWER_WIDGET_HPP
#define ANALOGVIEWER_WIDGET_HPP

#include <QWidget>

#include <string>

namespace Ui {
class AnalogViewer_Widget;
}

class DataManager;
class OpenGLWidget;

class AnalogViewer_Widget : public QWidget {
    Q_OBJECT
public:
    explicit AnalogViewer_Widget(std::shared_ptr<DataManager> data_manager, OpenGLWidget * opengl_widget, QWidget * parent = nullptr);
    ~AnalogViewer_Widget() override;

    void setActiveKey(std::string const & key);

signals:
    void colorChanged(std::string const & feature_key, std::string const & hex_color);
    void alphaChanged(std::string const & feature_key, float alpha);

private slots:
    void _openColorDialog();
    void _setAnalogColor(QString const & hex_color);
    void _setAnalogAlpha(int alpha);
    void _setAnalogScaleFactor(double scale_factor);
    void _setLineThickness(double thickness);
    void _setGapHandlingMode(int mode_index);
    void _setAutoGapThreshold(bool auto_enabled);
    void _setGapThreshold(int threshold);
    void _setMinMaxLineDecimation(bool enabled);

private:
    void _updateColorDisplay(QString const & hex_color);
    void _updateStdDevDisplay();
    void _updateGapControlsEnabled();

    Ui::AnalogViewer_Widget * ui;
    std::shared_ptr<DataManager> _data_manager;
    OpenGLWidget * _opengl_widget;
    std::string _active_key;

    class QLabel * _std_dev_label{nullptr};
    class QLabel * _group_std_dev_label{nullptr};
};

#endif// ANALOGVIEWER_WIDGET_HPP