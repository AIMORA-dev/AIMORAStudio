// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/shell/studio_shell.hpp"
#include "aimora/studio/shell/drawing_appearance_dialog.hpp"
#include "aimora/studio/shell/interface_scale.hpp"
#include "aimora/studio/shell/drawing_layer_dialog.hpp"

#include <QAccessible>
#include <QAbstractItemView>
#include <QCompleter>
#include <QAction>
#include <QDir>
#include <QSet>
#include <QSettings>
#include <QMessageBox>
#include <QMenuBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QScreen>
#include <QScopeGuard>
#include <QtTest/QTest>

namespace {
class ShellAccessibilityTests final : public QObject {
    Q_OBJECT

  private slots:
    void layerDialogsRetainRejectedNamesAndExposeTheirOperation_data() {
        QTest::addColumn<QString>("operation");
        QTest::addColumn<int>("interfaceScale");
        for (const auto& operation : {QStringLiteral("layer.create"),
                                      QStringLiteral("layer.update"),
                                      QStringLiteral("modify.layer"),
                                      QStringLiteral("layer.current"),
                                      QStringLiteral("layer.delete")}) {
            for (int scale : {75, 100, 150, 200}) {
                const QByteArray row = (operation + QLatin1Char('-') + QString::number(scale))
                                           .toUtf8();
                QTest::newRow(row.constData()) << operation << scale;
            }
        }
    }

    void layerDialogsRetainRejectedNamesAndExposeTheirOperation() {
        QFETCH(QString, operation);
        QFETCH(int, interfaceScale);
        const QFont originalFont = qApp->font();
        const QString originalStyle = qApp->styleSheet();
        const QVariant originalBase = qApp->property("aimoraInterfaceBaseFont");
        const QVariant originalScale = qApp->property("aimoraInterfaceScale");
        const auto restore = qScopeGuard([=]() {
            qApp->setFont(originalFont);
            qApp->setStyleSheet(originalStyle);
            qApp->setProperty("aimoraInterfaceBaseFont", originalBase);
            qApp->setProperty("aimoraInterfaceScale", originalScale);
        });
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QSettings settings{root.filePath(QStringLiteral("layer-scale.ini")), QSettings::IniFormat};
        aimora::studio::shell::setInterfaceScale(*qApp, settings, interfaceScale);
        const QJsonArray layers{
            QJsonObject{{"id", "layer.long"}, {"name", QString(1024, QLatin1Char('x'))},
                        {"visible", false}, {"printable", true}}};
        const bool creation = operation == QStringLiteral("layer.create");
        const bool editing = creation || operation == QStringLiteral("layer.update");
        QStringList errors;
        QTimer::singleShot(0, [&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (dialog == nullptr) {
                errors.append(QStringLiteral("Layer dialog is not modal"));
                return;
            }
            auto* choice = dialog->findChild<QComboBox*>(QStringLiteral("layerChoice"));
            auto* name = dialog->findChild<QLineEdit*>(QStringLiteral("layerName"));
            auto* error = dialog->findChild<QLabel*>(QStringLiteral("layerInputError"));
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (choice == nullptr || name == nullptr || error == nullptr || buttons == nullptr) {
                errors.append(QStringLiteral("Layer controls are missing"));
                dialog->reject();
                return;
            }
            const QRect available = dialog->screen()->availableGeometry();
            if (dialog->frameGeometry().width() > available.width() ||
                dialog->frameGeometry().height() > available.height()) {
                errors.append(QStringLiteral("Layer dialog exceeds its screen"));
            }
            for (QWidget* field : {static_cast<QWidget*>(name), static_cast<QWidget*>(choice)}) {
                if (!field->isVisible()) {
                    continue;
                }
                auto* accessible = QAccessible::queryAccessibleInterface(field);
                if (accessible == nullptr || accessible->text(QAccessible::Name).isEmpty() ||
                    accessible->text(QAccessible::Description).isEmpty()) {
                    errors.append(QStringLiteral("Layer field lacks accessible guidance"));
                }
            }
            if (editing) {
                const QSize originalSize = dialog->size();
                for (const QString& invalid : {QStringLiteral("  "),
                                               QString(513, QChar{ushort{0x00E9}})}) {
                    name->setText(invalid);
                    buttons->button(QDialogButtonBox::Ok)->click();
                    if (name->text() != invalid || name->selectedText() != invalid ||
                        error->text().isEmpty() || error->accessibleDescription().isEmpty() ||
                        dialog->size() != originalSize) {
                        errors.append(QStringLiteral("Layer rejection lost input or layout"));
                    }
                }
                name->setText(QStringLiteral(" Recovered layer "));
            }
            if (!errors.isEmpty()) {
                dialog->reject();
            } else {
                buttons->button(QDialogButtonBox::Ok)->click();
            }
        });
        const auto result = aimora::studio::shell::promptDrawingLayerEdit(
            nullptr, QStringView{operation}, layers, QStringView{u"layer.long"});
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(result.has_value());
        if (!creation) {
            QCOMPARE(result->value(QStringLiteral("layer_id")).toString(),
                     QStringLiteral("layer.long"));
        }
        if (editing) {
            QCOMPARE(result->value(QStringLiteral("name")).toString(),
                     QStringLiteral("Recovered layer"));
            QCOMPARE(result->value(QStringLiteral("visible")).toBool(), creation);
            QVERIFY(result->value(QStringLiteral("printable")).toBool());
        } else {
            QCOMPARE(result->size(), 1);
        }
    }

