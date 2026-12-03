// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <QtTest>
#include <aimora/studio/shell/command_completion.hpp>
#include <aimora/studio/shell/command_input_focus.hpp>

namespace aimora::studio::shell {

class CommandCompletionEditingTests final : public QObject {
    Q_OBJECT

    static void typeCharacter(QLineEdit& editor, int key, const QString& text) {
        QKeyEvent press{QEvent::KeyPress, key, Qt::NoModifier, text};
        QKeyEvent release{QEvent::KeyRelease, key, Qt::NoModifier, text};
        QApplication::sendEvent(&editor, &press);
        QApplication::sendEvent(&editor, &release);
    }

  private slots:
    void correctionNeverSplitsUnicodeCharactersOrCombiningSequences() {
        for (const auto& character :
             {QString::fromUcs4(U"\U00010400"), QStringLiteral("e\u0301")}) {
            QLineEdit editor;
            const QString word = QStringLiteral("A") + character + QStringLiteral("COMMAND");
            CommandCompletion completion{editor, [word]() { return QStringList{word}; }};
            typeCharacter(editor, Qt::Key_A, QStringLiteral("A"));
            QInputMethodEvent commit;
            commit.setCommitString(character);
            QApplication::sendEvent(&editor, &commit);
            QCOMPARE(editor.selectionStart(), static_cast<int>(1 + character.size()));
            typeCharacter(editor, Qt::Key_Backspace, QString{});
            QCOMPARE(editor.text(), word);
            QCOMPARE(editor.selectionStart(), 1);
            QCOMPARE(editor.selectedText(), character + QStringLiteral("COMMAND"));
            typeCharacter(editor, Qt::Key_Escape, QString{});
            QCOMPARE(editor.text(), QStringLiteral("A"));
        }
    }

    void inputMethodCommitPreservesTheFirstTypedCharacter() {
        QLineEdit editor;
        CommandInputFocus focusGuard{editor};
        CommandCompletion completion{editor, []() { return QStringList{QStringLiteral("LINE")}; }};
        editor.setText(QStringLiteral("l"));
        QFocusEvent focus{QEvent::FocusIn, Qt::ShortcutFocusReason};
        QApplication::sendEvent(&editor, &focus);
        editor.selectAll();
        QInputMethodEvent commit;
        commit.setCommitString(QStringLiteral("i"));
        QApplication::sendEvent(&editor, &commit);
        QCOMPARE(editor.text(), QStringLiteral("liNE"));
        QCOMPARE(editor.selectionStart(), 2);
    }

    void inputMethodCommitCanReplaceRejectedInput() {
        QLineEdit editor;
        CommandInputFocus focusGuard{editor};
        CommandCompletion completion{editor, []() { return QStringList{QStringLiteral("LINE")}; }};
        editor.setText(QStringLiteral("rejected"));
        editor.setProperty("aimoraInputRejected", true);
        QFocusEvent focus{QEvent::FocusIn, Qt::ShortcutFocusReason};
        QApplication::sendEvent(&editor, &focus);
        editor.selectAll();
        QInputMethodEvent commit;
        commit.setCommitString(QStringLiteral("l"));
        QApplication::sendEvent(&editor, &commit);
        QCOMPARE(editor.text(), QStringLiteral("lINE"));
        QCOMPARE(editor.selectionStart(), 1);
    }

    void cyclingAndCorrectionPreserveTheTypedPrefix() {
        QLineEdit editor;
        CommandCompletion completion{
            editor, []() { return QStringList{QStringLiteral("LINE"), QStringLiteral("LENGTH")}; }};
        typeCharacter(editor, Qt::Key_L, QStringLiteral("l"));
        QCOMPARE(editor.text(), QStringLiteral("lENGTH"));
        typeCharacter(editor, Qt::Key_Tab, QString{});
        QCOMPARE(editor.text(), QStringLiteral("lINE"));
        QCOMPARE(editor.selectionStart(), 1);
        typeCharacter(editor, Qt::Key_Backtab, QString{});
        QCOMPARE(editor.text(), QStringLiteral("lENGTH"));
        typeCharacter(editor, Qt::Key_I, QStringLiteral("i"));
        QCOMPARE(editor.text(), QStringLiteral("liNE"));
        QCOMPARE(editor.selectionStart(), 2);
        typeCharacter(editor, Qt::Key_Backspace, QString{});
        QCOMPARE(editor.text(), QStringLiteral("lENGTH"));
        QCOMPARE(editor.selectionStart(), 1);
        typeCharacter(editor, Qt::Key_Escape, QString{});
        QCOMPARE(editor.text(), QStringLiteral("l"));
        QVERIFY(!editor.hasSelectedText());
        typeCharacter(editor, Qt::Key_I, QStringLiteral("i"));
        QCOMPARE(editor.text(), QStringLiteral("liNE"));
    }

    void coordinateInputDoesNotAcquireSuggestions() {
        QLineEdit editor;
        CommandCompletion completion{editor, []() { return QStringList{QStringLiteral("LINE")}; }};
        for (const auto& prefix : {QStringLiteral("1,"),
                                   QStringLiteral("@1,"),
                                   QStringLiteral("1<"),
                                   QStringLiteral("-1,"),
                                   QStringLiteral("LINE ")}) {
            editor.setText(prefix);
            editor.end(false);
            typeCharacter(editor, Qt::Key_2, QStringLiteral("2"));
            QCOMPARE(editor.text(), prefix + QStringLiteral("2"));
            QVERIFY(!editor.hasSelectedText());
        }
    }

    void automaticCompletionPreservesSeparators() {
        QLineEdit editor;
        CommandCompletion completion{editor, []() { return QStringList{QStringLiteral("LINE")}; }};
        typeCharacter(editor, Qt::Key_L, QStringLiteral("l"));
        QCOMPARE(editor.text(), QStringLiteral("lINE"));
        QCOMPARE(editor.selectedText(), QStringLiteral("INE"));
        typeCharacter(editor, Qt::Key_Right, QString{});
        typeCharacter(editor, Qt::Key_Space, QStringLiteral(" "));
        QCOMPARE(editor.text(), QStringLiteral("lINE "));
        QCOMPARE(editor.cursorPosition(), 5);
        QVERIFY(!editor.hasSelectedText());
        typeCharacter(editor, Qt::Key_1, QStringLiteral("1"));
        QCOMPARE(editor.text(), QStringLiteral("lINE 1"));
    }

    void editingInsideACommandDoesNotMoveTheCaret() {
        QLineEdit editor;
        CommandCompletion completion{editor, []() { return QStringList{QStringLiteral("LINE")}; }};
        editor.setText(QStringLiteral("LNE"));
        editor.setCursorPosition(1);
        typeCharacter(editor, Qt::Key_I, QStringLiteral("I"));
        QCOMPARE(editor.text(), QStringLiteral("LINE"));
        QCOMPARE(editor.cursorPosition(), 2);
        QVERIFY(!editor.hasSelectedText());
    }

    void leadingWhitespaceRemainsUntouched() {
        QLineEdit editor;
        CommandCompletion completion{editor, []() { return QStringList{QStringLiteral("LINE")}; }};
        editor.setText(QStringLiteral(" "));
        editor.end(false);
        typeCharacter(editor, Qt::Key_L, QStringLiteral("l"));
        QCOMPARE(editor.text(), QStringLiteral(" l"));
        QCOMPARE(editor.cursorPosition(), 2);
        QVERIFY(!editor.hasSelectedText());
    }
};

} // namespace aimora::studio::shell

QTEST_MAIN(aimora::studio::shell::CommandCompletionEditingTests)
#include "command_completion_editing_tests.moc"
