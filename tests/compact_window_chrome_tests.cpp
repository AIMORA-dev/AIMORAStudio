// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <QCloseEvent>
#include <QTemporaryDir>
#include <QtTest>
#include <aimora/studio/shell/compact_window_chrome.hpp>

namespace aimora::studio::shell {

class CloseGuardWindow final : public QMainWindow {
  public:
    bool allowClose{false};
    int closeRequests{0};

  protected:
    void closeEvent(QCloseEvent* event) override {
        ++closeRequests;
        allowClose ? event->accept() : event->ignore();
    }
};

class CompactWindowChromeTests final : public QObject {
    Q_OBJECT

  private slots:
    void closeControlRespectsCancellationAndKeyboardActivation() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QSettings settings{directory.filePath(QStringLiteral("window.ini")), QSettings::IniFormat};
        CloseGuardWindow window;
        CompactWindowChrome chrome{window, settings};
        window.show();
        auto* close = window.findChild<QToolButton*>(QStringLiteral("window.close"));
        QVERIFY(close != nullptr);
        close->click();
        QCOMPARE(window.closeRequests, 1);
        QVERIFY(window.isVisible());
        window.allowClose = true;
        close->setFocus();
        QKeyEvent press{QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier};
        QKeyEvent release{QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier};
        QApplication::sendEvent(close, &press);
        QApplication::sendEvent(close, &release);
        QCOMPARE(window.closeRequests, 2);
        QVERIFY(!window.isVisible());
    }

    void maximizeLabelTracksStateAndThemeEvents() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QSettings settings{directory.filePath(QStringLiteral("window.ini")), QSettings::IniFormat};
        QMainWindow window;
        CompactWindowChrome chrome{window, settings};
        auto* maximize = window.findChild<QToolButton*>(QStringLiteral("window.maximize"));
        QVERIFY(maximize != nullptr);
        QCOMPARE(maximize->accessibleName(), QStringLiteral("Maximize"));
        window.setWindowState(Qt::WindowMaximized);
        QCOMPARE(maximize->accessibleName(), QStringLiteral("Restore"));
        window.setWindowState(Qt::WindowNoState);
        QCOMPARE(maximize->accessibleName(), QStringLiteral("Maximize"));
        for (const auto type : {QEvent::StyleChange, QEvent::PaletteChange}) {
            QEvent event{type};
            QApplication::sendEvent(&window, &event);
            for (const auto* name : {"window.minimize", "window.maximize", "window.close"}) {
                auto* control = window.findChild<QToolButton*>(QString::fromLatin1(name));
                QVERIFY(control != nullptr);
                QVERIFY(!control->icon().isNull());
                QCOMPARE(control->toolTip(), control->accessibleName());
            }
        }
    }

    void controlPlacementAndOrdering() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QSettings settings{directory.filePath(QStringLiteral("window.ini")), QSettings::IniFormat};
        QMainWindow window;
        CompactWindowChrome chrome{window, settings};
        QVERIFY(window.windowFlags().testFlag(Qt::FramelessWindowHint));
        QVERIFY(!window.menuBar()->isNativeMenuBar());
        QCOMPARE(settings.value(QStringLiteral("interface/windowControlsSide")).toString(),
                 CompactWindowChrome::defaultControlsSide());
        for (const auto& side :
             {QStringLiteral("left"), QStringLiteral("right"), QStringLiteral("left")}) {
            chrome.applySide(side);
            auto* controls = window.menuBar()->cornerWidget(
                side == QStringLiteral("left") ? Qt::TopLeftCorner : Qt::TopRightCorner);
            QVERIFY(controls != nullptr);
            auto* layout = controls->layout();
            QVERIFY(layout != nullptr);
            QCOMPARE(layout->count(), 3);
            const QStringList expected = side == QStringLiteral("left")
                                             ? QStringList{QStringLiteral("window.close"),
                                                           QStringLiteral("window.minimize"),
                                                           QStringLiteral("window.maximize")}
                                             : QStringList{QStringLiteral("window.minimize"),
                                                           QStringLiteral("window.maximize"),
                                                           QStringLiteral("window.close")};
            for (int index = 0; index < expected.size(); ++index) {
                auto* control = layout->itemAt(index)->widget();
                QVERIFY(control != nullptr);
                QCOMPARE(control->objectName(), expected.at(index));
                QVERIFY(!control->accessibleName().isEmpty());
                QCOMPARE(control->focusPolicy(), Qt::StrongFocus);
            }
            QCOMPARE(settings.value(QStringLiteral("interface/windowControlsSide")).toString(),
                     side);
        }
    }

    void savedPreferenceOverridesPlatformDefault() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QSettings settings{directory.filePath(QStringLiteral("window.ini")), QSettings::IniFormat};
        settings.setValue(QStringLiteral("interface/windowControlsSide"), QStringLiteral("left"));
        QMainWindow window;
        CompactWindowChrome chrome{window, settings};
        QVERIFY(window.menuBar()->cornerWidget(Qt::TopLeftCorner) != nullptr);
        chrome.applySide(QStringLiteral("invalid"));
        QCOMPARE(settings.value(QStringLiteral("interface/windowControlsSide")).toString(),
                 QStringLiteral("right"));
    }
};

} // namespace aimora::studio::shell

QTEST_MAIN(aimora::studio::shell::CompactWindowChromeTests)
#include "compact_window_chrome_tests.moc"