    void inlineCommandSuggestionsExposeEditableTextAndSelection() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("commands.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        auto* completer = window.findChild<QCompleter*>(
            QStringLiteral("aimora.command-completer"));
        QVERIFY(completer != nullptr);
        auto* editor = qobject_cast<QLineEdit*>(completer->widget());
        QVERIFY(editor != nullptr);
        for (QWidget* ancestor = editor; ancestor != nullptr;
             ancestor = ancestor->parentWidget()) {
            ancestor->show();
        }
        editor->setFocus();
        auto* accessible = QAccessible::queryAccessibleInterface(editor);
        QVERIFY(accessible != nullptr);
        QVERIFY(accessible->isValid());
        QVERIFY(!accessible->text(QAccessible::Name).trimmed().isEmpty());
        QVERIFY(accessible->state().focusable);
        auto* text = accessible->textInterface();
        QVERIFY(text != nullptr);
        QTest::keyClicks(editor, QStringLiteral("mo"));
        QCOMPARE(accessible->text(QAccessible::Value), editor->text());
        QCOMPARE(text->selectionCount(), 1);
        int start = -1;
        int end = -1;
        text->selection(0, &start, &end);
        QCOMPARE(start, 2);
        QCOMPARE(end, static_cast<int>(editor->text().size()));
        QVERIFY(completer->popup() == nullptr || !completer->popup()->isVisible());
        QTest::keyClick(editor, Qt::Key_Tab);
        QCOMPARE(accessible->text(QAccessible::Value), editor->text());
        QTest::keyClick(editor, Qt::Key_Escape);
        QCOMPARE(accessible->text(QAccessible::Value), QStringLiteral("mo"));
        QCOMPARE(text->selectionCount(), 0);
    }

    void compactWindowControlsExposeKeyboardAccessibleActions() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("controls.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
#ifndef Q_OS_MACOS
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        for (const auto& name : {QStringLiteral("window.minimize"),
                                 QStringLiteral("window.maximize"),
                                 QStringLiteral("window.close")}) {
            auto* button = window.findChild<QToolButton*>(name);
            QVERIFY(button != nullptr);
            auto* accessible = QAccessible::queryAccessibleInterface(button);
            QVERIFY(accessible != nullptr);
            QVERIFY(accessible->isValid());
            QVERIFY(!accessible->text(QAccessible::Name).trimmed().isEmpty());
            QVERIFY(accessible->state().focusable);
            auto* actions = accessible->actionInterface();
            QVERIFY(actions != nullptr);
            QVERIFY(actions->actionNames().contains(QAccessibleActionInterface::pressAction()));
            button->setFocus(Qt::TabFocusReason);
            QCoreApplication::processEvents();
            QVERIFY(button->hasFocus());
            QVERIFY(accessible->state().focused);
        }
#else
        QVERIFY(!window.windowFlags().testFlag(Qt::FramelessWindowHint));
        QVERIFY(window.windowFlags().testFlag(Qt::WindowFullscreenButtonHint));
        if (QGuiApplication::platformName() == QStringLiteral("cocoa")) {
            QVERIFY(window.menuBar()->isNativeMenuBar());
        }
        QVERIFY(window.findChild<QToolButton*>(QStringLiteral("window.close")) == nullptr);
        QVERIFY(window.findChild<QToolButton*>(QStringLiteral("window.minimize")) == nullptr);
        QVERIFY(window.findChild<QToolButton*>(QStringLiteral("window.maximize")) == nullptr);
#endif
    }

