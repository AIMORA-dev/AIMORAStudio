// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <QFocusEvent>
#include <QLineEdit>
#include <QObject>
#include <QTimer>

namespace aimora::studio::shell {

class CommandInputFocus final : public QObject {
  public:
    explicit CommandInputFocus(QLineEdit& editor) : QObject{&editor}, editor_{editor} {
        editor_.installEventFilter(this);
    }

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched != &editor_) {
            return QObject::eventFilter(watched, event);
        }
        if (event->type() == QEvent::FocusIn) {
            const auto* focus = static_cast<QFocusEvent*>(event);
            shortcutFocusPending_ = focus->reason() == Qt::ShortcutFocusReason;
            if (shortcutFocusPending_) {
                QTimer::singleShot(0, this, [this]() {
                    preserveTypingCursor();
                    shortcutFocusPending_ = false;
                });
            }
        } else if ((event->type() == QEvent::KeyPress || event->type() == QEvent::InputMethod) &&
                   shortcutFocusPending_) {
            preserveTypingCursor();
            shortcutFocusPending_ = false;
        } else if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::FocusOut) {
            shortcutFocusPending_ = false;
        }
        return QObject::eventFilter(watched, event);
    }

  private:
    void preserveTypingCursor() {
        if (shortcutFocusPending_ && !editor_.property("aimoraInputRejected").toBool() &&
            editor_.hasSelectedText() && editor_.selectionStart() == 0) {
            editor_.deselect();
            editor_.end(false);
        }
    }

    QLineEdit& editor_;
    bool shortcutFocusPending_{false};
};

} // namespace aimora::studio::shell
