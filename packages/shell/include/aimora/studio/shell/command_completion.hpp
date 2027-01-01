// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <QAbstractItemView>
#include <QCompleter>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QShortcut>
#include <QStringListModel>
#include <QTextBoundaryFinder>
#include <algorithm>
#include <functional>
#include <utility>

namespace aimora::studio::shell {

class CommandCompletion final : public QObject {
  public:
    CommandCompletion(QLineEdit& editor,
                      std::function<QStringList()> words,
                      std::function<QString(const QString&)> preferredWord = {})
        : QObject{&editor}, editor_{editor}, words_{std::move(words)},
          preferredWord_{std::move(preferredWord)}, model_{new QStringListModel{this}},
          completer_{new QCompleter{model_, this}} {
        if (editor_.accessibleName().isEmpty()) {
            editor_.setAccessibleName(tr("Drawing command"));
        }
        editor_.setAccessibleDescription(
            tr("Type a command alias or coordinates. Tab and Shift+Tab cycle inline "
               "suggestions; Escape dismisses a suggestion; Enter submits the command."));
        completer_->setObjectName(QStringLiteral("aimora.command-completer"));
        completer_->setWidget(&editor_);
        completer_->setCaseSensitivity(Qt::CaseInsensitive);
        completer_->setCompletionMode(QCompleter::InlineCompletion);
        editor_.installEventFilter(this);
        connect(completer_,
                qOverload<const QString&>(&QCompleter::highlighted),
                this,
                [this](const QString& completion) { showSuggestion(completion); });
        connect(
            &editor_, &QLineEdit::textEdited, this, [this](const QString& text) { suggest(text); });
        connect(completer_,
                qOverload<const QString&>(&QCompleter::activated),
                this,
                [this](const QString& completion) {
                    editor_.setText(completion);
                    editor_.end(false);
                });
        auto* shortcut = new QShortcut{QKeySequence{QStringLiteral("Ctrl+Space")}, &editor_};
        shortcut->setContext(Qt::WidgetShortcut);
        connect(shortcut, &QShortcut::activated, this, [this]() {
            suggest(hasSuggestion() ? editor_.text().left(editor_.selectionStart())
                                    : editor_.text());
        });
    }

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == &editor_ && event->type() == QEvent::InputMethod) {
            const auto* input = static_cast<QInputMethodEvent*>(event);
            composing_ = !input->preeditString().isEmpty();
            if (composing_ && hasSuggestion()) {
                editor_.setText(suggestionPrefix_);
                editor_.end(false);
                suggestionPrefix_.clear();
                suggestionText_.clear();
            }
        }
        if (watched == &editor_ && event->type() == QEvent::FocusOut) {
            composing_ = false;
        }
        // Let Escape dismiss the proposed suffix before the window cancels a command.
        if (watched == &editor_ && event->type() == QEvent::ShortcutOverride &&
            hasSuggestion() && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
            event->accept();
            return true;
        }
        if (watched == &editor_ && event->type() == QEvent::KeyPress && hasSuggestion()) {
            const auto* key = static_cast<QKeyEvent*>(event);
            const bool backward =
                key->key() == Qt::Key_Backtab ||
                (key->key() == Qt::Key_Tab && key->modifiers() == Qt::ShiftModifier);
            if (((key->key() == Qt::Key_Tab && key->modifiers() == Qt::NoModifier) || backward) &&
                completer_->completionCount() > 0) {
                const int count = completer_->completionCount();
                const int row = (completer_->currentRow() + (backward ? count - 1 : 1)) % count;
                if (completer_->setCurrentRow(row)) {
                    showSuggestion(completer_->currentCompletion());
                }
                return true;
            }
            if (key->key() == Qt::Key_Escape) {
                editor_.setText(suggestionPrefix_);
                editor_.end(false);
                return true;
            }
            if (key->key() == Qt::Key_Backspace && key->modifiers() == Qt::NoModifier) {
                QString prefix = suggestionPrefix_;
                QTextBoundaryFinder boundary{QTextBoundaryFinder::Grapheme, prefix};
                boundary.toEnd();
                const auto previous = boundary.toPreviousBoundary();
                if (previous >= 0) {
                    prefix.truncate(previous);
                } else {
                    prefix.clear();
                }
                editor_.setText(prefix);
                editor_.end(false);
                suggest(prefix);
                return true;
            }
        }
        return QObject::eventFilter(watched, event);
    }

  private:
    [[nodiscard]] bool hasSuggestion() const {
        return !suggestionPrefix_.isEmpty() && editor_.text() == suggestionText_ &&
               editor_.selectionStart() == suggestionPrefix_.size() &&
               editor_.selectedText() == suggestionText_.mid(suggestionPrefix_.size()) &&
               !editor_.selectedText().isEmpty();
    }

    void showSuggestion(const QString& completion) {
        const QString prefix = completer_->completionPrefix();
        if (composing_ || prefix.isEmpty() || !completion.startsWith(prefix, Qt::CaseInsensitive) ||
            completion.size() > editor_.maxLength()) {
            return;
        }
        suggestionPrefix_ = prefix;
        suggestionText_ = prefix + completion.mid(prefix.size());
        editor_.setText(suggestionText_);
        editor_.setSelection(static_cast<int>(prefix.size()),
                             static_cast<int>(completion.size() - prefix.size()));
    }

    void suggest(const QString& text) {
        const bool refreshingSuggestion = hasSuggestion();
        suggestionPrefix_.clear();
        suggestionText_.clear();
        if (composing_) {
            return;
        }
        if (text != text.trimmed() ||
            (!refreshingSuggestion &&
             (editor_.cursorPosition() != text.size() || editor_.hasSelectedText()))) {
            completer_->setCompletionPrefix(QString{});
            return;
        }
        const QString prefix = text.trimmed();
        if (prefix.isEmpty() || !prefix.front().isLetter() || prefix.contains(QLatin1Char(',')) ||
            prefix.contains(QLatin1Char(' ')) || prefix.contains(QLatin1Char('<'))) {
            completer_->setCompletionPrefix(prefix);
            return;
        }
        QStringList words = words_();
        words.removeDuplicates();
        std::sort(words.begin(), words.end(), [](const QString& left, const QString& right) {
            const bool leftInternal = left.contains(QLatin1Char('.'));
            const bool rightInternal = right.contains(QLatin1Char('.'));
            if (leftInternal != rightInternal) {
                return !leftInternal;
            }
            return QString::compare(left, right, Qt::CaseInsensitive) < 0;
        });
        const QString preferred = preferredWord_ ? preferredWord_(prefix) : QString{};
        if (!preferred.isEmpty() && preferred.startsWith(prefix, Qt::CaseInsensitive) &&
            words.contains(preferred)) {
            words.removeAll(preferred);
            words.prepend(preferred);
        }
        model_->setStringList(words);
        completer_->setCompletionPrefix(prefix);
        if (completer_->completionCount() == 0) {
            return;
        }
        completer_->complete();
    }

    QLineEdit& editor_;
    std::function<QStringList()> words_;
    std::function<QString(const QString&)> preferredWord_;
    QStringListModel* model_;
    QCompleter* completer_;
    QString suggestionPrefix_;
    QString suggestionText_;
    bool composing_{false};
};

} // namespace aimora::studio::shell
