#ifndef IDATA_VIEW_HPP
#define IDATA_VIEW_HPP

/**
 * @file IDataView.hpp
 * @brief Interface for type-specific data view widgets
 * 
 * IDataView defines the common interface that all type-specific view
 * widgets must implement. View widgets are displayed in the Center zone
 * of the DataInspector and provide data tables and visualizations.
 * 
 * ## Responsibilities
 * - Display data in tabular or visual format
 * - Provide frame selection capability
 * - Respond to data changes
 * 
 * ## Lifecycle
 * View widgets share the same DataInspectorState as their corresponding
 * Properties widgets. When the inspected data key changes:
 * 1. setActiveKey() is called with the new key
 * 2. Data callbacks are set up (if needed)
 * 3. updateView() refreshes the display
 * 
 * @see ViewFactory for creating view widgets
 * @see DataInspectorViewWidget for usage
 */

#include "DataTypeEnum/DM_DataType.hpp"

#include <QString>

#include <memory>
#include <string>
#include <variant>

class AnalogTimeSeries;
class DigitalEventSeries;
class DigitalIntervalSeries;
class ImageData;
class LineData;
class MaskData;
class MediaData;
class PointData;
class TensorData;
class TimeFrame;

/**
 * @brief Variant of detached data objects that any IDataView can display directly
 *        without registering them in a DataManager.
 *
 * std::monostate clears the view.
 */
using DataViewObjectVariant = std::variant<
        std::monostate,
        std::shared_ptr<LineData>,
        std::shared_ptr<PointData>,
        std::shared_ptr<MaskData>,
        std::shared_ptr<ImageData>,
        std::shared_ptr<MediaData>,
        std::shared_ptr<AnalogTimeSeries>,
        std::shared_ptr<DigitalEventSeries>,
        std::shared_ptr<DigitalIntervalSeries>,
        std::shared_ptr<TensorData>,
        std::shared_ptr<TimeFrame>>;

/**
 * @brief Interface for type-specific data view widgets
 * 
 * All data view widgets must implement this interface to work with
 * DataInspectorViewWidget and detached preview hosts (such as DataImportViewWidget).
 */
class IDataView {
public:
    virtual ~IDataView() = default;

    // =========================================================================
    // Core Interface
    // =========================================================================

    /**
     * @brief Set the active data key to display from DataManager
     * @param key The data key in DataManager
     * 
     * This method should:
     * 1. Remove callbacks from any previously active data and clear any detached data object
     * 2. Store the new key
     * 3. Set up callbacks on the new data (if DataManager is present)
     * 4. Update the view to show the new data
     */
    virtual void setActiveKey(std::string const & key) = 0;

    /**
     * @brief Bind directly to a detached/temporary data object (no DataManager required)
     * @param data Variant holding a shared_ptr to the data object, or std::monostate to clear
     * @param label Optional display label (e.g., filename or batch channel name)
     *
     * Removes any DataManager callbacks, clears the active key, and renders the
     * provided object directly. Supports temporary dry-run results as well as
     * partial or lazy/disk-backed data objects.
     */
    void setDataObject(DataViewObjectVariant const & data,
                       std::string const & label = {}) {
        setDataObjectImpl(data, label);
    }

    /**
     * @brief Check whether this view is currently displaying a detached data object
     *        set via setDataObject() rather than a DataManager key.
     */
    [[nodiscard]] virtual bool isDetached() const = 0;

    /**
     * @brief Remove all callbacks from the currently active data
     * 
     * Called when the view is being destroyed or when switching to
     * a different data key. Must clean up any registered observers.
     */
    virtual void removeCallbacks() = 0;

    /**
     * @brief Update the view to reflect current data state
     * 
     * Called when the underlying data has changed. Should refresh
     * all UI elements (tables, visualizations, etc.) to show current data.
     */
    virtual void updateView() = 0;

    // =========================================================================
    // Type Information
    // =========================================================================

    /**
     * @brief Get the data type this view handles
     * @return The DM_DataType enum value
     */
    [[nodiscard]] virtual DM_DataType getDataType() const = 0;

    /**
     * @brief Get a human-readable name for this view type
     * @return Display name (e.g., "Point Table", "Line Table", "Mask Table")
     */
    [[nodiscard]] virtual QString getTypeName() const = 0;

    /**
     * @brief Get the current active data key
     * @return The currently displayed DataManager key, or empty string if detached/none
     */
    [[nodiscard]] virtual std::string getActiveKey() const = 0;

protected:
    /// Concrete implementation hook invoked by setDataObject()
    virtual void setDataObjectImpl(DataViewObjectVariant const & data,
                                   std::string const & label) = 0;
};

#endif// IDATA_VIEW_HPP