    void aboutDialogDescribesCurrentOwnershipWithoutRoadmapIdentifiers() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("about.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        QAction* about = nullptr;
        for (auto* action : window.findChildren<QAction*>()) {
            if (action->text().contains(QStringLiteral("About"), Qt::CaseInsensitive)) {
                about = action;
                break;
            }
        }
        QVERIFY(about != nullptr);
        QString description;
        QTimer::singleShot(0, [&description]() {
            if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                description = dialog->informativeText();
                dialog->accept();
            }
        });
        about->trigger();
        QVERIFY(description.contains(QStringLiteral("are owned by Julia")));
        QVERIFY(description.contains(QStringLiteral("connected project")));
        QVERIFY(!description.contains(QRegularExpression{QStringLiteral("GUI[0-9]{3}")}));
    }

    void appearanceFieldsDescribeUnitsAndRetainRejectedInput_data() {
        QTest::addColumn<QString>("fieldName");
        QTest::addColumn<QString>("attributeKey");
        QTest::addColumn<QString>("invalidValue");
        QTest::addColumn<int>("interfaceScale");
        const QStringList fields{QStringLiteral("strokeWidth"), QStringLiteral("plotLineweight"),
                                 QStringLiteral("fontPointSize")};
        const QStringList keys{QStringLiteral("stroke_width"), QStringLiteral("plot_lineweight"),
                               QStringLiteral("font_point_size")};
        for (qsizetype field = 0; field < fields.size(); ++field) {
            for (const auto& invalid : {QStringLiteral("0"), QStringLiteral("-1"),
                                        QStringLiteral("1001"), QStringLiteral("nan"),
                                        QStringLiteral("not-a-number")}) {
                for (int scale : {75, 100, 150, 200}) {
                    const QByteArray name = (fields[field] + QLatin1Char('-') + invalid +
                                             QLatin1Char('-') + QString::number(scale)).toUtf8();
                    QTest::newRow(name.constData()) << fields[field] << keys[field] << invalid
                                                   << scale;
                }
            }
        }
    }

    void appearanceFieldsDescribeUnitsAndRetainRejectedInput() {
        QFETCH(QString, fieldName);
        QFETCH(QString, attributeKey);
        QFETCH(QString, invalidValue);
        QFETCH(int, interfaceScale);
        const QFont originalFont = qApp->font();
        const QString originalStyle = qApp->styleSheet();
        const QVariant originalBase = qApp->property("aimoraInterfaceBaseFont");
        const QVariant originalScale = qApp->property("aimoraInterfaceScale");
        const auto restore = qScopeGuard([=]() {
            qApp->setFont(originalFont);
            qApp->setStyleSheet(originalStyle);
            qApp->setProperty("aimoraInterfaceBaseFont", originalBase);
            qApp->setProperty("aimoraInterfaceScale", originalScale);
        });
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QSettings settings{root.filePath(QStringLiteral("appearance-scale.ini")),
                           QSettings::IniFormat};
        aimora::studio::shell::setInterfaceScale(*qApp, settings, interfaceScale);
        QStringList errors;
        bool checked = false;
        QTimer::singleShot(0, [&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (dialog == nullptr) {
                errors.append(QStringLiteral("Appearance dialog was not exposed as modal"));
                return;
            }
            for (const auto& name : {QStringLiteral("strokeWidth"),
                                     QStringLiteral("plotLineweight"),
                                     QStringLiteral("fontPointSize")}) {
                auto* field = dialog->findChild<QLineEdit*>(name);
                auto* accessible = QAccessible::queryAccessibleInterface(field);
                if (field == nullptr || accessible == nullptr ||
                    accessible->text(QAccessible::Name).isEmpty() ||
                    accessible->text(QAccessible::Description).isEmpty() ||
                    field->focusPolicy() == Qt::NoFocus) {
                    errors.append(QStringLiteral("Numeric field lacks accessible guidance: ") +
                                  name);
                }
            }
            auto* numericField = dialog->findChild<QLineEdit*>(fieldName);
            auto* error = dialog->findChild<QLabel*>(QStringLiteral("appearanceInputError"));
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (numericField == nullptr || error == nullptr || buttons == nullptr) {
                errors.append(QStringLiteral("Appearance validation controls are missing"));
                dialog->reject();
                return;
            }
            const QSize initialSize = dialog->size();
            const QRect available = dialog->screen()->availableGeometry();
            if (dialog->frameGeometry().width() > available.width() ||
                dialog->frameGeometry().height() > available.height()) {
                errors.append(QStringLiteral("Scaled appearance dialog exceeds its screen"));
            }
            numericField->setText(invalidValue);
            buttons->button(QDialogButtonBox::Ok)->click();
            auto* errorInterface = QAccessible::queryAccessibleInterface(error);
            if (!error->isVisible() || numericField->text() != invalidValue ||
                numericField->selectedText() != invalidValue || errorInterface == nullptr ||
                errorInterface->text(QAccessible::Description).isEmpty()) {
                errors.append(QStringLiteral("Rejected input was not retained and described"));
            }
            if (dialog->size() != initialSize) {
                errors.append(QStringLiteral("Validation changed the appearance dialog size"));
            }
            checked = true;
            if (!errors.isEmpty()) {
                dialog->reject();
                return;
            }
            numericField->setText(QStringLiteral("0.35"));
            buttons->button(QDialogButtonBox::Ok)->click();
        });
        const auto appearance = aimora::studio::shell::promptDrawingAppearance(nullptr);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(checked);
        QVERIFY(appearance.has_value());
        QCOMPARE(appearance->value(attributeKey).toString(),
                 QStringLiteral("0.35"));
    }

    void drawingCanvasExposesNameAndKeyboardFocus() {
        aimora::studio::shell::DrawingWorkspace workspace;
        workspace.resize(800, 600);
        workspace.show();
        workspace.activateWindow();
        QWidget* surface = workspace.interactionSurface();
        surface->setFocus(Qt::TabFocusReason);
        QCoreApplication::processEvents();
        auto* accessible = QAccessible::queryAccessibleInterface(surface);
        if (accessible == nullptr) {
            QFAIL("Missing required test object: accessible");
        }
        QVERIFY(accessible->isValid());
        QVERIFY2(!accessible->text(QAccessible::Name).trimmed().isEmpty(),
                 "The drafting canvas needs a meaningful accessible name.");
        QVERIFY2(accessible->state().focusable,
                 "The drafting canvas must be keyboard-focusable.");
        QTRY_VERIFY_WITH_TIMEOUT(surface->hasFocus(), 3000);
        QVERIFY(accessible->state().focused);
    }

    void enabledShellControlsExposeNames() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("accessibility.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        window.show();
        // Exercise the command dock as well as native menus and the drawing surface.
        auto* completer = window.findChild<QCompleter*>(
            QStringLiteral("aimora.command-completer"));
        QVERIFY(completer != nullptr);
        auto* editor = qobject_cast<QLineEdit*>(completer->widget());
        QVERIFY(editor != nullptr);
        for (QWidget* view = editor; view != nullptr; view = view->parentWidget()) {
            view->show();
        }
        editor->setFocus();
        QCoreApplication::processEvents();
        auto* rootInterface = QAccessible::queryAccessibleInterface(&window);
        if (rootInterface == nullptr) {
            QFAIL("Missing required test object: rootInterface");
        }
        QVERIFY(rootInterface->isValid());
        QVector<QAccessibleInterface*> pending{rootInterface};
        // Native macOS menu items belong to the application accessibility tree.
        if (auto* menu = QAccessible::queryAccessibleInterface(window.menuBar())) {
            pending.append(menu);
        }
        for (auto* control : window.findChildren<QWidget*>()) {
            if (control->isVisible() && control->isEnabled()) {
                pending.append(QAccessible::queryAccessibleInterface(control));
            }
        }
        QSet<QAccessibleInterface*> visited;
        qsizetype namedControls = 0;
        while (!pending.isEmpty()) {
            auto* accessible = pending.takeLast();
            if (accessible == nullptr || visited.contains(accessible)) {
                continue;
            }
            visited.insert(accessible);
            QVERIFY2(visited.size() <= 4096, "The shell accessibility tree must be bounded.");
            QVERIFY(accessible->isValid());
            const auto state = accessible->state();
            const auto role = accessible->role();
            const bool interactive =
                role == QAccessible::EditableText || role == QAccessible::ComboBox ||
                role == QAccessible::Button || role == QAccessible::CheckBox ||
                role == QAccessible::RadioButton || role == QAccessible::SpinBox ||
                role == QAccessible::MenuItem;
            if (interactive && !state.invisible && !state.disabled) {
                const QString name = accessible->text(QAccessible::Name).trimmed();
                const QString diagnostic =
                    QStringLiteral("Enabled accessibility role %1 has no name.")
                        .arg(static_cast<int>(role));
                QVERIFY2(!name.isEmpty(), qPrintable(diagnostic));
                ++namedControls;
            }
            for (int child = 0; child < accessible->childCount(); ++child) {
                pending.append(accessible->child(child));
            }
        }
        QVERIFY2(namedControls > 0, "The shell must expose enabled named controls.");
        qInfo("Checked %lld accessible shell nodes and %lld enabled named controls",
              static_cast<long long>(visited.size()), static_cast<long long>(namedControls));
    }
};
} // namespace

QTEST_MAIN(ShellAccessibilityTests)
#include "accessibility_tests.moc"
