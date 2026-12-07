#ifndef BASE_DATA_VIEW_HPP
#define BASE_DATA_VIEW_HPP

/**
 * @file BaseDataView.hpp
 * @brief Base class for type-specific data view widgets
 * 
 * BaseDataView provides common functionality shared by all type-specific
 * view widgets. It implements the IDataView interface and provides:
 * 
 * - DataManager access
 * - Common signal (frameSelected) for navigation
 * - Active key management
 * 
 * ## Usage
 * Concrete views inherit from BaseDataView and implement:
 * - setActiveKey() - Set up data-specific callbacks and UI
 * - updateView() - Refresh UI when data changes
 * - getDataType() - Return the handled DM_DataType
 * - getTypeName() - Return display name
 * 
 * @see IDataView for the interface
 */

#include "IDataView.hpp"

#include "TimeFrame/TimeFrame.hpp"// For TimePosition

#include <QWidget>

#include <memory>
#include <string>
#include <type_traits>
#include <variant>

class DataManager;

/**
 * @brief Base implementation for type-specific data view widgets
 * 
 * Provides common infrastructure for all view widgets including
 * optional DataManager access, detached data-object mode, and
 * frame selection signaling.
 */
class BaseDataView : public QWidget, public IDataView {
    Q_OBJECT

public:
    /**
     * @brief Construct the base data view
     * @param data_manager Optional shared DataManager for key-backed access (may be nullptr for detached previews)
     * @param parent Parent widget
     */
    explicit BaseDataView(
            std::shared_ptr<DataManager> data_manager = nullptr,
            QWidget * parent = nullptr);

    ~BaseDataView() override;

    // =========================================================================
    // IDataView Interface (partial implementation)
    // =========================================================================

    /**
     * @brief Get the current active DataManager key
     * @return The currently displayed key, or empty string when detached/unset
     */
    [[nodiscard]] std::string getActiveKey() const override { return _active_key; }

    /**
     * @brief Check whether this view is currently displaying a detached data object
     */
    [[nodiscard]] bool isDetached() const override { return _is_detached; }

    /**
     * @brief Get the display label for the currently shown data (key name or detached label)
     */
    [[nodiscard]] std::string const & displayLabel() const { return _display_label; }

    /**
     * @brief Convenience wrapper converting any compatible std::variant (such as
     *        LoadedDataVariant or DataTypeVariant) into DataViewObjectVariant.
     */
    template<typename... Ts>
    void setDataObjectFromVariant(std::variant<Ts...> const & variant,
                                  std::string const & label = {}) {
        std::visit(
                [this, &label](auto const & ptr) {
                    using PtrT = std::decay_t<decltype(ptr)>;
                    if constexpr (std::is_constructible_v<DataViewObjectVariant, PtrT>) {
                        setDataObject(DataViewObjectVariant{ptr}, label);
                    } else {
                        setDataObject(std::monostate{}, label);
                    }
                },
                variant);
    }

signals:
    /**
     * @brief Emitted when user selects a frame to navigate to
     * @param position Time position to navigate to
     * 
     * Connect this to the main application's frame navigation to allow
     * users to jump to specific frames from the view.
     */
    void frameSelected(TimePosition position);

protected:
    /**
     * @brief Get the DataManager (may be nullptr in detached preview mode)
     * @return Shared pointer to DataManager, or nullptr
     */
    [[nodiscard]] std::shared_ptr<DataManager> dataManager() const { return _data_manager; }

    std::string _active_key;
    std::string _display_label;
    bool _is_detached{false};

private:
    std::shared_ptr<DataManager> _data_manager;
};

#endif// BASE_DATA_VIEW_HPP
