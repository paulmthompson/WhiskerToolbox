#ifndef DATA_VIEWS_UTILS_HPP
#define DATA_VIEWS_UTILS_HPP

/**
 * @file DataViewUtils.hpp
 * @brief Lightweight DataManager helper utilities for DataViews widgets
 *
 * Self-contained helpers for DataManager callback cleanup and Move/Copy
 * context menus used by DataViews table views, avoiding transitive coupling
 * to DataManager_Widget or MediaExport.
 */

#include "DataManager/DataManager.hpp"

#include <QAction>
#include <QMenu>
#include <QObject>
#include <QString>

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace DataViews {

/**
 * @brief Safely remove a DataManager callback if valid and reset callback_id to -1.
 * @param data_manager Non-owning pointer to DataManager (may be nullptr in detached mode)
 * @param active_key Key the callback was registered on
 * @param callback_id Reference to callback ID; reset to -1 on successful removal or null manager
 */
inline bool removeCallback(DataManager * data_manager,
                           std::string const & active_key,
                           int & callback_id) {
    if (callback_id == -1) {
        return false;
    }
    if (!data_manager || active_key.empty()) {
        callback_id = -1;
        return false;
    }
    bool const success = data_manager->removeCallbackFromData(active_key, callback_id);
    if (success) {
        callback_id = -1;
        return true;
    }
    return false;
}

template<typename T>
inline QMenu * createMoveSubmenu(QMenu * parent_menu,
                                 DataManager * data_manager,
                                 std::string const & active_key,
                                 std::function<void(std::string const &)> const & move_callback) {
    if (!data_manager || !parent_menu) {
        return nullptr;
    }

    auto const keys = data_manager->getKeys<T>();
    std::vector<std::string> valid_targets;
    for (auto const & key: keys) {
        if (key != active_key) {
            valid_targets.push_back(key);
        }
    }

    if (valid_targets.empty()) {
        return nullptr;
    }

    QMenu * move_submenu = parent_menu->addMenu(QStringLiteral("Move To"));
    for (auto const & target_key: valid_targets) {
        QAction * action = move_submenu->addAction(QString::fromStdString(target_key));
        QObject::connect(action, &QAction::triggered, [move_callback, target_key]() {
            move_callback(target_key);
        });
    }
    return move_submenu;
}

template<typename T>
inline QMenu * createCopySubmenu(QMenu * parent_menu,
                                 DataManager * data_manager,
                                 std::string const & active_key,
                                 std::function<void(std::string const &)> const & copy_callback) {
    if (!data_manager || !parent_menu) {
        return nullptr;
    }

    auto const keys = data_manager->getKeys<T>();
    std::vector<std::string> valid_targets;
    for (auto const & key: keys) {
        if (key != active_key) {
            valid_targets.push_back(key);
        }
    }

    if (valid_targets.empty()) {
        return nullptr;
    }

    QMenu * copy_submenu = parent_menu->addMenu(QStringLiteral("Copy To"));
    for (auto const & target_key: valid_targets) {
        QAction * action = copy_submenu->addAction(QString::fromStdString(target_key));
        QObject::connect(action, &QAction::triggered, [copy_callback, target_key]() {
            copy_callback(target_key);
        });
    }
    return copy_submenu;
}

template<typename T>
inline std::pair<QMenu *, QMenu *> addMoveCopySubmenus(
        QMenu * context_menu,
        DataManager * data_manager,
        std::string const & active_key,
        std::function<void(std::string const &)> const & move_callback,
        std::function<void(std::string const &)> const & copy_callback) {
    QMenu * move_submenu = createMoveSubmenu<T>(context_menu, data_manager, active_key, move_callback);
    QMenu * copy_submenu = createCopySubmenu<T>(context_menu, data_manager, active_key, copy_callback);
    return std::make_pair(move_submenu, copy_submenu);
}

}// namespace DataViews

#endif// DATA_VIEWS_UTILS_HPP
