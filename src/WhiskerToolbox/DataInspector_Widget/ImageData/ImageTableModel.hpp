/**
 * @file ImageTableModel.hpp
 * @brief Qt table model presenting per-frame indices and identifiers from a `MediaData` container.
 *
 * Snapshots frame indices and `MediaData::GetFrameID()` labels into an internal row vector so
 * `QTableView` renders frame listings without retaining a live pointer to the media container.
 *
 * @note Owns only the copied display rows (`_display_data`); does not own, observe, or decode
 *       pixel buffers from the inspected `MediaData`.
 */

#ifndef NEURALYZER_V2_IMAGETABLEMODEL_HPP
#define NEURALYZER_V2_IMAGETABLEMODEL_HPP

#include <QAbstractTableModel>

#include <string>
#include <vector>

class MediaData;

struct ImageTableRow {
    int frame_index;
    std::string filename;
};

/**
 * @brief Two-column (`Frame`, `Filename`) Qt table model for inspecting `MediaData` frames.
 */
class ImageTableModel : public QAbstractTableModel {
    Q_OBJECT

public:
    explicit ImageTableModel(QObject * parent = nullptr);

    /**
     * @brief Populate the table model with frame indices and identifiers from @p mediaData.
     *
     * Copies `[0, getTotalFrameCount())` indices and `GetFrameID()` strings into internal row
     * storage and resets the Qt model. Passing `nullptr` clears all rows.
     *
     * @param mediaData Non-owning pointer to the `MediaData` container to inspect (may be
     *                  `nullptr`). Only needs to remain valid for the duration of this call;
     *                  never stored by the model.
     */
    void setImages(MediaData const * mediaData);

    [[nodiscard]] int rowCount(QModelIndex const & parent = QModelIndex()) const override;
    [[nodiscard]] int columnCount(QModelIndex const & parent = QModelIndex()) const override;

    [[nodiscard]] QVariant data(QModelIndex const & index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

    [[nodiscard]] int getFrameForRow(int row) const;

private:
    std::vector<ImageTableRow> _display_data;
};

#endif// NEURALYZER_V2_IMAGETABLEMODEL_HPP
