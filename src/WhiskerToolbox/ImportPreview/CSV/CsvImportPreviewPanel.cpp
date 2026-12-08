/**
 * @file CsvImportPreviewPanel.cpp
 * @brief Lightweight first-N-lines CSV discovery panel implementation.
 */

#include "CsvImportPreviewPanel.hpp"

#include "ImportPreview/ImportPreviewRegistry.hpp"

#include <QAction>
#include <QBrush>
#include <QColor>
#include <QFile>
#include <QFont>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QStringList>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextStream>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace ImportPreview {

namespace {

constexpr std::array<std::array<int, 4>, 6> kRolePaletteRgba = {{
        {{66, 133, 244, 42}},// Blue
        {{52, 168, 83, 42}}, // Green
        {{251, 188, 5, 48}}, // Amber
        {{171, 71, 188, 42}},// Purple
        {{0, 172, 193, 42}}, // Teal
        {{234, 67, 53, 40}}, // Coral
}};

[[nodiscard]] QString formatFileSize(qint64 bytes) {
    if (bytes < 1024) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    if (bytes < 1024LL * 1024LL) {
        return QStringLiteral("%1 KB").arg(static_cast<double>(bytes) / 1024.0, 0, 'f', 1);
    }
    return QStringLiteral("%1 MB").arg(static_cast<double>(bytes) / (1024.0 * 1024.0), 0, 'f', 2);
}

[[nodiscard]] QString displayDelimiter(QString const & delim) {
    if (delim == QStringLiteral("\t")) {
        return QStringLiteral("Tab (\\t)");
    }
    if (delim == QStringLiteral(" ")) {
        return QStringLiteral("Space");
    }
    return QStringLiteral("\"%1\"").arg(delim);
}

[[nodiscard]] QString decodeDelimiter(std::string const & raw) {
    if (raw == "\\t" || raw == "tab" || raw == "TAB") {
        return QStringLiteral("\t");
    }
    if (raw == "space" || raw == "SPACE") {
        return QStringLiteral(" ");
    }
    return raw.empty() ? QStringLiteral(",") : QString::fromStdString(raw);
}

[[nodiscard]] QString shortRoleLabel(ParameterFieldDescriptor const & field) {
    std::string const & name = field.name;
    if (name == "frame_column") {
        return QStringLiteral("Frame");
    }
    if (name == "time_column") {
        return QStringLiteral("Time");
    }
    if (name == "x_column") {
        return QStringLiteral("X");
    }
    if (name == "y_column") {
        return QStringLiteral("Y");
    }
    if (name == "data_column") {
        return QStringLiteral("Data");
    }
    if (name == "event_column") {
        return QStringLiteral("Event");
    }
    if (name == "identifier_column") {
        return QStringLiteral("ID");
    }
    if (name == "start_column") {
        return QStringLiteral("Start");
    }
    if (name == "end_column") {
        return QStringLiteral("End");
    }
    return field.display_name.empty() ? QString::fromStdString(name)
                                      : QString::fromStdString(field.display_name);
}

[[nodiscard]] bool isColumnIndexField(ParameterFieldDescriptor const & field) {
    if (field.type_name != "int" && field.type_name != "int64_t" &&
        field.type_name != "uint64_t" && field.type_name != "size_t") {
        return false;
    }
    constexpr std::string_view kSuffix = "_column";
    return field.name.size() > kSuffix.size() && field.name.ends_with(kSuffix);
}

[[nodiscard]] QStringList splitCsvLine(QString const & line, QString const & delimiter) {
    QStringList fields;
    if (delimiter.isEmpty()) {
        fields.append(line.trimmed());
        return fields;
    }

    QString current;
    bool in_quotes = false;
    qsizetype i = 0;
    auto const len = line.length();
    auto const delim_len = delimiter.length();

    while (i < len) {
        if (in_quotes) {
            if (line[i] == QLatin1Char('"')) {
                if (i + 1 < len && line[i + 1] == QLatin1Char('"')) {
                    current += QLatin1Char('"');
                    i += 2;
                } else {
                    in_quotes = false;
                    ++i;
                }
            } else {
                current += line[i++];
            }
        } else if (line[i] == QLatin1Char('"')) {
            in_quotes = true;
            ++i;
        } else if (line.mid(i, delim_len) == delimiter) {
            fields.append(current.trimmed());
            current.clear();
            i += delim_len;
        } else {
            current += line[i++];
        }
    }
    fields.append(current.trimmed());
    return fields;
}

}// namespace

