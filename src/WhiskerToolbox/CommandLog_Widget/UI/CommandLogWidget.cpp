/**
 * @file CommandLogWidget.cpp
 * @brief Implementation of the Command Log dock widget
 */

#include "CommandLogWidget.hpp"

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/CommandDispatcher.hpp"
#include "Commands/Core/CommandRecorder.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/register_core_commands.hpp"

#include <nlohmann/json.hpp>
#include <rfl/json.hpp>

#include <QApplication>
#include <QClipboard>
#include <QFileDialog>
#include <QGridLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

CommandLogWidget::CommandLogWidget(commands::CommandRecorder * recorder,
                                   std::shared_ptr<DataManager> data_manager,
                                   QWidget * parent,
                                   commands::CommandDispatcher * dispatcher)
    : QWidget(parent),
      _recorder(recorder),
      _data_manager(std::move(data_manager)),
      _dispatcher(dispatcher) {
    auto * layout = new QVBoxLayout(this);

    // Title
    auto * title = new QLabel(QStringLiteral("Command Log"), this);
    title->setAlignment(Qt::AlignCenter);
    auto title_font = title->font();
    title_font.setBold(true);
    title_font.setPointSize(title_font.pointSize() + 1);
    title->setFont(title_font);
    layout->addWidget(title);

    // Command count label
    _count_label = new QLabel(QStringLiteral("0 commands recorded"), this);
    _count_label->setAlignment(Qt::AlignCenter);
    layout->addWidget(_count_label);

    // Command list
    _command_list = new QListWidget(this);
    _command_list->setAlternatingRowColors(true);
    layout->addWidget(_command_list);

    // Buttons (2x2 grid for compact dock layout)
    auto * button_layout = new QGridLayout();

    _copy_btn = new QPushButton(QStringLiteral("Copy as JSON"), this);
    _copy_btn->setToolTip(QStringLiteral("Copy recorded commands as a CommandSequenceDescriptor JSON to clipboard"));
    button_layout->addWidget(_copy_btn, 0, 0);

    _save_btn = new QPushButton(QStringLiteral("Save JSON..."), this);
    _save_btn->setToolTip(QStringLiteral("Save recorded commands as a portable JSON file (relativizing paths inside the target folder)"));
    button_layout->addWidget(_save_btn, 0, 1);

    _replay_btn = new QPushButton(QStringLiteral("Replay JSON..."), this);
    _replay_btn->setToolTip(QStringLiteral("Load and execute a saved CommandSequenceDescriptor JSON file"));
    _replay_btn->setEnabled(_dispatcher != nullptr || _data_manager != nullptr);
    button_layout->addWidget(_replay_btn, 1, 0);

    _clear_btn = new QPushButton(QStringLiteral("Clear"), this);
    _clear_btn->setToolTip(QStringLiteral("Clear all recorded commands"));
    button_layout->addWidget(_clear_btn, 1, 1);

    layout->addLayout(button_layout);

    // Connections
    connect(_copy_btn, &QPushButton::clicked,
            this, &CommandLogWidget::_onCopyAsJsonClicked);
    connect(_save_btn, &QPushButton::clicked,
            this, &CommandLogWidget::_onSaveJsonClicked);
    connect(_replay_btn, &QPushButton::clicked,
            this, &CommandLogWidget::_onReplayJsonClicked);
    connect(_clear_btn, &QPushButton::clicked,
            this, &CommandLogWidget::_onClearClicked);

    // Subscribe to recorder mutations for synchronous push updates
    if (_recorder != nullptr) {
        _recorder_cb_id = _recorder->addObserver(
                [this]() { refresh(); },
                "CommandLogWidget");
    }

    refresh();
}

CommandLogWidget::~CommandLogWidget() {
    if (_recorder != nullptr && _recorder_cb_id != 0) {
        _recorder->removeObserver(_recorder_cb_id);
        _recorder_cb_id = 0;
    }
}

void CommandLogWidget::refresh() {
    if (_recorder == nullptr) {
        return;
    }

    auto const current_size = _recorder->size();
    if (current_size == _last_known_size) {
        return;
    }

    if (current_size < _last_known_size) {
        _command_list->clear();
        _last_known_size = 0;
    }

    auto const & trace = _recorder->trace();

    // Append only new entries for efficiency
    for (std::size_t i = _last_known_size; i < trace.size(); ++i) {
        auto const & desc = trace[i];
        QString display_text = QString::fromStdString(desc.command_name);
        if (desc.description) {
            display_text += QStringLiteral(" — ") + QString::fromStdString(*desc.description);
        }
        if (desc.parameters) {
            // Show a compact summary of parameters
            auto params_json = rfl::json::write(*desc.parameters);
            if (params_json.size() > 80) {
                params_json = params_json.substr(0, 77) + "...";
            }
            display_text += QStringLiteral("\n  ") + QString::fromStdString(params_json);
        }
        _command_list->addItem(display_text);
    }

    _last_known_size = current_size;

    // Update count label
    _count_label->setText(QString::number(current_size) + QStringLiteral(" command(s) recorded"));

    // Scroll to bottom to show latest
    if (_command_list->count() > 0) {
        _command_list->scrollToBottom();
    }
}

