#pragma once

#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QStringList>
#include <QVBoxLayout>
#include <QWidget>
#include <algorithm>

#include "CommandConsole.h"

namespace spqr {

// Command line with a history on the up/down arrows.
class CommandLineEdit : public QLineEdit {
        Q_OBJECT

    public:
        CommandLineEdit(QWidget* parent = nullptr) : QLineEdit(parent) {}

    signals:
        void upPressed();
        void downPressed();

    protected:
        void keyPressEvent(QKeyEvent* event) override {
            if (event->key() == Qt::Key_Up)
                emit upPressed();
            else if (event->key() == Qt::Key_Down)
                emit downPressed();
            else
                QLineEdit::keyPressEvent(event);
        }
};

// The console of the side bar: the list of the commands, their output and the command line.
class ConsoleWidget : public QWidget {
        Q_OBJECT

    public:
        ConsoleWidget(QWidget* parent = nullptr) : QWidget(parent) {
            setObjectName("console");

            QVBoxLayout* layout = new QVBoxLayout(this);
            layout->setContentsMargins(0, 4, 0, 16);
            layout->setSpacing(8);

            QLabel* commands = new QLabel(commandList(), this);
            commands->setObjectName("consoleCommands");
            commands->setTextFormat(Qt::RichText);
            commands->setWordWrap(true);  // the label takes the width of the panel, not that of its text
            layout->addWidget(commands);

            output_ = new QPlainTextEdit(this);
            output_->setReadOnly(true);
            layout->addWidget(output_, 1);

            input_ = new CommandLineEdit(this);
            input_->setPlaceholderText("Command (help for the list)");
            layout->addWidget(input_);

            connect(input_, &QLineEdit::returnPressed, this, &ConsoleWidget::run);
            connect(input_, &CommandLineEdit::upPressed, this, [this] { browseHistory(-1); });
            connect(input_, &CommandLineEdit::downPressed, this, [this] { browseHistory(1); });
        }

    private:
        // What each command does and its usage (CommandConsole: "<what it does>: <usage>")
        static QString commandList() {
            auto row = [](const QString& usage, const QString& what) {
                return "<tr><td style='padding: 2px 14px 2px 0; color: #8a8d93; white-space: nowrap;'>" + what.toHtmlEscaped()
                       + "</td><td style='padding: 2px 0; font-family: monospace; color: #e6e6e6;'>" + usage.toHtmlEscaped() + "</td></tr>";
            };
            QString rows;
            for (const auto& [name, description] : CommandConsole::instance().availableCommands()) {
                const QString text = QString::fromStdString(description);
                const int split = text.indexOf(": ");
                rows += row(text.mid(split + 2), text.left(split).remove(" command"));
            }
            rows += row("clear", "Clear the output") + row("help", "List the commands");
            return "<table cellspacing='0' cellpadding='0'>" + rows + "</table>";
        }

        // Runs the command typed in the command line and prints its answer.
        void run() {
            const QString command = input_->text().trimmed();
            input_->clear();
            if (command.isEmpty())
                return;
            if (history_.isEmpty() || history_.last() != command)
                history_.append(command);
            historyIndex_ = history_.size();

            if (command == "clear") {
                output_->clear();
                return;
            }
            output_->appendPlainText("> " + command);
            if (command == "help") {
                // The usage of each command, as CommandConsole describes it ("<what it does>: <usage>")
                output_->appendPlainText("clear\nhelp");
                for (const auto& [name, description] : CommandConsole::instance().availableCommands()) {
                    const QString text = QString::fromStdString(description);
                    output_->appendPlainText(text.mid(text.indexOf(": ") + 2));
                }
                return;
            }
            const std::string text = command.toStdString();
            const std::string answer
                = CommandConsole::instance().isCommandValid(text) ? CommandConsole::instance().handleCommand(text) : "Unknown command";
            if (!answer.empty())
                output_->appendPlainText(QString::fromStdString(answer));
        }

        // Steps through the history: -1 = older, 1 = newer (past the newest: empty line).
        void browseHistory(int step) {
            historyIndex_ = std::clamp(historyIndex_ + step, 0, static_cast<int>(history_.size()));
            input_->setText(historyIndex_ < history_.size() ? history_[historyIndex_] : QString());
        }

        QPlainTextEdit* output_;
        CommandLineEdit* input_;
        QStringList history_;
        int historyIndex_ = 0;
};

}  // namespace spqr
