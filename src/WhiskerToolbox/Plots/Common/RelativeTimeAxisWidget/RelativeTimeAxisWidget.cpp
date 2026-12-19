#include "RelativeTimeAxisWidget.hpp"

#include "CorePlotting/CoordinateTransform/ViewState.hpp"

#include <QPainter>
#include <QPainterPath>
#include <QString>

#include <cmath>

RelativeTimeAxisWidget::RelativeTimeAxisWidget(QWidget * parent)
    : QWidget(parent) {
    setMinimumHeight(kAxisHeight);
    setMaximumHeight(kAxisHeight);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void RelativeTimeAxisWidget::setViewStateGetter(ViewStateGetter getter) {
    _view_state_getter = std::move(getter);
    update();
}

void RelativeTimeAxisWidget::setAlignmentTarget(QWidget * target) {
    _alignment_target = target;
    update();
}

void RelativeTimeAxisWidget::setAxisMapping(CorePlotting::AxisMapping mapping) {
    _axis_mapping = std::move(mapping);
    update();
}

void RelativeTimeAxisWidget::clearAxisMapping() {
    _axis_mapping.reset();
    update();
}

CorePlotting::AxisMapping const * RelativeTimeAxisWidget::axisMapping() const {
    if (_axis_mapping.has_value()) {
        return &_axis_mapping.value();
    }
    return nullptr;
}

QSize RelativeTimeAxisWidget::sizeHint() const {
    return QSize(200, kAxisHeight);
}

void RelativeTimeAxisWidget::paintEvent(QPaintEvent * /* event */) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    // Background
    painter.fillRect(rect(), QColor(30, 30, 30));

    if (!_view_state_getter) {
        return;
    }

    auto const view_state = _view_state_getter();

    if (!view_state.data_bounds_valid || view_state.viewport_width <= 0) {
        return;
    }

    // Get visible world bounds using CorePlotting function
    auto const visible_bounds = CorePlotting::calculateVisibleWorldBounds(view_state);
    auto const visible_min = static_cast<double>(visible_bounds.min_x);
    auto const visible_max = static_cast<double>(visible_bounds.max_x);
    double zoomed_range = visible_max - visible_min;

    // Compute alignment offset so tick marks align with the OpenGL canvas
    int const offset = alignmentOffset();

    // Draw axis line at top (only over the aligned plot area)
    painter.setPen(QPen(QColor(150, 150, 150), 1));
    painter.drawLine(offset, 0, offset + view_state.viewport_width, 0);

    // Compute nice tick interval
    double tick_interval = computeTickInterval(zoomed_range);

    // Find first tick position
    double const first_tick = std::ceil(visible_min / tick_interval) * tick_interval;
    int const tick_steps = (first_tick <= visible_max)
                                   ? static_cast<int>(std::ceil((visible_max - first_tick) / tick_interval)) + 1
                                   : 0;

    // Draw ticks and labels
    QFont font = painter.font();
    font.setPointSize(8);
    painter.setFont(font);

    for (int i = 0; i < tick_steps; ++i) {
        double const t = first_tick + static_cast<double>(i) * tick_interval;
        if (t > visible_max) {
            break;
        }
        int px = timeToPixelX(t, view_state);

        // Check if this is a major tick (at wider intervals) or at zero
        bool is_zero = std::abs(t) < tick_interval * 0.01;
        bool is_major = std::fmod(std::abs(t), tick_interval * 5) < tick_interval * 0.01 || is_zero;

        // Draw tick
        int tick_h = is_major ? kMajorTickHeight : kTickHeight;

        if (is_zero) {
            // Zero line - highlighted
            painter.setPen(QPen(QColor(255, 100, 100), 2));
        } else if (is_major) {
            painter.setPen(QPen(QColor(180, 180, 180), 1));
        } else {
            painter.setPen(QPen(QColor(100, 100, 100), 1));
        }

        painter.drawLine(px, 0, px, tick_h);

        // Draw label for major ticks
        if (is_major || is_zero) {
            QString label;
            if (_axis_mapping.has_value() && _axis_mapping->isValid()) {
                // Use AxisMapping: world → domain → label
                label = QString::fromStdString(_axis_mapping->label(t));
            } else {
                // Default: relative time formatting
                if (is_zero) {
                    label = "0";
                } else if (t > 0) {
                    label = QString("+%1").arg(static_cast<int>(t));
                } else {
                    label = QString::number(static_cast<int>(t));
                }
            }

            painter.setPen(is_zero ? QColor(255, 100, 100) : QColor(180, 180, 180));

            QRect label_rect(px - 30, kLabelOffset, 60, 15);
            painter.drawText(label_rect, Qt::AlignCenter, label);
        }
    }

    // Draw extent labels at edges (showing actual bounds)
    painter.setPen(QColor(100, 150, 200));
    font.setPointSize(7);
    painter.setFont(font);

    QString min_label;
    QString max_label;
    if (_axis_mapping.has_value() && _axis_mapping->isValid()) {
        min_label = QString("min: %1").arg(
                QString::fromStdString(_axis_mapping->formatLabel(
                        _axis_mapping->worldToDomain(static_cast<double>(view_state.data_bounds.min_x)))));
        max_label = QString("max: %1").arg(
                QString::fromStdString(_axis_mapping->formatLabel(
                        _axis_mapping->worldToDomain(static_cast<double>(view_state.data_bounds.max_x)))));
    } else {
        min_label = QString("min: %1").arg(static_cast<int>(view_state.data_bounds.min_x));
        max_label = QString("max: %1").arg(static_cast<int>(view_state.data_bounds.max_x));
    }

    QRect min_rect(offset + 2, kAxisHeight - 12, 60, 12);
    QRect max_rect(offset + view_state.viewport_width - 62, kAxisHeight - 12, 60, 12);

    painter.drawText(min_rect, Qt::AlignLeft | Qt::AlignVCenter, min_label);
    painter.drawText(max_rect, Qt::AlignRight | Qt::AlignVCenter, max_label);
}

double RelativeTimeAxisWidget::computeTickInterval(double range) const {
    // Aim for roughly 5-10 ticks
    double target_ticks = 7.0;
    double raw_interval = range / target_ticks;

    // Round to nice number (1, 2, 5, 10, 20, 50, 100, ...)
    double magnitude = std::pow(10.0, std::floor(std::log10(raw_interval)));
    double normalized = raw_interval / magnitude;

    double nice;
    if (normalized < 1.5) {
        nice = 1.0;
    } else if (normalized < 3.5) {
        nice = 2.0;
    } else if (normalized < 7.5) {
        nice = 5.0;
    } else {
        nice = 10.0;
    }

    return nice * magnitude;
}

int RelativeTimeAxisWidget::alignmentOffset() const {
    if (!_alignment_target) {
        return 0;
    }
    // Compute horizontal distance from our left edge to the target's left edge
    QPoint const target_origin = _alignment_target->mapToGlobal(QPoint(0, 0));
    QPoint const our_origin = mapToGlobal(QPoint(0, 0));
    return target_origin.x() - our_origin.x();
}

int RelativeTimeAxisWidget::timeToPixelX(double time, CorePlotting::ViewState const & view_state) const {
    if (!view_state.data_bounds_valid || view_state.viewport_width <= 0) {
        return 0;
    }

    // worldToScreen returns a position in the target widget's coordinate space.
    // Shift by the alignment offset so it maps to our coordinate space.
    auto const screen_pos = CorePlotting::worldToScreen(view_state, static_cast<float>(time), 0.0f);
    return static_cast<int>(screen_pos.x) + alignmentOffset();
}
