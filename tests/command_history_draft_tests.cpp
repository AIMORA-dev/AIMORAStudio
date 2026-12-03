// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <QtTest>
#include <aimora/studio/shell/command_completion.hpp>
#include <aimora/studio/shell/command_line_history.hpp>

namespace aimora::studio::shell {

class CommandHistoryDraftTests final : public QObject {
    Q_OBJECT

    static void sendKey(QLineEdit& editor, int key, const QString& text = {}) {
        QKeyEvent press{QEvent::KeyPress, key, Qt::NoModifier, text};
        QKeyEvent release{QEvent::KeyRelease, key, Qt::NoModifier, text};
        QApplication::sendEvent(&editor, &press);
        QApplication::sendEvent(&editor, &release);
    }

    static void submitFixture(QLineEdit& editor) {
        editor.setText(QStringLiteral("CIRCLE"));
        QMetaObject::invokeMethod(&editor, "returnPressed", Qt::DirectConnection);
        editor.clear();
    }

  private slots:
    void recallPreservesPendingInlineCompletion() {
        QLineEdit editor;
        CommandCompletion completion{editor, []() { return QStringList{QStringLiteral("LINE")}; }};
        CommandLineHistory history{editor};
        submitFixture(editor);
        sendKey(editor, Qt::Key_L, QStringLiteral("l"));
        QCOMPARE(editor.text(), QStringLiteral("lINE"));
        QCOMPARE(editor.selectedText(), QStringLiteral("INE"));
        sendKey(editor, Qt::Key_Up);
        QCOMPARE(editor.text(), QStringLiteral("CIRCLE"));
        sendKey(editor, Qt::Key_Down);
        QCOMPARE(editor.text(), QStringLiteral("lINE"));
        QCOMPARE(editor.selectionStart(), 1);
        QCOMPARE(editor.selectedText(), QStringLiteral("INE"));
        sendKey(editor, Qt::Key_I, QStringLiteral("i"));
        QCOMPARE(editor.text(), QStringLiteral("liNE"));
        QCOMPARE(editor.selectionStart(), 2);
    }

    void recallPreservesReverseSelectionAndCaret() {
        QLineEdit editor;
        CommandLineHistory history{editor};
        submitFixture(editor);
        editor.setText(QStringLiteral("unfinished"));
        editor.setSelection(6, -3);
        QCOMPARE(editor.cursorPosition(), 3);
        sendKey(editor, Qt::Key_Up);
        sendKey(editor, Qt::Key_Down);
        QCOMPARE(editor.text(), QStringLiteral("unfinished"));
        QCOMPARE(editor.cursorPosition(), 3);
        QCOMPARE(editor.selectionStart(), 3);
        QCOMPARE(editor.selectedText(), QStringLiteral("ini"));
        editor.deselect();
        editor.setCursorPosition(2);
        sendKey(editor, Qt::Key_Up);
        sendKey(editor, Qt::Key_Down);
        QCOMPARE(editor.cursorPosition(), 2);
        QVERIFY(!editor.hasSelectedText());
    }

    void editingRecalledInputStartsANewDraft() {
        QLineEdit editor;
        CommandLineHistory history{editor};
        submitFixture(editor);
        editor.setText(QStringLiteral("old draft"));
        sendKey(editor, Qt::Key_Up);
        editor.selectAll();
        sendKey(editor, Qt::Key_L, QStringLiteral("l"));
        sendKey(editor, Qt::Key_Down);
        QCOMPARE(editor.text(), QStringLiteral("l"));
        sendKey(editor, Qt::Key_Up);
        sendKey(editor, Qt::Key_Down);
        QCOMPARE(editor.text(), QStringLiteral("l"));
    }
};

} // namespace aimora::studio::shell

QTEST_MAIN(aimora::studio::shell::CommandHistoryDraftTests)
#include "command_history_draft_tests.moc"