void CommandLogWidget::_onCopyAsJsonClicked() {
    if (!_recorder) {
        return;
    }

    if (_recorder->empty()) {
        QMessageBox::information(this,
                                 QStringLiteral("Command Log"),
                                 QStringLiteral("No commands recorded yet."));
        return;
    }

    auto sequence = _recorder->toSequence("recorded_session");
    auto json = rfl::json::write(sequence);

    QApplication::clipboard()->setText(QString::fromStdString(json));

    QMessageBox::information(this,
                             QStringLiteral("Command Log"),
                             QStringLiteral("Copied %1 command(s) as JSON to clipboard.")
                                     .arg(_recorder->size()));
}

void CommandLogWidget::_onSaveJsonClicked() {
    if (!_recorder) {
        return;
    }

    if (_recorder->empty()) {
        QMessageBox::information(this,
                                 QStringLiteral("Command Log"),
                                 QStringLiteral("No commands recorded yet."));
        return;
    }

    auto const filename = QFileDialog::getSaveFileName(
            this,
            QStringLiteral("Save Command Sequence JSON"),
            QStringLiteral("recorded_session.json"),
            QStringLiteral("JSON Files (*.json);;All Files (*)"));
    if (filename.isEmpty()) {
        return;
    }

    std::filesystem::path const out_path(filename.toStdString());
    auto sequence = _recorder->toSequence(out_path.stem().string());
    auto portable_seq = commands::relativizeSequencePaths(sequence, out_path.parent_path());

    auto const raw_json = rfl::json::write(portable_seq);
    auto const parsed = nlohmann::json::parse(raw_json, nullptr, false);
    std::string const pretty_json = parsed.is_discarded() ? raw_json : parsed.dump(2);

    std::ofstream out(out_path);
    if (!out.is_open()) {
        QMessageBox::warning(this,
                             QStringLiteral("Save Command Sequence"),
                             QStringLiteral("Failed to open file for writing:\n%1").arg(filename));
        return;
    }

    out << pretty_json << '\n';
    out.close();

    QMessageBox::information(this,
                             QStringLiteral("Save Command Sequence"),
                             QStringLiteral("Saved %1 command(s) to:\n%2")
                                     .arg(_recorder->size())
                                     .arg(filename));
}

void CommandLogWidget::_onReplayJsonClicked() {
    if (_dispatcher == nullptr && !_data_manager) {
        QMessageBox::warning(this,
                             QStringLiteral("Replay Command Sequence"),
                             QStringLiteral("No DataManager is connected to replay commands."));
        return;
    }

    auto const filename = QFileDialog::getOpenFileName(
            this,
            QStringLiteral("Replay Command Sequence JSON"),
            QString{},
            QStringLiteral("JSON Files (*.json);;All Files (*)"));
    if (filename.isEmpty()) {
        return;
    }

    std::filesystem::path const in_path(filename.toStdString());
    std::ifstream in(in_path);
    if (!in.is_open()) {
        QMessageBox::warning(this,
                             QStringLiteral("Replay Command Sequence"),
                             QStringLiteral("Failed to open file:\n%1").arg(filename));
        return;
    }

    std::stringstream buffer;
    buffer << in.rdbuf();

    auto parsed_seq = rfl::json::read<commands::CommandSequenceDescriptor>(buffer.str());
    if (!parsed_seq) {
        QMessageBox::warning(
                this,
                QStringLiteral("Replay Command Sequence"),
                QStringLiteral("Failed to parse command sequence JSON:\n%1")
                        .arg(QString::fromStdString(parsed_seq.error().what())));
        return;
    }

    auto const resolved_seq =
            commands::resolveSequenceRelativePaths(parsed_seq.value(), in_path.parent_path());

    commands::register_core_commands();

    commands::SequenceResult seq_result;
    if (_dispatcher != nullptr) {
        seq_result = _dispatcher->dispatchSequence(resolved_seq, /*stop_on_error=*/true);
    } else {
        commands::CommandContext ctx;
        ctx.data_manager = _data_manager;
        ctx.observer = _recorder;
        seq_result = commands::executeSequence(resolved_seq, ctx, /*stop_on_error=*/true);
    }

    if (!seq_result.result.success) {
        QMessageBox::warning(
                this,
                QStringLiteral("Replay Command Sequence"),
                QStringLiteral("Command sequence failed:\n%1")
                        .arg(QString::fromStdString(seq_result.result.error_message)));
        return;
    }

    QMessageBox::information(
            this,
            QStringLiteral("Replay Command Sequence"),
            QStringLiteral("Executed %1 command(s) successfully.")
                    .arg(seq_result.executed_commands.size()));
}

void CommandLogWidget::_onClearClicked() {
    if (_recorder == nullptr) {
        return;
    }

    _recorder->clear();
}