void registerCsvPreviewPanel() {
    ImportPreviewRegistry::instance().registerPanel(
            "csv",
            {"csv", "dlc_csv", "csv_binary_state", "multi_column_binary"},
            [](QWidget * parent) -> IImportPreviewPanel * {
                return new CsvImportPreviewPanel(parent);
            });
}

CsvImportPreviewPanel::CsvImportPreviewPanel(QWidget * parent)
    : IImportPreviewPanel(parent) {
    _buildUi();
}

void CsvImportPreviewPanel::_buildUi() {
    auto * layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    _metadata_label = new QLabel(tr("No CSV file selected"), this);
    _metadata_label->setObjectName(QStringLiteral("csvMetadataLabel"));
    _metadata_label->setWordWrap(true);
    layout->addWidget(_metadata_label);

    _hint_label = new QLabel(this);
    _hint_label->setObjectName(QStringLiteral("csvHintLabel"));
    _hint_label->setWordWrap(true);
    _hint_label->setVisible(false);
    layout->addWidget(_hint_label);

    _table = new QTableWidget(this);
    _table->setObjectName(QStringLiteral("csvPreviewTable"));
    _table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    _table->setSelectionBehavior(QAbstractItemView::SelectColumns);
    _table->setAlternatingRowColors(true);
    _table->horizontalHeader()->setContextMenuPolicy(Qt::CustomContextMenu);
    _table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    _table->horizontalHeader()->setDefaultSectionSize(110);
    _table->horizontalHeader()->setStretchLastSection(true);
    layout->addWidget(_table, /*stretch=*/1);

    connect(_table->horizontalHeader(), &QHeaderView::customContextMenuRequested,
            this, &CsvImportPreviewPanel::_onHeaderContextMenuRequested);
}

QString CsvImportPreviewPanel::metadataText() const {
    return _metadata_label ? _metadata_label->text() : QString{};
}

