/**
 * @file whiskertoolbox_qt_pch.hpp
 * @brief Precompiled header for Qt6 widget libraries in WhiskerToolbox.
 *
 * Extends the main project STL PCH with the highest-frequency Qt6 Core, Gui,
 * and Widgets headers. Shared via CMake REUSE_FROM across Qt6::Widgets targets
 * in src/WhiskerToolbox/ (see cmake/EnablePCH.cmake).
 *
 * Deliberately excludes:
 *   - Qt6::OpenGLWidgets / Qt6::Concurrent / Qt6::Test headers (only used by a
 *     subset of targets; keeping the PCH host linked solely to Qt6::Widgets
 *     preserves macro compatibility with every consumer).
 *   - Any target whose translation units include Python.h / pybind11 or
 *     LibTorch headers before Qt (due to Qt's `#define slots Q_SLOTS` macro)
 *     must keep using `enable_whiskertoolbox_shared_pch` instead.
 */

#ifndef WHISKERTOOLBOX_QT_PCH_HPP
#define WHISKERTOOLBOX_QT_PCH_HPP

// ── Project PCH (STL) ────────────────────────────────────────────────
#include "../whiskertoolbox_pch.hpp"

// ── Qt6 Core ─────────────────────────────────────────────────────────
#include <QAbstractTableModel>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QUuid>
#include <QVariant>

// ── Qt6 Gui ──────────────────────────────────────────────────────────
#include <QAction>
#include <QColor>
#include <QIcon>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QShowEvent>
#include <QWheelEvent>

// ── Qt6 Widgets ──────────────────────────────────────────────────────
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTableView>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QWidget>

#endif// WHISKERTOOLBOX_QT_PCH_HPP
