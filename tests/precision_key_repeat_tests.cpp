// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/shell/studio_shell.hpp"

#include <QApplication>
#include <QKeyEvent>
#include <QtTest/QTest>

namespace aimora::studio::shell {
class PrecisionKeyRepeatTests final : public QObject {
    Q_OBJECT

  private slots:
    void heldPrecisionKeysDoNotToggleRepeatedly() {
        DrawingWorkspace workspace;
        const auto settings = [&]() {
            return QVector<bool>{workspace.objectSnapEnabled(),
                                 workspace.gridVisible(),
                                 workspace.gridSnapEnabled(),
                                 workspace.orthoEnabled(),
                                 workspace.polarEnabled()};
        };
        const QVector<int> keys{Qt::Key_F3, Qt::Key_F7, Qt::Key_F9, Qt::Key_F8, Qt::Key_F10};
        for (const int key : keys) {
            const auto before = settings();
            QKeyEvent press{QEvent::KeyPress, key, Qt::NoModifier};
            QApplication::sendEvent(workspace.interactionSurface(), &press);
            const auto toggled = settings();
            QVERIFY(toggled != before);
            for (int repeat = 0; repeat < 8; ++repeat) {
                QKeyEvent repeated{QEvent::KeyPress, key, Qt::NoModifier, QString{}, true};
                QApplication::sendEvent(workspace.interactionSurface(), &repeated);
                QCOMPARE(settings(), toggled);
            }
            QKeyEvent nextPress{QEvent::KeyPress, key, Qt::NoModifier};
            QApplication::sendEvent(workspace.interactionSurface(), &nextPress);
            QCOMPARE(settings(), before);
        }
    }
};
} // namespace aimora::studio::shell

QTEST_MAIN(aimora::studio::shell::PrecisionKeyRepeatTests)
#include "precision_key_repeat_tests.moc"