void CsvImportPreviewPanel::updatePreview(std::string const & filepath,
                                          DM_DataType /*data_type*/,
                                          std::string const & format,
                                          ParameterSchema const & schema,
                                          nlohmann::json const & format_options) {
    if (filepath.empty()) {
        clearPreview();
        return;
    }

    // 1. Determine delimiter & header lines from format_options
    QString delimiter = QStringLiteral(",");
    int header_lines = 0;
    bool use_first_header_as_names = false;

    if (format == "dlc_csv") {
        delimiter = QStringLiteral(",");
        header_lines = 3;
    } else {
        if (format_options.contains("delimiter") && format_options["delimiter"].is_string()) {
            delimiter = decodeDelimiter(format_options["delimiter"].get<std::string>());
        } else if (format == "csv_binary_state" || format == "multi_column_binary") {
            delimiter = QStringLiteral("\t");
        }

        if (format_options.contains("header_lines_to_skip") &&
            format_options["header_lines_to_skip"].is_number_integer()) {
            header_lines = std::max(0, format_options["header_lines_to_skip"].get<int>());
        } else if (format_options.contains("has_header") &&
                   format_options["has_header"].is_boolean()) {
            use_first_header_as_names = format_options["has_header"].get<bool>();
            header_lines = use_first_header_as_names ? 1 : 0;
        }
    }

    // 2. Extract schema-driven column role map
    _active_column_fields.clear();
    for (auto const & field: schema.fields) {
        if (isColumnIndexField(field)) {
            _active_column_fields.push_back(ColumnFieldEntry{
                    .field_name = field.name,
                    .role_label = shortRoleLabel(field),
                    .allows_unset = (field.min_value.has_value() && *field.min_value < 0.0) ||
                                    field.name == "identifier_column"});
        }
    }

    std::map<int, QString> column_roles;
    bool const single_col_analog =
            format_options.contains("single_column_format") &&
            format_options["single_column_format"].is_boolean() &&
            format_options["single_column_format"].get<bool>();

    if (single_col_analog) {
        column_roles[0] = QStringLiteral("Data");
    } else {
        for (auto const & entry: _active_column_fields) {
            auto const it = format_options.find(entry.field_name);
            if (it != format_options.end() && it->is_number_integer()) {
                int const col_idx = it->get<int>();
                if (col_idx >= 0) {
                    auto [pos, inserted] = column_roles.emplace(col_idx, entry.role_label);
                    if (!inserted) {
                        pos->second += QStringLiteral(" / ") + entry.role_label;
                    }
                }
            }
        }
    }

    // 3. Read only header + first kMaxPreviewRows lines from disk (instant even on huge files)
    QFile file(QString::fromStdString(filepath));
    if (!file.exists()) {
        _table->clear();
        _table->setRowCount(0);
        _table->setColumnCount(0);
        _metadata_label->setText(tr("\u2717 File not found: %1").arg(QString::fromStdString(filepath)));
        _hint_label->setVisible(false);
        return;
    }
    qint64 const file_size = file.size();
    if (file_size == 0 || !file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        _table->clear();
        _table->setRowCount(0);
        _table->setColumnCount(0);
        _metadata_label->setText(file_size == 0 ? tr("\u2717 File is empty")
                                                : tr("\u2717 Cannot open file"));
        _hint_label->setVisible(false);
        return;
    }

    QTextStream stream(&file);
    QStringList header_names;
    int skipped = 0;
    while (skipped < header_lines && !stream.atEnd()) {
        QString const line = stream.readLine();
        if (skipped == 0 && use_first_header_as_names) {
            header_names = splitCsvLine(line, delimiter);
        }
        ++skipped;
    }

    std::vector<QStringList> rows;
    rows.reserve(kMaxPreviewRows);
    int num_cols = static_cast<int>(header_names.size());
    bool truncated = false;

    while (!stream.atEnd()) {
        if (static_cast<int>(rows.size()) >= kMaxPreviewRows) {
            truncated = true;
            break;
        }
        QString const line = stream.readLine();
        if (line.isNull()) {
            break;
        }
        auto fields = splitCsvLine(line, delimiter);
        num_cols = std::max(num_cols, static_cast<int>(fields.size()));
        rows.push_back(std::move(fields));
    }
    file.close();

    num_cols = std::min(num_cols, kMaxPreviewCols);

    // 4. Populate QTableWidget with role badges, tinting, and unused-column dimming
    _table->setUpdatesEnabled(false);
    _table->clear();
    _table->setRowCount(static_cast<int>(rows.size()));
    _table->setColumnCount(num_cols);

    // Precompute pastel brush per mapped column
    std::map<int, QBrush> role_brushes;
    int color_slot = 0;
    for (auto const & [col_idx, role_name]: column_roles) {
        (void) role_name;
        auto const & rgba = kRolePaletteRgba[static_cast<size_t>(color_slot) % kRolePaletteRgba.size()];
        role_brushes.emplace(col_idx, QBrush(QColor(rgba[0], rgba[1], rgba[2], rgba[3])));
        ++color_slot;
    }
    QBrush const muted_fg(QColor(145, 145, 145));

    for (int c = 0; c < num_cols; ++c) {
        QString const base_name = (c < header_names.size() && !header_names[c].isEmpty())
                                          ? header_names[c]
                                          : QStringLiteral("Col%1").arg(c);
        auto const role_it = column_roles.find(c);
        QString const title = (role_it != column_roles.end())
                                      ? QStringLiteral("%1 [%2]").arg(base_name, role_it->second)
                                      : base_name;

        auto * hdr_item = new QTableWidgetItem(title);
        if (role_it != column_roles.end()) {
            QFont bold_font;
            bold_font.setBold(true);
            hdr_item->setFont(bold_font);
            hdr_item->setBackground(role_brushes[c]);
            hdr_item->setToolTip(tr("Column %1 (%2): assigned as %3\nRight-click to reassign.")
                                         .arg(c)
                                         .arg(base_name, role_it->second));
        } else if (!column_roles.empty()) {
            hdr_item->setToolTip(
                    tr("Column %1 (%2): unused by current mapping\nRight-click to assign.")
                            .arg(c)
                            .arg(base_name));
        }
        _table->setHorizontalHeaderItem(c, hdr_item);
    }

    for (int r = 0; std::cmp_less(r, rows.size()); ++r) {
        _table->setVerticalHeaderItem(r, new QTableWidgetItem(QString::number(r)));
        auto const & fields = rows[static_cast<size_t>(r)];
        for (int c = 0; c < num_cols; ++c) {
            auto * item = new QTableWidgetItem(c < fields.size() ? fields[c] : QString{});
            if (auto const brush_it = role_brushes.find(c); brush_it != role_brushes.end()) {
                item->setBackground(brush_it->second);
            } else if (!column_roles.empty()) {
                item->setForeground(muted_fg);
            }
            _table->setItem(r, c, item);
        }
    }
    _table->setUpdatesEnabled(true);

    QString const row_summary = truncated ? tr("first %1 rows shown").arg(rows.size())
                                          : tr("%1 row(s)").arg(rows.size());
    _metadata_label->setText(
            tr("Size: %1  |  Preview: %2 (%3 header)  |  Columns: %4  |  Delimiter: %5")
                    .arg(formatFileSize(file_size))
                    .arg(row_summary)
                    .arg(header_lines)
                    .arg(num_cols)
                    .arg(displayDelimiter(delimiter)));

    if (!_active_column_fields.empty() && !single_col_analog) {
        _hint_label->setText(
                tr("Showing file head for column/delimiter discovery (right-click a header to assign). "
                   "Click \"Test Parameters\" to inspect the parsed data object."));
        _hint_label->setVisible(true);
    } else if (single_col_analog) {
        _hint_label->setText(
                tr("Single-column mode: column 0 is loaded as analog values (row index = sample index)."));
        _hint_label->setVisible(true);
    } else {
        _hint_label->setVisible(false);
    }
}

void CsvImportPreviewPanel::clearPreview() {
    _active_column_fields.clear();
    _table->clear();
    _table->setRowCount(0);
    _table->setColumnCount(0);
    _metadata_label->setText(tr("No CSV file selected"));
    _hint_label->setVisible(false);
}

void CsvImportPreviewPanel::assignColumnField(std::string const & field_name, int column_index) {
    emit suggestedParametersChanged(nlohmann::json{{field_name, column_index}});
}

void CsvImportPreviewPanel::_onHeaderContextMenuRequested(QPoint const & pos) {
    if (_active_column_fields.empty() || _table->columnCount() == 0) {
        return;
    }

    int const col = _table->horizontalHeader()->logicalIndexAt(pos);
    if (col < 0 || col >= _table->columnCount()) {
        return;
    }

    QMenu menu(this);
    for (auto const & entry: _active_column_fields) {
        QAction const * assign = menu.addAction(
                tr("Assign Col %1 as %2").arg(col).arg(entry.role_label));
        std::string const field_name = entry.field_name;
        connect(assign, &QAction::triggered, this, [this, field_name, col]() {
            assignColumnField(field_name, col);
        });

        if (entry.allows_unset) {
            QAction const * unset = menu.addAction(tr("Clear %1 (-1)").arg(entry.role_label));
            connect(unset, &QAction::triggered, this, [this, field_name]() {
                assignColumnField(field_name, -1);
            });
        }
    }

    menu.exec(_table->horizontalHeader()->mapToGlobal(pos));
}

}// namespace ImportPreview
