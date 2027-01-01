// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/inspector/schema_inspector_widget.hpp"
#include "aimora/studio/protocol/service_process.hpp"
#include "aimora/studio/renderer/scene_surface.hpp"
#include "aimora/studio/shell/drawing_scene_transport.hpp"
#include "aimora/studio/shell/local_service_configuration.hpp"
#include "aimora/studio/shell/sheet_plot.hpp"
#include "aimora/studio/shell/studio_shell.hpp"
#include "aimora/studio/themes/theme_system.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QFontInfo>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLineF>
#include <QList>
#include <QListView>
#include <QMap>
#include <QMessageBox>
#include <QMimeData>
#include <QPixmap>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStatusBar>
#include <QTableView>
#include <QTemporaryDir>
#include <QTest>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QTransform>
#include <QTreeWidget>
#include <QWheelEvent>
#include <QMouseEvent>
#include <QWindow>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>

using aimora::studio::protocol::ServiceClient;
using aimora::studio::protocol::ServiceLaunchConfiguration;
using aimora::studio::protocol::ServiceProcess;
using aimora::studio::protocol::generated::Method;

class JuliaDraftingIntegrationTests final : public QObject {
    Q_OBJECT

  private:
    // Use window coordinates so hover is delivered before the next keystroke.
    static void hoverWindow(QWindow* handle, const QPoint& point) {
        QVERIFY(handle);
        QMouseEvent hover{QEvent::MouseMove, QPointF{point}, QPointF{handle->mapToGlobal(point)},
                          Qt::NoButton, Qt::NoButton, Qt::NoModifier};
        QApplication::sendEvent(handle, &hover);
    }

    // Qt test output may be routed solely to XML on Windows. Flush a synthetic
    // milestone independently of the test logger, even if the runner stops early.
    static void drawingProgress(const QString& event) {
        const auto path = qEnvironmentVariable("AIMORA_EQUIPMENT_PROGRESS_FILE");
        if (!path.isEmpty()) {
            QFile file(path);
            const auto line = event.toUtf8() + '\n';
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Append));
            QCOMPARE(file.write(line), line.size());
            QVERIFY(file.flush());
        }
        qInfo().noquote() << event;
    }

    // A modal error during this validation is itself a failure. Record the event
    // and let the test report it instead of waiting for an unattended dialog.
    class ValidationEvents final : public QObject {
      public:
        bool unexpectedDialog = false;
        explicit ValidationEvents(ServiceClient& client) : client_(client) {
            qApp->installEventFilter(this);
            connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* target) {
                mark(qobject_cast<QLineEdit*>(target) ? QStringLiteral("focus-editor")
                                                      : QStringLiteral("focus-other"));
            });
            // The Inspector was bound first. This direct callback runs after it.
            connect(
                &client_, &ServiceClient::responseReceived, this, [this](const QString&, bool ok) {
                    mark(ok ? QStringLiteral("accepted-return")
                            : QStringLiteral("rejected-return"));
                    QTimer::singleShot(0, this, [this] { mark(QStringLiteral("queued-return")); });
                });
        }
        void mark(const QString& event) const {
            if (qEnvironmentVariableIsSet("AIMORA_EQUIPMENT_PROGRESS"))
                drawingProgress(QStringLiteral("Drawing validation %1 %2")
                                    .arg(event)
                                    .arg(client_.pendingRequestCount()));
        }

      private:
        bool eventFilter(QObject* object, QEvent* event) override {
            if (event->type() != QEvent::Show)
                return false;
            if (auto* box = qobject_cast<QDialog*>(object); box && box->isModal()) {
                unexpectedDialog = true;
                mark(qobject_cast<QMessageBox*>(box) ? QStringLiteral("unexpected-message")
                                                     : QStringLiteral("unexpected-dialog"));
                QTimer::singleShot(0, box, &QDialog::reject);
            } else if (object->objectName() == QStringLiteral("aimora.inspector.fieldError")) {
                mark(QStringLiteral("inline-visible"));
            }
            return false;
        }
        ServiceClient& client_;
    };

    static void
    captureWindow(QWidget& window, const QString& series, int frame, const QString& name) {
        if (qEnvironmentVariableIsSet("AIMORA_EQUIPMENT_PROGRESS"))
            drawingProgress(
                QStringLiteral("Drawing stage %1 %2 %3").arg(series).arg(frame).arg(name));
        const auto output = qEnvironmentVariable("AIMORA_EQUIPMENT_CAPTURE_DIRECTORY");
        if (output.isEmpty())
            return;
        QCoreApplication::processEvents();
        const auto file = QStringLiteral("%1-%2-%3.png")
                              .arg(series)
                              .arg(frame, 2, 10, QLatin1Char('0'))
                              .arg(name);
        const auto origin = window.mapToGlobal(QPoint{});
        const auto image =
            window.screen()->grabWindow(0, origin.x(), origin.y(), window.width(), window.height());
        QVERIFY(image.save(QDir(output).filePath(file)));
    }

    static void windingTables(QWidget& window, bool populate) {
        const QMap<QString, QMap<QString, QString>> expected{
            {QStringLiteral("loading"),
             {{QStringLiteral("primary"), QStringLiteral("0.63")},
              {QStringLiteral("secondary"), QStringLiteral("0.53")},
              {QStringLiteral("tertiary"), QStringLiteral("0.1")}}},
            {QStringLiteral("saturation"),
             {{QStringLiteral("current_A"), QStringLiteral("1.5")},
              {QStringLiteral("line_kV"), QStringLiteral("11")}}},
            {QStringLiteral("tap_schedule"),
             {{QStringLiteral("position"), QStringLiteral("-1")},
              {QStringLiteral("signed_ratio"), QStringLiteral("0.975")}}}};
        auto* jump = window.findChild<QComboBox*>(QStringLiteral("aimora.inspector.jump"));
        QVERIFY(jump && jump->isVisible());
        for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
            const auto path = QStringLiteral("nameplate.") + it.key();
            const auto row = jump->findData(path);
            QVERIFY(row >= 0);
            jump->setCurrentIndex(row);
            emit jump->activated(row);
            auto* table =
                window.findChild<QTableView*>(QStringLiteral("aimora.inspector.field.") + path);
            QVERIFY(table && table->isVisible());
            auto* model = table->model();
            QCOMPARE(model->rowCount(), 1);
            QCOMPARE(model->columnCount(), 1 + it.value().size());
            QSet<QString> seen;
            for (int col = 1; col < model->columnCount(); ++col) {
                const auto cell = model->index(0, col);
                const auto header = model->headerData(col, Qt::Horizontal).toString();
                QVERIFY(it.value().contains(header));
                QVERIFY(!seen.contains(header));
                seen.insert(header);
                const auto text = it.value().value(header);
                if (!populate) {
                    QCOMPARE(cell.data().toString(), text);
                    continue;
                }
                QVERIFY(cell.data().toString().isEmpty());
                table->setFocus();
                table->setCurrentIndex(cell);
                table->scrollTo(cell);
                QCOMPARE(table->currentIndex(), cell);
                QVERIFY(cell.flags().testFlag(Qt::ItemIsEditable));
                const auto point = table->visualRect(cell).center();
                QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, point);
                auto* history =
                    window.findChild<QAction*>(QStringLiteral("aimora.command-history"));
                QVERIFY(history);
                QSignalSpy opened(history, &QAction::triggered);
                if (col == 2)
                    QTest::keyClick(table, Qt::Key_F2);
                else
                    QTest::mouseDClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, point);
                QCOMPARE(opened.count(), 0);
                qInfo() << path << header << cell << "active" << window.isActiveWindow() << "focus"
                        << QApplication::focusWidget() << "editors"
                        << table->findChildren<QLineEdit*>();
                QTRY_VERIFY(qobject_cast<QLineEdit*>(QApplication::focusWidget()) &&
                            table->isAncestorOf(QApplication::focusWidget()));
                auto* entry = qobject_cast<QLineEdit*>(QApplication::focusWidget());
                QCOMPARE(table->indexAt(entry->mapTo(table->viewport(), entry->rect().center())),
                         cell);
                QTest::keyClicks(entry, text);
                QCOMPARE(entry->text(), text);
                if (it.key() != QStringLiteral("tap_schedule") || col + 1 < model->columnCount()) {
                    QTest::keyClick(entry, Qt::Key_Return);
                    QTRY_COMPARE(cell.data().toString(), text);
                } else {
                    QVERIFY(cell.data().toString().isEmpty());
                    QVERIFY(entry->hasFocus());
                }
            }
        }
    }

    static void exerciseFeeder(aimora::studio::shell::StudioMainWindow& window,
                               ServiceClient& client,
                               const QString& path,
                               bool industrial) {
        auto* workspace = window.drawingWorkspace();
        auto* surface = workspace->interactionSurface();
        QSignalSpy replies(&client, &ServiceClient::responseReceived);
        const auto latest = [&]() {
            for (auto it = replies.crbegin(); it != replies.crend(); ++it) {
                const auto data = it->at(2).toJsonObject();
                if (data.contains(QStringLiteral("drawing_scene")))
                    return data;
            }
            return QJsonObject{};
        };
        const auto activateView = [&](const QString& name) {
            for (auto* action : window.findChildren<QAction*>()) {
                if (action->text() == name && action->isEnabled()) {
                    action->trigger();
                    return true;
                }
            }
            return false;
        };
        if (industrial) {
            QVERIFY(activateView(QStringLiteral("Panel LP-2 outgoing ways · model")));
            QTRY_COMPARE_WITH_TIMEOUT(latest().value(QStringLiteral("drawing_view_id")).toString(),
                                      QStringLiteral("model.panel"),
                                      180000);
        }
        const auto pixel = [&](QPointF position) {
            return workspace->precisionViewport().pixelPoint(position, surface->size()).toPoint();
        };
        int frame = 0;
        const auto capture = [&](const QString& name) {
            captureWindow(window,
                          industrial ? QStringLiteral("panel") : QStringLiteral("blank"),
                          ++frame,
                          name);
        };
        const auto port = [&](const QString& label) {
            const auto scene = latest().value(QStringLiteral("drawing_scene")).toObject();
            for (const auto instance : scene.value(QStringLiteral("symbol_instances")).toArray())
                for (const auto pin :
                     instance.toObject().value(QStringLiteral("electrical_ports")).toArray())
                    if (pin.toObject().value(QStringLiteral("label")).toString() == label)
                        return pin.toObject();
            return QJsonObject{};
        };
        const auto position = [](const QJsonObject& pin) {
            const auto xy = pin.value(QStringLiteral("point")).toArray();
            return QPointF(xy.at(0).toDouble(), xy.at(1).toDouble());
        };
        const auto place = [&](QPointF target,
                               const QString& name,
                               const QString& terminal,
                               QPointF offset,
                               bool mouse) {
            const auto where = pixel(target);
            QVERIFY(surface->rect().contains(where));
            const auto before = window.semanticRevision();
            const auto count = workspace->dispatchedCanonicalEditCount();
            hoverWindow(window.windowHandle(), surface->mapTo(&window, where));
            if (mouse)
                QTest::mouseDClick(surface, Qt::LeftButton, Qt::NoModifier, where);
            else
                QTest::keyClicks(surface, name.left(1));
            QTRY_VERIFY(QApplication::activePopupWidget());
            auto* popup = QApplication::activePopupWidget();
            auto* search = popup->findChild<QLineEdit*>();
            auto* list = popup->findChild<QListView*>();
            QVERIFY(search && list);
            QCOMPARE(search->text(), mouse ? QString{} : name.left(1));
            QTest::keyClicks(search, mouse ? name : name.mid(1));
            QTRY_VERIFY(list->currentIndex().isValid());
            if (name == QStringLiteral("busbar")) {
                auto* models =
                    popup->findChild<QComboBox*>(QStringLiteral("aimora.catalog.quick.model"));
                QVERIFY(models && models->isVisible());
                QCOMPARE(models->count(), 2);
                QVERIFY(models->currentText().contains(QStringLiteral("1 terminal")));
                models->setFocus();
                QTest::keyClick(models, Qt::Key_Down);
                QVERIFY(models->currentText().contains(QStringLiteral("5 terminals")));
                QCOMPARE(models->currentData()
                             .toJsonObject()
                             .value(QStringLiteral("terminals"))
                             .toArray()
                             .size(),
                         5);
                QVERIFY(models->itemIcon(0).pixmap(42, 30).toImage() !=
                        models->itemIcon(1).pixmap(42, 30).toImage());
                QCOMPARE(list->currentIndex()
                             .data(Qt::DecorationRole)
                             .value<QIcon>()
                             .pixmap(42, 30)
                             .toImage(),
                         models->itemIcon(1).pixmap(42, 30).toImage());
            }
            const auto item = list->visualRect(list->currentIndex()).center();
            QTest::mouseMove(list->viewport(), item);
            capture(name + QStringLiteral("-preview"));
            if (mouse)
                QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, item);
            else
                QTest::keyClick(search, Qt::Key_Return);
            QTRY_VERIFY(!QApplication::activePopupWidget());
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before, 180000);
            QCOMPARE(workspace->dispatchedCanonicalEditCount(), count + 1);
            QVERIFY(!port(terminal).isEmpty());
            qInfo() << name << "pin" << position(port(terminal)) << "requested" << target + offset;
            QVERIFY(QLineF(position(port(terminal)), target + offset).length() < 1.5);
            capture(name);
        };
        const QPointF base = industrial ? QPointF{320, 510} : QPointF{0, -100};
        const auto breaker = QStringLiteral("Q1 · outgoing");
        const auto from = QStringLiteral("W1 · from");
        const auto to = QStringLiteral("W1 · to");
        const auto load = QStringLiteral("L1 · supply");
        const auto spare = QStringLiteral("Q35 · outgoing");
        const auto verticalFrom = QStringLiteral("W2 · from");
        const auto verticalTo = QStringLiteral("W2 · to");
        const auto verticalLoad = QStringLiteral("L2 · supply");
        const auto repeatVertical = [&](int y, int turns, const QString& pin) {
            const auto before = window.semanticRevision();
            // The existing way lies halfway between two 10-unit snap columns.
            const auto where = pixel({580.0, turns == 1 ? 350.0 : 440.0});
            QVERIFY(surface->rect().contains(where));
            QTest::keyClick(surface, Qt::Key_Return, Qt::ShiftModifier);
            for (int i = 0; i < turns; ++i)
                QTest::keyClick(surface, Qt::Key_R);
            hoverWindow(window.windowHandle(), surface->mapTo(&window, where));
            QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, where);
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before, 180000);
            QVERIFY(port(pin).value(QStringLiteral("open")).toBool());
            const QPointF target(575, y - 10);
            const auto offset = target - position(port(pin));
            qInfo() << pin << "grid pin" << position(port(pin)) << "move by" << offset;
            if (!offset.isNull()) {
                const auto placed = window.semanticRevision();
                const auto move = [&] {
                    return window.findChild<QPushButton*>(
                        QStringLiteral("aimora.inspector.moveBy"));
                };
                auto* heading =
                    window.findChild<QLabel*>(QStringLiteral("aimora.inspector.identity"));
                QVERIFY(heading);
                const auto tag = pin.section(QLatin1Char(' '), 0, 0) + QLatin1Char(' ');
                // The new form can be visible before the scroll area lays out its
                // rows. Require a real pointer target for this selection.
                const auto ready = [&] {
                    auto* button = move();
                    if (!heading->text().startsWith(tag) || !button || !button->isEnabled() ||
                        !button->isVisible() ||
                        !button->visibleRegion().contains(button->rect().center()))
                        return false;
                    return window.childAt(button->mapTo(&window, button->rect().center())) ==
                           button;
                };
                QTRY_VERIFY_WITH_TIMEOUT(ready(), 120000);
                const auto buttonPoint = [&] {
                    return move()->mapTo(&window, move()->rect().center());
                };
                hoverWindow(window.windowHandle(), buttonPoint());
                QTRY_VERIFY_WITH_TIMEOUT(ready(), 120000);
                capture(QStringLiteral("align"));
                QCOMPARE(workspace->selection().size(), 1);
                QVERIFY(workspace->pendingEquipmentPins().isEmpty());
                const auto requests = workspace->dispatchedCanonicalEditCount();
                const auto responses = replies.size();
                QSignalSpy clicked(move(), &QPushButton::clicked);
                QTimer::singleShot(0, move(), [offset] {
                    if (auto* dialog =
                            qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                        const auto input = QStringLiteral("%1,%2").arg(offset.x()).arg(offset.y());
                        auto* edit = dialog->findChild<QLineEdit*>();
                        if (edit)
                            QTest::keyClicks(edit, input);
                        dialog->accept();
                        QVERIFY(edit);
                        QCOMPARE(dialog->textValue(), input);
                    }
                });
                const QPoint point = buttonPoint();
                auto* handle = window.windowHandle();
                QVERIFY(handle);
                const QPointF global{handle->mapToGlobal(point)};
                QMouseEvent press{QEvent::MouseButtonPress, QPointF{point}, global,
                                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
                QApplication::sendEvent(handle, &press);
                QMouseEvent release{QEvent::MouseButtonRelease, QPointF{point}, global,
                                    Qt::LeftButton, Qt::NoButton, Qt::NoModifier};
                QApplication::sendEvent(handle, &release);
                QCOMPARE(clicked.count(), 1);
                QCOMPARE(workspace->dispatchedCanonicalEditCount(), requests + 1);
                QTRY_VERIFY_WITH_TIMEOUT(replies.size() > responses, 180000);
                QVERIFY2(replies.last().at(1).toBool(),
                         qPrintable(replies.last().at(4).toString()));
                QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != placed, 180000);
            }
            QCOMPARE(position(port(pin)), target);
            capture(turns == 1 ? QStringLiteral("vertical-cable")
                               : QStringLiteral("vertical-load"));
        };
        const auto node = [&](const QString& label) {
            const auto at = port(label).value(QStringLiteral("point"));
            const auto scene = latest().value(QStringLiteral("drawing_scene")).toObject();
            QString nodeId;
            for (const auto& entry : scene.value(QStringLiteral("items")).toArray()) {
                const auto row = entry.toObject();
                if (!row.contains(QStringLiteral("electrical_node")) ||
                    row.value(QStringLiteral("points")).toArray().first() != at)
                    continue;
                if (!nodeId.isEmpty())
                    return QString{};
                nodeId = row.value(QStringLiteral("electrical_node")).toString();
            }
            return nodeId;
        };
        const auto upstream = QStringLiteral("Q35 · incoming");
        const auto supply = QStringLiteral("W21 · to");
        const auto bus = node(upstream);
        const auto feed = node(supply);
        capture(QStringLiteral("start"));
        if (industrial) {
            const auto selectBoard = [&]() {
                QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, pixel({125, 223}));
                QCOMPARE(workspace->selection().size(), 1);
            };
            auto* board = window.commandAction(QStringView{u"electrical.board"});
            QVERIFY(board && board->isEnabled());
            selectBoard();
            const auto editBoard = [&](bool convert, bool cancel, bool extend = false) {
                const auto initialRevision = window.semanticRevision();
                bool ready = false;
                QObject timerContext;
                QTimer::singleShot(0, &timerContext, [&]() {
                    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                    if (!dialog)
                        return;
                    auto* buttons = dialog->findChild<QDialogButtonBox*>();
                    auto* ok = buttons ? buttons->button(QDialogButtonBox::Ok) : nullptr;
                    if (!ok) {
                        dialog->reject();
                        return;
                    }
                    if (!ok->isEnabled()) {
                        if (convert) {
                            auto* leads =
                                dialog->findChild<QComboBox*>(QStringLiteral("aimora.board.lead"));
                            if (leads && leads->count() == 6 && leads->currentIndex() == -1) {
                                QTest::keyClick(leads, Qt::Key_Down);
                                ready = leads->currentText().contains(bus);
                            }
                        } else {
                            auto* x =
                                dialog->findChild<QLineEdit*>(QStringLiteral("aimora.board.x"));
                            auto* count =
                                dialog->findChild<QSpinBox*>(QStringLiteral("aimora.board.count"));
                            auto* step = dialog->findChild<QLineEdit*>(
                                QStringLiteral("aimora.board.spacing"));
                            auto* grow = dialog->findChild<QCheckBox*>(
                                QStringLiteral("aimora.board.extend"));
                            if (x && count && step && grow && grow->isVisible() &&
                                !grow->isChecked()) {
                                if (extend)
                                    QTest::keyClick(grow, Qt::Key_Space);
                                QTest::keyClicks(x, extend ? "45" : "140");
                                QTest::keyClick(count, Qt::Key_Up);
                                QTest::keyClicks(step, extend ? "560" : "140");
                                ready = count->value() == 2 && step->isEnabled() &&
                                        grow->isChecked() == extend;
                            }
                        }
                    }
                    ready = ready && ok->isEnabled();
                    if (cancel || !ready)
                        dialog->reject();
                    else
                        QTest::mouseClick(ok, Qt::LeftButton);
                });
                board->trigger();
                QVERIFY(ready);
                if (cancel)
                    QCOMPARE(window.semanticRevision(), initialRevision);
                else
                    QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != initialRevision, 180000);
            };
            editBoard(true, true);
            if (QTest::currentTestFailed())
                return;
            editBoard(true, false);
            if (QTest::currentTestFailed())
                return;
            QCOMPARE(
                port(QStringLiteral("Connected board tap")).value(QStringLiteral("id")).toString(),
                bus);
            const auto boardPoints = [&]() {
                const auto scene = latest().value(QStringLiteral("drawing_scene")).toObject();
                for (const auto& entry : scene.value(QStringLiteral("items")).toArray()) {
                    const auto item = entry.toObject();
                    if (item.value(QStringLiteral("owner_id")).toString() ==
                        QStringLiteral("line.panel.distribution"))
                        return item.value(QStringLiteral("points")).toArray();
                }
                return QJsonArray{};
            };
            const QJsonArray originalEnds{QJsonArray{57, 223}, QJsonArray{593, 223}};
            const QJsonArray newEnds{QJsonArray{45, 223}, QJsonArray{605, 223}};
            QCOMPARE(boardPoints(), originalEnds);
            selectBoard();
            editBoard(false, true, true);
            QCOMPARE(boardPoints(), originalEnds);
            editBoard(false, false, true);
            if (QTest::currentTestFailed())
                return;
            QCOMPARE(boardPoints(), newEnds);
            QCOMPARE(node(upstream), bus);
            QCOMPARE(node(supply), feed);
            QCOMPARE(
                port(QStringLiteral("Available board tap")).value(QStringLiteral("id")).toString(),
                bus);
            QTest::mouseMove(surface, pixel({430, 175}));
            capture(QStringLiteral("extended-board"));
            const auto history = [&](QStringView command, const QJsonArray& ends) {
                auto* action = window.commandAction(command);
                QVERIFY(action && action->isEnabled());
                const auto responses = replies.size();
                action->trigger();
                QTRY_VERIFY_WITH_TIMEOUT(replies.size() > responses, 180000);
                QVERIFY2(replies.at(responses).at(1).toBool(),
                         qPrintable(replies.at(responses).at(4).toString()));
                QTRY_COMPARE_WITH_TIMEOUT(boardPoints(), ends, 180000);
                QCOMPARE(node(upstream), bus);
                QCOMPARE(node(supply), feed);
            };
            const auto freeTap = [&](const QString& x) {
                const auto scene = latest().value(QStringLiteral("drawing_scene")).toObject();
                for (const auto& entry :
                     scene.value(QStringLiteral("symbol_instances")).toArray()) {
                    const auto tap = entry.toObject();
                    if (tap.value(QStringLiteral("movable_tap_x")).toString() == x &&
                        tap.value(QStringLiteral("bus_section")).toString() ==
                            QStringLiteral("line.panel.distribution"))
                        return tap.value(QStringLiteral("projection_id")).toString();
                }
                return QString{};
            };
            const auto leftTap = freeTap(QStringLiteral("45"));
            const auto rightTap = freeTap(QStringLiteral("605"));
            QVERIFY(!leftTap.isEmpty() && !rightTap.isEmpty() && leftTap != rightTap);
            const auto moveTap = [&](bool cancel) {
                const auto initialRevision = window.semanticRevision();
                bool ready = false;
                QObject context;
                QTimer::singleShot(0, &context, [&]() {
                    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                    if (!dialog)
                        return;
                    auto* actions =
                        dialog->findChild<QComboBox*>(QStringLiteral("aimora.board.action"));
                    auto* destination =
                        dialog->findChild<QLineEdit*>(QStringLiteral("aimora.board.destination"));
                    auto* buttons = dialog->findChild<QDialogButtonBox*>();
                    auto* grow =
                        dialog->findChild<QCheckBox*>(QStringLiteral("aimora.board.extend"));
                    if (actions && destination && buttons && grow && actions->count() == 7 &&
                        actions->currentIndex() == 0 && !destination->isVisible() &&
                        grow->isVisible()) {
                        const int index = actions->findData(leftTap);
                        if (index > 0 && actions->findData(rightTap) > 0) {
                            for (int step = 0; step < index; ++step)
                                QTest::keyClick(actions, Qt::Key_Down);
                            auto* ok = buttons->button(QDialogButtonBox::Ok);
                            if (actions->currentData().toString() == leftTap && !ok->isEnabled() &&
                                destination->isVisible() && !grow->isVisible()) {
                                QTest::keyClicks(destination, "125.125");
                                ready = ok->isEnabled();
                            }
                        }
                    }
                    if (!ready || cancel)
                        dialog->reject();
                    else
                        QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton);
                });
                board->trigger();
                QVERIFY(ready);
                if (cancel)
                    QCOMPARE(window.semanticRevision(), initialRevision);
                else
                    QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != initialRevision, 180000);
            };
            selectBoard();
            moveTap(true);
            QCOMPARE(freeTap(QStringLiteral("45")), leftTap);
            moveTap(false);
            if (QTest::currentTestFailed())
                return;
            QCOMPARE(freeTap(QStringLiteral("125.125")), leftTap);
            QCOMPARE(freeTap(QStringLiteral("605")), rightTap);
            QCOMPARE(boardPoints(), newEnds);
            QCOMPARE(node(upstream), bus);
            QCOMPARE(node(supply), feed);
            QTest::mouseMove(surface, pixel({430, 175}));
            capture(QStringLiteral("moved-tap"));
            history(u"edit.undo", newEnds);
            QCOMPARE(freeTap(QStringLiteral("45")), leftTap);
            history(u"edit.redo", newEnds);
            QCOMPARE(freeTap(QStringLiteral("125.125")), leftTap);
            history(u"edit.undo", newEnds);
            QCOMPARE(freeTap(QStringLiteral("45")), leftTap);
            const auto removeTap = [&](bool cancel) {
                const auto initialRevision = window.semanticRevision();
                bool ready = false;
                QObject context;
                QTimer::singleShot(0, &context, [&]() {
                    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                    if (!dialog)
                        return;
                    auto* choices =
                        dialog->findChild<QComboBox*>(QStringLiteral("aimora.board.action"));
                    auto* confirm = dialog->findChild<QCheckBox*>(
                        QStringLiteral("aimora.board.confirmRemoval"));
                    auto* buttons = dialog->findChild<QDialogButtonBox*>();
                    auto* destination =
                        dialog->findChild<QLineEdit*>(QStringLiteral("aimora.board.destination"));
                    auto* ok = buttons ? buttons->button(QDialogButtonBox::Ok) : nullptr;
                    if (choices && confirm && ok && destination && !confirm->isVisible()) {
                        for (int row = 1; row < choices->count(); ++row) {
                            QTest::keyClick(choices, Qt::Key_Down);
                            if (choices->currentData().toString() != leftTap ||
                                !confirm->isVisible())
                                continue;
                            if (!ok->isEnabled() && !confirm->isChecked() &&
                                !destination->isVisible()) {
                                QTest::keyClick(confirm, Qt::Key_Space);
                                QTest::keyClick(choices, Qt::Key_Up);
                                QTest::keyClick(choices, Qt::Key_Down);
                                if (!confirm->isChecked() && !ok->isEnabled()) {
                                    QTest::keyClick(confirm, Qt::Key_Space);
                                    ready = ok->isEnabled() && confirm->isChecked();
                                }
                            }
                            break;
                        }
                    }
                    if (!ready || cancel)
                        dialog->reject();
                    else
                        QTest::mouseClick(ok, Qt::LeftButton);
                });
                board->trigger();
                QVERIFY(ready);
                if (cancel)
                    QCOMPARE(window.semanticRevision(), initialRevision);
                else
                    QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != initialRevision, 180000);
            };
            const auto leftPresent = [&]() {
                const auto scene = latest().value(QStringLiteral("drawing_scene")).toObject();
                for (const auto& entry :
                     scene.value(QStringLiteral("symbol_instances")).toArray()) {
                    if (entry.toObject().value(QStringLiteral("projection_id")).toString() ==
                        leftTap)
                        return true;
                }
                return false;
            };
            selectBoard();
            removeTap(true);
            QCOMPARE(freeTap(QStringLiteral("45")), leftTap);
            QVERIFY(leftPresent());
            removeTap(false);
            if (QTest::currentTestFailed())
                return;
            QVERIFY(!leftPresent());
            QVERIFY(freeTap(QStringLiteral("45")).isEmpty());
            QCOMPARE(freeTap(QStringLiteral("605")), rightTap);
            QCOMPARE(boardPoints(), newEnds);
            QCOMPARE(node(upstream), bus);
            QCOMPARE(node(supply), feed);
            capture(QStringLiteral("removed-tap"));
            history(u"edit.undo", newEnds);
            QCOMPARE(freeTap(QStringLiteral("45")), leftTap);
            history(u"edit.redo", newEnds);
            QVERIFY(!leftPresent());
            QVERIFY(freeTap(QStringLiteral("45")).isEmpty());
            history(u"edit.undo", newEnds);
            QCOMPARE(freeTap(QStringLiteral("45")), leftTap);
            history(u"edit.undo", originalEnds);
            if (QTest::currentTestFailed())
                return;
            history(u"edit.redo", newEnds);
            if (QTest::currentTestFailed())
                return;
            history(u"edit.undo", originalEnds);
            if (QTest::currentTestFailed())
                return;
            selectBoard();
            editBoard(false, false);
            if (QTest::currentTestFailed())
                return;
            QCOMPARE(
                port(QStringLiteral("Available board tap")).value(QStringLiteral("id")).toString(),
                bus);
            QVERIFY(
                port(QStringLiteral("Available board tap")).value(QStringLiteral("open")).toBool());
            capture(QStringLiteral("registered-board"));
            const auto namedTap = freeTap(QStringLiteral("140"));
            QVERIFY(!namedTap.isEmpty());
            const auto addBreaker = [&](bool cancel) {
                const auto initialRevision = window.semanticRevision();
                bool ready = false;
                QObject context;
                QTimer::singleShot(0, &context, [&]() {
                    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                    if (!dialog)
                        return;
                    auto* choices =
                        dialog->findChild<QComboBox*>(QStringLiteral("aimora.board.action"));
                    auto* confirm =
                        dialog->findChild<QCheckBox*>(QStringLiteral("aimora.board.confirmBay"));
                    auto* buttons = dialog->findChild<QDialogButtonBox*>();
                    auto* ok = buttons ? buttons->button(QDialogButtonBox::Ok) : nullptr;
                    if (choices && confirm && ok && !confirm->isVisible()) {
                        for (int row = 1; row < choices->count(); ++row) {
                            QTest::keyClick(choices, Qt::Key_Down);
                            if (choices->currentData().toString() != namedTap ||
                                !confirm->isVisible())
                                continue;
                            if (!ok->isEnabled() && !confirm->isChecked()) {
                                QTest::keyClick(confirm, Qt::Key_Space);
                                QTest::keyClick(choices, Qt::Key_Up);
                                QTest::keyClick(choices, Qt::Key_Down);
                                if (!confirm->isChecked() && !ok->isEnabled()) {
                                    QTest::keyClick(confirm, Qt::Key_Space);
                                    ready = ok->isEnabled() && confirm->isChecked();
                                }
                            }
                            break;
                        }
                    }
                    if (!ready || cancel)
                        dialog->reject();
                    else
                        QTest::mouseClick(ok, Qt::LeftButton);
                });
                board->trigger();
                QVERIFY(ready);
                if (cancel)
                    QCOMPARE(window.semanticRevision(), initialRevision);
                else
                    QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != initialRevision, 180000);
            };
            // The new ring at X=140 is selectable. Hit the clear span to its right.
            QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, pixel({175, 223}));
            const auto selectedIds = workspace->selection().selectedIds();
            QCOMPARE(selectedIds.size(), 1);
            const auto boardItems = latest()
                                        .value(QStringLiteral("drawing_scene"))
                                        .toObject()
                                        .value(QStringLiteral("items"))
                                        .toArray();
            QVERIFY(std::any_of(boardItems.begin(), boardItems.end(), [&](const auto& entry) {
                const auto item = entry.toObject();
                return item.value(QStringLiteral("owner_id")).toString() ==
                           QStringLiteral("line.panel.distribution") &&
                       item.value(QStringLiteral("item_id")).toString().toULongLong() ==
                           selectedIds.first();
            }));
            addBreaker(true);
            if (QTest::currentTestFailed())
                return;
            QCOMPARE(freeTap(QStringLiteral("140")), namedTap);
            addBreaker(false);
            if (QTest::currentTestFailed())
                return;
            const auto checkBreaker = [&]() {
                QCOMPARE(boardPoints(), originalEnds);
                QCOMPARE(node(upstream), bus);
                QCOMPARE(node(supply), feed);
                QCOMPARE(node(QStringLiteral("Q1 · incoming")), bus);
                QVERIFY(
                    port(QStringLiteral("Q1 · outgoing")).value(QStringLiteral("open")).toBool());
                QVERIFY(freeTap(QStringLiteral("140")).isEmpty());
            };
            checkBreaker();
            capture(QStringLiteral("open-bay"));
            const auto openRevision = window.semanticRevision();
            QTest::keyClick(surface, Qt::Key_Escape);
            auto* connectBay = window.commandAction(QStringView{u"electrical.connect"});
            QVERIFY(connectBay && connectBay->isEnabled());
            connectBay->trigger();
            const auto freeEnd = position(port(QStringLiteral("Q1 · outgoing")));
            QCOMPARE(freeEnd, QPointF(140, 276));
            const auto openPrompt = QStringLiteral("Q1 · outgoing (open)");
            QTest::mouseMove(surface, pixel({175, 295}));
            QVERIFY(!window.statusBar()->currentMessage().contains(openPrompt));
            QTest::mouseMove(surface, pixel(freeEnd));
            QTRY_VERIFY(window.statusBar()->currentMessage().contains(openPrompt));
            capture(QStringLiteral("open-outgoing"));
            QTest::keyClick(surface, Qt::Key_Escape);
            QCOMPARE(window.semanticRevision(), openRevision);
            checkBreaker();
            QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, pixel({140, 266}));
            auto* cableAction = window.commandAction(QStringView{u"electrical.bayCable"});
            QVERIFY(cableAction && cableAction->isEnabled());
            const auto extendWay =
                [&](QAction* action, const QString& field, const QString& value, bool cancel) {
                    QObject context;
                    bool ready = false;
                    QTimer::singleShot(0, &context, [&]() {
                        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                        if (!dialog)
                            return;
                        auto* input = dialog->findChild<QLineEdit*>(field);
                        auto* buttons = dialog->findChild<QDialogButtonBox*>();
                        auto* ok = buttons ? buttons->button(QDialogButtonBox::Ok) : nullptr;
                        if (input && ok && !ok->isEnabled() && input->text().isEmpty()) {
                            QTest::keyClicks(input, value);
                            ready = ok->isEnabled();
                        }
                        if (!ready || cancel)
                            dialog->reject();
                        else
                            QTest::mouseClick(ok, Qt::LeftButton);
                    });
                    action->trigger();
                    QVERIFY(ready);
                };
            const auto addCable = [&](bool cancel) {
                extendWay(
                    cableAction, QStringLiteral("aimora.bay.metres"), QStringLiteral("12"), cancel);
            };
            addCable(true);
            if (QTest::currentTestFailed())
                return;
            QCOMPARE(window.semanticRevision(), openRevision);
            checkBreaker();
            addCable(false);
            if (QTest::currentTestFailed())
                return;
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != openRevision, 180000);
            const auto outgoing = QStringLiteral("Q1 · outgoing");
            const auto joint = node(outgoing);
            QVERIFY(!joint.isEmpty() && joint != bus && joint != feed);
            QCOMPARE(node(QStringLiteral("W1 · from")), joint);
            QCOMPARE(node(QStringLiteral("Q1 · incoming")), bus);
            QCOMPARE(node(supply), feed);
            const auto cableEnd = QStringLiteral("W1 · to");
            QVERIFY(port(cableEnd).value(QStringLiteral("open")).toBool());
            QTest::keyClick(surface, Qt::Key_Escape);
            connectBay->trigger();
            const auto endPrompt = cableEnd + QStringLiteral(" (open)");
            QTest::mouseMove(surface, pixel({175, 295}));
            QVERIFY(!window.statusBar()->currentMessage().contains(endPrompt));
            QTest::mouseMove(surface, pixel(position(port(cableEnd))));
            QTRY_VERIFY(window.statusBar()->currentMessage().contains(endPrompt));
            capture(QStringLiteral("open-cable"));
            QTest::keyClick(surface, Qt::Key_Escape);
            const auto cableRevision = window.semanticRevision();
            const auto beforeDemand = replies.size();
            const auto loadPlacements = [&]() {
                int count = 0;
                for (auto i = beforeDemand; i < replies.size(); ++i)
                    if (replies.at(i).at(2).toJsonObject().contains(
                            QStringLiteral("selected_equipment_id")))
                        ++count;
                return count;
            };
            const auto cableCenter =
                (position(port(QStringLiteral("W1 · from"))) + position(port(cableEnd))) / 2;
            QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, pixel(cableCenter));
            auto* loadAction = window.commandAction(QStringView{u"electrical.bayLoad"});
            QVERIFY(loadAction && loadAction->isEnabled());
            const auto addLoad = [&](bool cancel) {
                extendWay(loadAction,
                          QStringLiteral("aimora.bay.destination"),
                          QStringLiteral("Lift"),
                          cancel);
            };
            addLoad(true);
            if (QTest::currentTestFailed())
                return;
            QCOMPARE(window.semanticRevision(), cableRevision);
            QCOMPARE(loadPlacements(), 0);
            QVERIFY(port(cableEnd).value(QStringLiteral("open")).toBool());
            addLoad(false);
            if (QTest::currentTestFailed())
                return;
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != cableRevision, 180000);
            QCOMPARE(loadPlacements(), 1);
            const auto loadNode = node(cableEnd);
            QVERIFY(!loadNode.isEmpty() && loadNode != joint && loadNode != bus);
            const auto checkWay = [&]() {
                QCOMPARE(position(port(load)), QPointF(140, 365));
                QCOMPARE(node(load), loadNode);
                QCOMPARE(node(cableEnd), loadNode);
                QCOMPARE(node(QStringLiteral("W1 · from")), joint);
                QCOMPARE(node(outgoing), joint);
                QCOMPARE(node(QStringLiteral("Q1 · incoming")), bus);
                QCOMPARE(node(supply), feed);
                QCOMPARE(boardPoints(), originalEnds);
            };
            checkWay();
            capture(QStringLiteral("bay-load"));
            history(u"edit.undo", originalEnds);
            QTRY_VERIFY_WITH_TIMEOUT(port(load).isEmpty(), 180000);
            QVERIFY(port(cableEnd).value(QStringLiteral("open")).toBool());
            history(u"edit.undo", originalEnds);
            QTRY_VERIFY_WITH_TIMEOUT(port(cableEnd).isEmpty(), 180000);
            checkBreaker();
            history(u"edit.undo", originalEnds);
            QTRY_COMPARE_WITH_TIMEOUT(freeTap(QStringLiteral("140")), namedTap, 180000);
            history(u"edit.redo", originalEnds);
            QTRY_VERIFY_WITH_TIMEOUT(freeTap(QStringLiteral("140")).isEmpty(), 180000);
            checkBreaker();
            history(u"edit.redo", originalEnds);
            QTRY_COMPARE_WITH_TIMEOUT(node(outgoing), joint, 180000);
            history(u"edit.redo", originalEnds);
            QTRY_COMPARE_WITH_TIMEOUT(node(cableEnd), loadNode, 180000);
            checkWay();
            history(u"edit.undo", originalEnds);
            QTRY_VERIFY_WITH_TIMEOUT(port(load).isEmpty(), 180000);
            history(u"edit.undo", originalEnds);
            QTRY_VERIFY_WITH_TIMEOUT(port(cableEnd).isEmpty(), 180000);
            checkBreaker();
            history(u"edit.redo", originalEnds);
            QTRY_COMPARE_WITH_TIMEOUT(node(outgoing), joint, 180000);
            QCOMPARE(node(QStringLiteral("W1 · from")), joint);
            history(u"edit.undo", originalEnds);
            QTRY_VERIFY_WITH_TIMEOUT(port(cableEnd).isEmpty(), 180000);
            checkBreaker();
            history(u"edit.undo", originalEnds);
            QTRY_COMPARE_WITH_TIMEOUT(freeTap(QStringLiteral("140")), namedTap, 180000);
            history(u"edit.redo", originalEnds);
            QTRY_VERIFY_WITH_TIMEOUT(freeTap(QStringLiteral("140")).isEmpty(), 180000);
            checkBreaker();
            history(u"edit.undo", originalEnds);
            QTRY_COMPARE_WITH_TIMEOUT(freeTap(QStringLiteral("140")), namedTap, 180000);
            QVERIFY(!bus.isEmpty() && !feed.isEmpty() && bus != feed);
            QVERIFY(port(spare).value(QStringLiteral("open")).toBool());
            const auto before = window.semanticRevision();
            QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, pixel({561, 314}));
            QCOMPARE(workspace->selection().size(), 1);
            QTest::keyClick(surface, Qt::Key_Delete);
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before, 180000);
            const auto scene = latest().value(QStringLiteral("drawing_scene")).toObject();
            for (const auto& item : scene.value(QStringLiteral("items")).toArray())
                QVERIFY(item.toObject().value(QStringLiteral("text")).toString() !=
                        QStringLiteral("SPARE"));
            capture(QStringLiteral("spare"));
        }
        place(base - QPointF{130, 0}, QStringLiteral("breaker"), breaker, {10, 0}, false);
        if (QTest::currentTestFailed())
            return;
        place(base, QStringLiteral("cable"), from, {-10, 0}, true);
        if (industrial && !QTest::currentTestFailed())
            repeatVertical(350, 1, verticalFrom);
        if (QTest::currentTestFailed())
            return;
        place(base + QPointF{130, -10}, QStringLiteral("load"), load, {0, 10}, false);
        if (industrial && !QTest::currentTestFailed())
            repeatVertical(435, 2, verticalLoad);
        if (QTest::currentTestFailed())
            return;
        auto* repeat =
            window.findChild<QPushButton*>(QStringLiteral("aimora.canvas.repeatEquipment"));
        QVERIFY(repeat && repeat->isVisible());
        const auto unchanged = window.semanticRevision();
        QTest::keyClick(surface, Qt::Key_Return, Qt::ShiftModifier);
        QTest::mouseMove(surface, pixel(base + QPointF{50, 40}));
        capture(QStringLiteral("repeat"));
        QTest::keyClick(surface, Qt::Key_Escape);
        QCOMPARE(window.semanticRevision(), unchanged);
        const auto wire = [&](const QString& first, const QString& last) {
            const auto before = window.semanticRevision();
            auto* action = window.commandAction(QStringView{u"electrical.connect"});
            QVERIFY(action && action->isEnabled());
            QToolButton* wireButton = nullptr;
            for (auto* button : window.findChildren<QToolButton*>())
                if (button->defaultAction() == action && button->isVisible()) {
                    wireButton = button;
                    break;
                }
            QVERIFY(wireButton);
            QTest::mouseClick(wireButton, Qt::LeftButton);
            for (const auto& label : {first, last}) {
                const auto target = pixel(position(port(label)));
                QTest::mouseMove(surface, target);
                capture(QStringLiteral("snap"));
                QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, target);
            }
            QTest::keyClick(surface, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before, 180000);
            QVERIFY(!port(first).value(QStringLiteral("open")).toBool(true));
            QVERIFY(!port(last).value(QStringLiteral("open")).toBool(true));
            QVERIFY(!node(first).isEmpty());
            QCOMPARE(node(first), node(last));
            capture(QStringLiteral("wired"));
        };
        wire(breaker, from);
        if (QTest::currentTestFailed())
            return;
        wire(to, load);
        if (QTest::currentTestFailed())
            return;
        if (industrial) {
            wire(spare, verticalFrom);
            if (QTest::currentTestFailed())
                return;
            wire(verticalTo, verticalLoad);
            if (QTest::currentTestFailed())
                return;
        }
        const auto wired = window.semanticRevision();
        const auto requests = workspace->dispatchedCanonicalEditCount();
        const auto destination = base + QPointF{30, 0};
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, pixel(base));
        QTest::mouseMove(surface, pixel(destination));
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, pixel(destination));
        QCOMPARE(workspace->dispatchedCanonicalEditCount(), requests + 1);
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != wired, 180000);
        QVERIFY(QLineF(position(port(from)), destination - QPointF{10, 0}).length() < 1.5);
        capture(QStringLiteral("moved"));
        const auto firstTap = QStringLiteral("B1 · tap1");
        const auto wayTap = QStringLiteral("B1 · tap4");
        const auto incoming = QStringLiteral("Q1 · incoming");
        place(base - QPointF{190, 40},
              industrial ? QStringLiteral("busbar") : QStringLiteral("busbar span"),
              firstTap,
              {-100, 0},
              industrial);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(port(wayTap).value(QStringLiteral("open")).toBool());
        wire(wayTap, incoming);
        if (QTest::currentTestFailed())
            return;
        const auto common = node(wayTap);
        QVERIFY(!common.isEmpty() && common != node(breaker));
        const auto branch = QStringLiteral("Q2 · incoming");
        place(base - QPointF{280, 0}, QStringLiteral("breaker"), branch, {-10, 0}, false);
        if (QTest::currentTestFailed())
            return;
        wire(branch, firstTap);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(node(firstTap), common);
        const auto newWay = QStringLiteral("Q3 · incoming");
        if (industrial) {
            const auto before = window.semanticRevision();
            const auto where = pixel({140, 270});
            QTest::keyClick(surface, Qt::Key_Return, Qt::ShiftModifier);
            QTest::keyClick(surface, Qt::Key_R);
            hoverWindow(window.windowHandle(), surface->mapTo(&window, where));
            QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, where);
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before, 180000);
            QCOMPARE(position(port(newWay)), QPointF(140, 260));
            auto* action = window.commandAction(QStringView{u"electrical.connect"});
            QVERIFY(action && action->isEnabled());
            action->trigger();
            const auto started = window.semanticRevision();
            for (const QPointF target : {QPointF{140, 223}, position(port(newWay))}) {
                QTest::mouseMove(surface, pixel(target));
                capture(QStringLiteral("board-snap"));
                QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, pixel(target));
            }
            QTest::keyClick(surface, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != started, 180000);
            QCOMPARE(node(newWay), bus);
            QCOMPARE(position(port(QStringLiteral("Available board tap"))), QPointF(280, 223));
            capture(QStringLiteral("board-way"));
        }
        const auto savedScene = latest().value(QStringLiteral("drawing_scene"));
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified(), 180000);
        const auto copy = QFileInfo(path).dir().filePath(QStringLiteral("reopened.aimora.yaml"));
        QVERIFY(QFile::copy(path, copy));
        replies.clear();
        QVERIFY(window.openDrawingProject(copy));
        QTRY_VERIFY_WITH_TIMEOUT(!latest().isEmpty(), 240000);
        if (industrial && latest().value(QStringLiteral("drawing_view_id")).toString() !=
                              QStringLiteral("model.panel")) {
            QVERIFY(activateView(QStringLiteral("Panel LP-2 outgoing ways · model")));
            QTRY_COMPARE_WITH_TIMEOUT(latest().value(QStringLiteral("drawing_view_id")).toString(),
                                      QStringLiteral("model.panel"),
                                      180000);
        }
        QCOMPARE(latest().value(QStringLiteral("drawing_scene")), savedScene);
        if (industrial) {
            hoverWindow(window.windowHandle(), surface->mapTo(&window, pixel({500, 115})));
            const auto revision = window.semanticRevision();
            for (const auto& mode : {QStringLiteral("dark"), QStringLiteral("light")}) {
                const auto key = QStringLiteral("view.theme.") + mode;
                auto* changeTheme = window.commandAction(QStringView{key});
                QVERIFY(changeTheme);
                changeTheme->trigger();
                QTRY_VERIFY(changeTheme->isChecked());
                capture(QStringLiteral("board-") + mode);
                QCOMPARE(window.semanticRevision(), revision);
                QCOMPARE(window.property("aimoraCrossedLabel").toString(), QString{});
            }
            QString project;
            for (const auto& message : replies) {
                const auto id =
                    message.at(2).toJsonObject().value(QStringLiteral("project_id")).toString();
                if (!id.isEmpty())
                    project = id;
            }
            QVERIFY(!project.isEmpty());
            QSignalSpy plots{&client, &ServiceClient::responseReceived};
            const QJsonObject range{{QStringLiteral("first"), 1}, {QStringLiteral("last"), 2}};
            const auto id = client.sendRequest(Method::ProjectDescribe,
                                               {{QStringLiteral("project_id"), project},
                                                {QStringLiteral("base_revision"), revision},
                                                {QStringLiteral("sheet_range"), range}});
            QVERIFY(!id.isEmpty());
            const auto result = [&]() {
                for (const auto& reply : plots)
                    if (reply.at(0).toString() == id)
                        return reply.at(2).toJsonObject();
                return QJsonObject{};
            };
            QTRY_VERIFY_WITH_TIMEOUT(!result().isEmpty(), 180000);
            QCOMPARE(result().value(QStringLiteral("revision")).toString(), revision);
            const auto rows = result().value(QStringLiteral("pages")).toArray();
            QCOMPARE(rows.size(), 2);
            using namespace aimora::studio::shell;
            const PlotStyle style{PlotInk::Monochrome, true};
            QList<std::shared_ptr<const aimora::studio::canvas::RetainedScene>> retained;
            QList<PlotPage> pages;
            for (const auto& value : rows) {
                const auto row = value.toObject();
                const auto decoded =
                    decodePlotScene(row.value(QStringLiteral("scene")).toObject(), style);
                QVERIFY2(decoded.scene, qPrintable(decoded.error));
                QVERIFY(decoded.unsupportedOwnerIds.isEmpty());
                qInfo() << "Sheet review" << row.value(QStringLiteral("view")).toString()
                        << "crossing" << decoded.crossedLabel << "clip"
                        << mayClipLabel(*decoded.scene) << "overlap"
                        << mayOverlapLabels(*decoded.scene);
                retained.append(decoded.scene);
                pages.append(
                    {std::cref(*decoded.scene), row.value(QStringLiteral("view")).toString()});
            }
            const auto pdf = plotSheetSetPdf(pages, revision, style);
            QVERIFY2(pdf.error.isEmpty(), qPrintable(pdf.error));
            QVERIFY(pdf.bytes.startsWith("%PDF"));
            const auto output = qEnvironmentVariable("AIMORA_EQUIPMENT_CAPTURE_DIRECTORY");
            if (!output.isEmpty()) {
                QFile document(QDir(output).filePath(QStringLiteral("board.pdf")));
                QVERIFY(document.open(QIODevice::WriteOnly));
                QCOMPARE(document.write(pdf.bytes), pdf.bytes.size());
            }
            QCOMPARE(window.semanticRevision(), revision);
        }
        for (const auto& label : {firstTap, wayTap, incoming, branch})
            QCOMPARE(node(label), common);
        QVERIFY(port(QStringLiteral("B1 · tap5")).value(QStringLiteral("open")).toBool());
        for (const auto& label : {breaker, from, to, load})
            QVERIFY(!port(label).value(QStringLiteral("open")).toBool(true));
        capture(QStringLiteral("reopened"));
        if (industrial) {
            QCOMPARE(node(newWay), bus);
            QCOMPARE(position(port(QStringLiteral("Available board tap"))), QPointF(280, 223));
            QCOMPARE(node(spare), node(verticalFrom));
            QCOMPARE(node(verticalTo), node(verticalLoad));
            QCOMPARE(node(upstream), bus);
            QCOMPARE(node(supply), feed);
            const QSet<QString> nodes{
                bus, feed, node(spare), node(verticalTo), node(breaker), node(to)};
            QVERIFY(!nodes.contains(QString{}));
            QCOMPARE(nodes.size(), 6);
            QCOMPARE(node(to), node(load));
            QCOMPARE(node(breaker), node(from));
            const auto focus = pixel({575, 350});
            QWheelEvent zoom{focus,
                             surface->mapToGlobal(focus),
                             QPoint{},
                             QPoint{0, 480},
                             Qt::NoButton,
                             Qt::NoModifier,
                             Qt::NoScrollPhase,
                             false};
            QVERIFY(QApplication::sendEvent(surface, &zoom));
            hoverWindow(window.windowHandle(), surface->mapTo(&window, pixel({575, 425})));
            capture(QStringLiteral("outgoing"));
            QVERIFY(activateView(QStringLiteral("Incoming supply and distribution · model")));
            QTRY_COMPARE_WITH_TIMEOUT(latest().value(QStringLiteral("drawing_view_id")).toString(),
                                      QStringLiteral("model.overview"),
                                      180000);
            auto* browser = window.findChild<QDockWidget*>(QStringLiteral("panel.project-browser"));
            QVERIFY(browser);
            auto* items = browser->findChild<QTreeWidget*>();
            QVERIFY(items);
            const auto original = items->findItems(QStringLiteral("T01"), Qt::MatchExactly);
            QCOMPARE(original.size(), 1);
            items->setCurrentItem(original.first());
            QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QTableView*>(QStringLiteral(
                                         "aimora.inspector.field.nameplate.loading")),
                                     120000);
            windingTables(window, false);
        }
    }

  private slots:
    void quickInsertEquipment_data() {
        QTest::addColumn<bool>("industrial");
        QTest::newRow("pump-station") << true;
        QTest::newRow("blank") << false;
    }

    void quickInsertEquipment() {
        QFETCH(bool, industrial);
        const auto julia = qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE");
        const auto serviceProject = qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT");
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto path = root.filePath(QStringLiteral("drawing.aimora.yaml"));
        if (industrial) {
            const auto example = QDir(serviceProject)
                                     .absoluteFilePath(QStringLiteral(
                                         "../../AIMORAResources/AIMORACases/examples/core/"
                                         "industrial_feeder/pump_station.aimora.yaml"));
            QVERIFY2(QFile::copy(example, path), qPrintable(example));
        }
        auto configuration =
            aimora::studio::shell::localDrawingServiceConfiguration(julia, serviceProject);
        QVERIFY(configuration.has_value());
        // Match the low compilation cost of the Core connected drawing checks.
        // Leave the application launcher and the separate Julia tests unchanged.
        configuration->programArguments.prepend(QStringLiteral("-O0"));
        configuration->allowedRoots = {root.path()};
        configuration->maximumAutomaticRestarts = 0;
        QElapsedTimer elapsed;
        ServiceProcess service{*configuration};
        elapsed.start();
        const bool progress = qEnvironmentVariableIsSet("AIMORA_EQUIPMENT_PROGRESS");
        if (progress)
            connect(&service,
                    &ServiceProcess::stateChanged,
                    &service,
                    [&elapsed](ServiceProcess::State state) {
                        drawingProgress(QStringLiteral("Drawing Service state %1 %2")
                                            .arg(static_cast<int>(state))
                                            .arg(elapsed.elapsed()));
                    });
        if (progress) {
            auto* child = service.findChild<QProcess*>();
            QVERIFY(child);
            connect(child,
                    qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                    &service,
                    [&elapsed](int code, QProcess::ExitStatus status) {
                        drawingProgress(QStringLiteral("Drawing Service exit %1 %2 %3")
                                            .arg(code)
                                            .arg(static_cast<int>(status))
                                            .arg(elapsed.elapsed()));
                    });
        }
        service.start();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Ready, 120000);
        if (progress)
            connect(service.client(),
                    &ServiceClient::responseReceived,
                    &service,
                    [&elapsed](const QString&, bool ok, const QJsonObject& response) {
                        drawingProgress(
                            QStringLiteral("Drawing Service response %1 %2 %3")
                                .arg(int(ok))
                                .arg(int(response.contains(QStringLiteral("drawing_scene"))))
                                .arg(elapsed.elapsed()));
                    });
        QSettings settings{root.filePath(QStringLiteral("insert.ini")), QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController theme{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{theme, settings};
        window.bindProjectService(service.client());
        window.resize(1280, 800);
        window.show();
        QVERIFY(industrial ? window.openDrawingProject(path)
                           : window.createDrawingProject(path, QStringLiteral("Circuit")));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty(), 300000);
        int frame = 0;
        const auto capture = [&](const QString& name) {
            if (industrial)
                captureWindow(window, QStringLiteral("transformer"), ++frame, name);
        };
        const auto revision = window.semanticRevision();
        auto* surface =
            window.findChild<QWidget*>(QStringLiteral("aimoraDrawingInteractionSurface"));
        QVERIFY(surface);
        QPoint point(surface->width() * 3 / 4, surface->height() * 5 / 6);
        QTest::mouseDClick(surface, Qt::LeftButton, Qt::NoModifier, point);
        QTRY_VERIFY(QApplication::activePopupWidget());
        auto* field = QApplication::activePopupWidget()->findChild<QLineEdit*>();
        QVERIFY(field);
        if (industrial) {
            auto* popup = QApplication::activePopupWidget();
            auto* list =
                popup->findChild<QListView*>(QStringLiteral("aimora.catalog.quick.results"));
            auto* hint = popup->findChild<QLabel*>(QStringLiteral("aimora.catalog.quick.hint"));
            QVERIFY(list && hint);
            const auto count = window.drawingWorkspace()->dispatchedCanonicalEditCount();
            const auto query = [&](const QString& text,
                                   const QString& expected,
                                   bool blocked = false) {
                if (QTest::currentTestFailed())
                    return;
                field->selectAll();
                QTest::keyClicks(field, text);
                const auto current = list->currentIndex();
                if (expected.isEmpty())
                    QVERIFY(!current.isValid());
                else
                    QCOMPARE(current.data().toString().section(QLatin1Char('\n'), 0, 0), expected);
                if (blocked || expected.isEmpty()) {
                    QVERIFY(!hint->text().isEmpty());
                    if (blocked)
                        QVERIFY(current.data().toString().contains(QStringLiteral("View only")));
                    QTest::keyClick(field, Qt::Key_Return);
                    QCOMPARE(QApplication::activePopupWidget(), popup);
                    QCOMPARE(window.drawingWorkspace()->dispatchedCanonicalEditCount(), count);
                    QCOMPARE(window.semanticRevision(), revision);
                }
            };
            query(QStringLiteral("CT"), QStringLiteral("Current transformer"), true);
            query(QStringLiteral("VT"), QStringLiteral("Voltage transformer"), true);
            query(QStringLiteral("PT"), QStringLiteral("Voltage transformer"), true);
            query(QStringLiteral("feeder"), QStringLiteral("Feeder bay"), true);
            query(QStringLiteral("CB"), QStringLiteral("Circuit breaker"));
            query(QStringLiteral("breaker"), QStringLiteral("Circuit breaker"));
            query(QStringLiteral("busbar"), QStringLiteral("Busbar"));
            query(QStringLiteral("busbar span"), QStringLiteral("Busbar"));
            query(QStringLiteral("bus duct"), {});
            query(QStringLiteral("line"), QStringLiteral("Overhead line"), true);
            query(QStringLiteral("cable"), QStringLiteral("Power cable"));
            query(QStringLiteral("disconnector"), QStringLiteral("Disconnector"));
            query(QStringLiteral("generator"), QStringLiteral("Synchronous generator"));
            query(QStringLiteral("motor"), QStringLiteral("Induction motor"));
            query(QStringLiteral("relay"), {});
            query(QStringLiteral("fuse"), {});
            query(QStringLiteral("BCTRAN"), {});
            query(QStringLiteral("transformer"), QStringLiteral("Power transformer"));
            query(QStringLiteral("grid"), QStringLiteral("AC grid supply"));
            query(QStringLiteral("load"), QStringLiteral("Static load"));
            if (QTest::currentTestFailed())
                return;
            field->selectAll();
        }
        QTest::keyClicks(field, "overhead line");
        QTest::keyClick(field, Qt::Key_Return);
        QVERIFY(QApplication::activePopupWidget());
        QTest::keyClick(field, Qt::Key_Escape);
        QTRY_VERIFY(!QApplication::activePopupWidget());
        QCOMPARE(window.semanticRevision(), revision);
        auto* add = window.findChild<QPushButton*>(QStringLiteral("aimora.canvas.addEquipment"));
        QVERIFY(add && add->isVisible());
        QTest::mouseClick(add, Qt::LeftButton);
        QTRY_VERIFY(QApplication::activePopupWidget());
        QTest::keyClick(QApplication::activePopupWidget()->findChild<QLineEdit*>(), Qt::Key_Escape);
        QTRY_VERIFY(!QApplication::activePopupWidget());
        if (!industrial) {
            const auto dispatched = window.drawingWorkspace()->dispatchedCanonicalEditCount();
            const auto checkRated = [&](const QString& query,
                                        const QString& expected,
                                        const QString& fieldName,
                                        const QString& initial,
                                        const QString& ratingName) {
                QTest::keyClick(surface, Qt::Key_Insert);
                QTRY_VERIFY(QApplication::activePopupWidget());
                auto* search = QApplication::activePopupWidget()->findChild<QLineEdit*>();
                QVERIFY(search);
                QTest::keyClicks(search, query);
                QTest::keyClick(search, Qt::Key_Return);
                QTRY_VERIFY(!QApplication::activePopupWidget());
                const auto selector = QStringLiteral("aimora.placement.model");
                auto* model = window.findChild<QComboBox*>(selector);
                QVERIFY(model && model->isVisible());
                QCOMPARE(model->currentData().toJsonObject().value(QStringLiteral("id")).toString(),
                         expected);
                auto* value = window.findChild<QLineEdit*>(fieldName);
                auto* rating = window.findChild<QLineEdit*>(ratingName);
                QVERIFY(value && rating);
                QCOMPARE(value->text(), initial);
                QVERIFY(rating->text().isEmpty());
                QTest::keyClick(surface, Qt::Key_Escape);
                QTRY_VERIFY(!window.findChild<QComboBox*>(selector));
                QCOMPARE(window.drawingWorkspace()->dispatchedCanonicalEditCount(), dispatched);
                QCOMPARE(window.semanticRevision(), revision);
            };
            checkRated(QStringLiteral("rated coil"),
                       QStringLiteral("inductor.rated_linear"),
                       QStringLiteral("nameplate.inductance"),
                       QStringLiteral("0.005"),
                       QStringLiteral("nameplate.current"));
            checkRated(QStringLiteral("rated capacitor"),
                       QStringLiteral("capacitor.rated_linear"),
                       QStringLiteral("nameplate.capacitance"),
                       QStringLiteral("0.000005"),
                       QStringLiteral("nameplate.voltage"));
            point = QPoint(surface->width() * 3 / 4, surface->height() * 5 / 6);
        }
        hoverWindow(window.windowHandle(), surface->mapTo(&window, point));
        QTest::keyClick(surface, industrial ? Qt::Key_Insert : Qt::Key_R);
        QTRY_VERIFY(QApplication::activePopupWidget());
        field = QApplication::activePopupWidget()->findChild<QLineEdit*>();
        QVERIFY(field);
        QCOMPARE(field->text(), industrial ? QString{} : QStringLiteral("r"));
        QTest::keyClicks(field, industrial ? "3w" : "esistor");
        QTest::keyClick(field, Qt::Key_Return);
        QTRY_VERIFY(!QApplication::activePopupWidget());
        if (industrial) {
            QCOMPARE(window.semanticRevision(), revision);
            auto* model = window.findChild<QComboBox*>(QStringLiteral("aimora.placement.model"));
            QVERIFY(model);
            QCOMPARE(model->currentData().toJsonObject().value(QStringLiteral("id")).toString(),
                     QStringLiteral("transformer.three_winding"));
            auto* rating =
                window.findChild<QLineEdit*>(QStringLiteral("nameplate.tertiary.rating"));
            auto* voltage =
                window.findChild<QLineEdit*>(QStringLiteral("nameplate.tertiary.voltage"));
            QVERIFY(rating && voltage);
            rating->setText(QStringLiteral("0.1"));
            voltage->setText(QStringLiteral("0.23"));
            QCOMPARE(window.semanticRevision(), revision);
            // The required-input dock opens before the user chooses the final position.
            QCoreApplication::processEvents();
            point = window.drawingWorkspace()
                        ->precisionViewport()
                        .pixelPoint({80, 70}, surface->size())
                        .toPoint();
            QVERIFY(surface->rect().contains(point));
            hoverWindow(window.windowHandle(), surface->mapTo(&window, point));
            capture(QStringLiteral("placement"));
            QTest::keyClick(surface, Qt::Key_R);
            QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, point);
        } else {
            QVERIFY(!window.findChild<QComboBox*>(QStringLiteral("aimora.placement.model")));
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != revision, 240000);
        auto* workspace = window.drawingWorkspace();
        QTRY_COMPARE_WITH_TIMEOUT(workspace->selection().size(), 1, 120000);
        auto* heading = window.findChild<QLabel*>(QStringLiteral("aimora.inspector.identity"));
        QVERIFY(heading);
        QTRY_VERIFY_WITH_TIMEOUT(
            heading->text().startsWith(industrial ? QStringLiteral("T1 ") : QStringLiteral("R1 ")),
            120000);
        if (industrial) {
            const auto scene = workspace->sceneSurface()->scene();
            QVERIFY(scene);
            bool found = false;
            for (const auto& item : scene->symbolInstances()) {
                if (!workspace->selection().contains(item.id))
                    continue;
                const auto target = workspace->precisionViewport().pixelPoint(
                    item.transform.map(QPointF{}), surface->size());
                qInfo() << "Placed transformer at" << target << "requested" << point;
                QVERIFY(window.property("aimoraCrossedLabel").toString().isEmpty());
                QVERIFY(QLineF(target, point).length() < 10);
                found = true;
            }
            QVERIFY(found);
        }
        capture(QStringLiteral("inserted"));
        const auto afterInsert = window.semanticRevision();
        QTest::keyClick(surface, Qt::Key_Return, Qt::ShiftModifier);
        QTest::keyClick(surface, Qt::Key_Escape);
        QCOMPARE(window.semanticRevision(), afterInsert);
        auto* tree = window.findChild<QDockWidget*>(QStringLiteral("panel.project-browser"));
        QVERIFY(tree);
        auto* items = tree->findChild<QTreeWidget*>();
        QVERIFY(items);
        QVERIFY(!items
                     ->findItems(industrial ? QStringLiteral("T1") : QStringLiteral("R1"),
                                 Qt::MatchExactly)
                     .isEmpty());
        {
            const auto placeAndUndo = [&](const QString& query,
                                          const QString& tag,
                                          const QString& label) {
                const auto before = window.semanticRevision();
                const auto count = workspace->dispatchedCanonicalEditCount();
                const auto where = QPoint(surface->width() / 5, surface->height() * 5 / 6);
                QTest::mouseDClick(surface, Qt::LeftButton, Qt::NoModifier, where);
                QTRY_VERIFY(QApplication::activePopupWidget());
                auto* search = QApplication::activePopupWidget()->findChild<QLineEdit*>();
                QVERIFY(search);
                QTest::keyClicks(search, query);
                QTest::keyClick(search, Qt::Key_Return);
                QTRY_VERIFY(!QApplication::activePopupWidget());
                QCOMPARE(workspace->dispatchedCanonicalEditCount(), count + 1);
                QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before, 180000);
                QTRY_VERIFY_WITH_TIMEOUT(
                    heading->text().startsWith(tag + QStringLiteral(" · ") + label), 120000);
                QCOMPARE(workspace->selection().size(), 1);
                if (tag == QStringLiteral("T2"))
                    capture(QStringLiteral("default-transformer"));
                QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
                QTRY_VERIFY_WITH_TIMEOUT(items->findItems(tag, Qt::MatchExactly).isEmpty(), 180000);
            };
            if (industrial) {
                placeAndUndo(QStringLiteral("transformer"),
                             QStringLiteral("T2"),
                             QStringLiteral("Two-winding nameplate"));
                placeAndUndo(QStringLiteral("isolator"),
                             QStringLiteral("QS1"),
                             QStringLiteral("Open disconnector"));
                placeAndUndo(QStringLiteral("alternator"),
                             QStringLiteral("G1"),
                             QStringLiteral("Synchronous generator"));
                placeAndUndo(QStringLiteral("mains"),
                             QStringLiteral("V1"),
                             QStringLiteral("AC grid supply"));
            } else {
                placeAndUndo(QStringLiteral("step source"),
                             QStringLiteral("V1"),
                             QStringLiteral("Ideal step voltage source"));
                placeAndUndo(QStringLiteral("circuit ground"),
                             QStringLiteral("G1"),
                             QStringLiteral("Circuit voltage reference"));
            }
            const auto placed = window.semanticRevision();
            const auto original = items->findItems(
                industrial ? QStringLiteral("T01") : QStringLiteral("R1"), Qt::MatchExactly);
            QCOMPARE(original.size(), 1);
            items->setCurrentItem(original.first());
            const auto selector = [&window] {
                return window.findChild<QComboBox*>(
                    QStringLiteral("aimora.inspector.field.model.id"));
            };
            const auto basic = industrial ? QStringLiteral("transformer.two_winding")
                                          : QStringLiteral("resistor.linear");
            const auto detailed = industrial ? QStringLiteral("transformer.three_winding")
                                             : QStringLiteral("resistor.rated_linear");
            QTRY_VERIFY_WITH_TIMEOUT(selector() && selector()->currentData().toString() == basic,
                                     120000);
            const auto chooseModel = [&] {
                selector()->setCurrentIndex(selector()->findData(detailed));
            };
            const auto selectedSymbol = [&] {
                const auto scene = workspace->sceneSurface()->scene();
                for (const auto& instance : scene->symbolInstances())
                    if (workspace->selection().selectedIds().contains(instance.id))
                        return instance;
                return aimora::studio::canvas::SymbolInstance{};
            };
            const auto geometryKey = [&] {
                const auto instance = selectedSymbol();
                return instance.id ? workspace->sceneSurface()
                                         ->scene()
                                         ->symbolGeometries()
                                         .at(instance.geometryIndex)
                                         .key
                                   : quint64{};
            };
            const auto workingZoom = [&](int steps = -14) {
                QVERIFY(workspace->zoomToSelection());
                // Leave room to see the attached leads, tag and subsequent enlargement.
                const auto center = surface->rect().center();
                QWheelEvent wheel{center,
                                  surface->mapToGlobal(center),
                                  QPoint{},
                                  QPoint{0, steps * 120},
                                  Qt::NoButton,
                                  Qt::NoModifier,
                                  Qt::NoScrollPhase,
                                  false};
                QVERIFY(QApplication::sendEvent(surface, &wheel));
            };
            if (industrial)
                workingZoom();
            capture(QStringLiteral("two-winding"));
            const auto basicKey = geometryKey();
            QVERIFY(basicKey);
            chooseModel();
            QCOMPARE(selector()->currentData().toString(), detailed);
            const auto proposed = geometryKey();
            QVERIFY(proposed);
            QCOMPARE(proposed != basicKey, industrial);
            if (industrial) {
                QCOMPARE(workspace->pendingEquipmentPins().size(), 3);
                QVERIFY(heading->text().contains(selector()->currentText()));
                auto* preview =
                    window.findChild<QLabel*>(QStringLiteral("aimora.inspector.model.preview"));
                QVERIFY(preview &&
                        preview->text().contains(QStringLiteral("Pending version 1.1.0")));
                QVERIFY(preview->text().contains(QStringLiteral("Applied version 1.0.0")));
                capture(QStringLiteral("three-winding-preview"));
            }
            auto* revert =
                window.findChild<QPushButton*>(QStringLiteral("aimora.inspector.revert"));
            QVERIFY(revert && revert->isEnabled());
            revert->click();
            QCOMPARE(selector()->currentData().toString(), basic);
            QCOMPARE(window.semanticRevision(), placed);
            QCOMPARE(geometryKey(), basicKey);
            QVERIFY(workspace->pendingEquipmentPins().isEmpty());
            chooseModel();
            auto* apply = window.findChild<QPushButton*>(QStringLiteral("aimora.inspector.apply"));
            QVERIFY(apply && apply->isEnabled());
            auto* inspector = window.findChild<aimora::studio::inspector::SchemaInspectorWidget*>();
            QVERIFY(inspector);
            const auto pendingValue = [inspector](const QString& name) {
                const auto changes =
                    inspector->pendingCommitRequest().value(QStringLiteral("edits")).toArray();
                for (const auto& change : changes)
                    if (change.toObject().value(QStringLiteral("path")).toString() ==
                        QStringLiteral("nameplate.") + name)
                        return change.toObject().value(QStringLiteral("value"));
                return QJsonValue{};
            };
            window.activateWindow();
            QTRY_VERIFY(window.isActiveWindow());
            const auto enter = [&window](
                                   const QString& fieldName, const QString& value, Qt::Key finish) {
                auto* edit = window.findChild<QLineEdit*>(
                    QStringLiteral("aimora.inspector.field.nameplate.") + fieldName);
                QVERIFY(edit && edit->isVisible());
                for (auto* parent = edit->parentWidget(); parent; parent = parent->parentWidget())
                    if (auto* scroll = qobject_cast<QScrollArea*>(parent))
                        scroll->ensureWidgetVisible(edit);
                QTest::mouseClick(edit, Qt::LeftButton);
                QTRY_VERIFY(edit->hasFocus());
                edit->selectAll();
                QTest::keyClicks(edit, value);
                if (finish != Qt::Key_unknown)
                    QTest::keyClick(edit, finish);
                QCOMPARE(edit->text(), value);
                if (finish == Qt::Key_Tab)
                    QVERIFY(!edit->hasFocus());
                if (finish == Qt::Key_unknown)
                    QVERIFY(edit->hasFocus());
            };
            if (industrial) {
                enter(QStringLiteral("tertiary.rating"), QStringLiteral("0.09"), Qt::Key_Return);
                QCOMPARE(pendingValue(QStringLiteral("tertiary.rating")).toString(),
                         QStringLiteral("0.09"));
                ValidationEvents events{*service.client()};
                connect(inspector,
                        &aimora::studio::inspector::SchemaInspectorWidget::pendingModelChanged,
                        &events,
                        [&events](const QString&, const QJsonObject& option) {
                            events.mark(option.isEmpty() ? QStringLiteral("restore-scene")
                                                         : QStringLiteral("preview-scene"));
                        });
                events.mark(QStringLiteral("apply-missing"));
                QTest::mouseClick(apply, Qt::LeftButton);
                events.mark(QStringLiteral("apply-return"));
                auto* status = window.findChild<QLabel*>(QStringLiteral("aimora.inspector.status"));
                QVERIFY(status);
                QTRY_VERIFY_WITH_TIMEOUT(
                    events.unexpectedDialog ||
                        status->text().contains(QStringLiteral("tertiary.voltage")),
                    120000);
                QVERIFY(!events.unexpectedDialog);
                QVERIFY(status->text().contains(QStringLiteral("tertiary.voltage")));
                events.mark(QStringLiteral("message-checked"));
                QCOMPARE(service.client()->pendingRequestCount(), qsizetype{0});
                QCOMPARE(window.semanticRevision(), placed);
                QCOMPARE(geometryKey(), basicKey);
                QVERIFY(workspace->pendingEquipmentPins().isEmpty());
                auto* issue =
                    window.findChild<QLabel*>(QStringLiteral("aimora.inspector.fieldError"));
                QVERIFY(issue && issue->isVisible());
                events.mark(QStringLiteral("inline-checked"));
                capture(QStringLiteral("validation"));
                enter(QStringLiteral("tertiary.voltage"), QStringLiteral("0.23"), Qt::Key_Tab);
                enter(QStringLiteral("tertiary.rating"), QStringLiteral("0.1"), Qt::Key_unknown);
                QCOMPARE(pendingValue(QStringLiteral("tertiary.voltage")).toString(),
                         QStringLiteral("0.23"));
                QCOMPARE(pendingValue(QStringLiteral("tertiary.rating")).toString(),
                         QStringLiteral("0.1"));
                QCOMPARE(geometryKey(), proposed);
                QCOMPARE(workspace->pendingEquipmentPins().size(), 3);
                QVERIFY(!events.unexpectedDialog);
                events.mark(QStringLiteral("corrected"));
            } else {
                enter(QStringLiteral("dissipation"), QStringLiteral("2"), Qt::Key_unknown);
            }
            capture(QStringLiteral("pending"));
            QTest::mouseClick(apply, Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != placed, 180000);
            QTRY_COMPARE_WITH_TIMEOUT(geometryKey(), proposed, 120000);
            QTRY_VERIFY_WITH_TIMEOUT(workspace->pendingEquipmentPins().isEmpty(), 120000);
            if (industrial) {
                QTRY_VERIFY_WITH_TIMEOUT(
                    selector() && selector()->currentData().toString() == detailed, 120000);
                QVERIFY(heading->text().contains(selector()->currentText()));
                capture(QStringLiteral("applied"));
                const auto edited = window.semanticRevision();
                windingTables(window, true);
                if (QTest::currentTestFailed())
                    return;
                const auto lastRatio = [&] {
                    return pendingValue(QStringLiteral("tap_schedule"))
                        .toArray()
                        .at(0)
                        .toObject()
                        .value(QStringLiteral("signed_ratio"))
                        .toString();
                };
                QVERIFY(lastRatio().isEmpty());
                capture(QStringLiteral("active-cell"));
                QTest::mouseClick(apply, Qt::LeftButton);
                QCOMPARE(lastRatio(), QStringLiteral("0.975"));
                QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != edited, 180000);
                QTRY_VERIFY_WITH_TIMEOUT(
                    selector() && selector()->currentData().toString() == detailed, 120000);
                windingTables(window, false);
                if (QTest::currentTestFailed())
                    return;
                const auto settled = [&] {
                    QVERIFY(heading->text().startsWith(QStringLiteral("T01 · ")));
                    if (heading->text().contains(QStringLiteral("Refreshing"))) {
                        QVERIFY(!inspector->document());
                        QVERIFY(!apply->isEnabled());
                    }
                    QTRY_VERIFY_WITH_TIMEOUT(inspector->document() &&
                                                 inspector->document()->identity.assetId ==
                                                     QStringLiteral("asset.t01") &&
                                                 selector() &&
                                                 selector()->currentData().toString() == detailed,
                                             120000);
                    QCOMPARE(heading->text(), QStringLiteral("T01 · Three-winding nameplate"));
                };
                const auto change = [&](const QString& action, const QString& input) {
                    const auto previous = window.semanticRevision();
                    const auto zoom = workspace->precisionViewport().zoom;
                    const auto control = [&] { return window.findChild<QPushButton*>(action); };
                    QTRY_VERIFY_WITH_TIMEOUT(control() && control()->isEnabled(), 120000);
                    QTimer::singleShot(0, &window, [input] {
                        if (auto* dialog =
                                qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                            dialog->setTextValue(input);
                            dialog->accept();
                        }
                    });
                    QTest::mouseClick(control(), Qt::LeftButton);
                    QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != previous, 180000);
                    QCOMPARE(workspace->precisionViewport().zoom, zoom);
                    QCOMPARE(geometryKey(), proposed);
                };
                change(QStringLiteral("aimora.inspector.moveBy"), QStringLiteral("4,2"));
                if (QTest::currentTestFailed())
                    return;
                capture(QStringLiteral("refreshing"));
                settled();
                capture(QStringLiteral("displacement"));
                const auto moved = selectedSymbol().transform;
                change(QStringLiteral("aimora.inspector.symbolSize"), QStringLiteral("1.5"));
                if (QTest::currentTestFailed())
                    return;
                settled();
                capture(QStringLiteral("scaled"));
                const auto scaled = selectedSymbol().transform;
                QCOMPARE(scaled.map(QPointF{}), moved.map(QPointF{}));
                QVERIFY(qFuzzyCompare(scaled.determinant(), 2.25 * moved.determinant()));
                for (const auto& command : {QStringLiteral("undo"), QStringLiteral("redo")}) {
                    const auto before = window.semanticRevision();
                    QVERIFY(workspace->executeCommandText(command));
                    QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before, 180000);
                    settled();
                    capture(command);
                    QCOMPARE(selectedSymbol().transform,
                             command == QStringLiteral("undo") ? moved : scaled);
                }
                for (const bool fit : {true, false}) {
                    if (fit) {
                        QVERIFY(workspace->zoomToExtents());
                    } else {
                        workingZoom();
                    }
                    const auto zoom = workspace->precisionViewport().zoom;
                    const auto start = selectedSymbol().transform.map(QPointF{});
                    const auto down = workspace->precisionViewport()
                                          .pixelPoint(start, surface->size())
                                          .toPoint() -
                                      QPoint(6, 5);
                    const auto end = down + QPoint(40, 0);
                    const auto before = window.semanticRevision();
                    QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, down);
                    QTest::mouseMove(surface, end);
                    QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, end);
                    QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before, 180000);
                    QCOMPARE(geometryKey(), proposed);
                    QCOMPARE(workspace->precisionViewport().zoom, zoom);
                    QVERIFY(selectedSymbol().transform.map(QPointF{}).x() > start.x());
                    settled();
                    capture(fit ? QStringLiteral("drag-fit") : QStringLiteral("drag-detail"));
                }
                QVERIFY(window.property("aimoraCrossedLabel")
                            .toString()
                            .contains(QStringLiteral("LV-1")));
                for (int step = 0; step < 2; ++step) {
                    const auto previous = window.semanticRevision();
                    QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
                    QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != previous, 180000);
                    settled();
                }
                QVERIFY(workspace->zoomToExtents());
                QCOMPARE(selectedSymbol().transform, scaled);
                QVERIFY(window.property("aimoraCrossedLabel").toString().isEmpty());
                capture(QStringLiteral("clearance"));
                workingZoom(-15);
                hoverWindow(window.windowHandle(), surface->mapTo(&window, QPoint{60, 110}));
                capture(QStringLiteral("caption"));
                QVERIFY(workspace->zoomToExtents());
            }
        }
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified(), 180000);
        {
            QFile saved(path);
            QVERIFY(saved.open(QIODevice::ReadOnly));
            const auto views = QJsonDocument::fromJson(saved.readAll())
                                   .object()
                                   .value(QStringLiteral("semantic_views"))
                                   .toObject();
            QStringList models;
            for (const auto asset : views.value(QStringLiteral("assets")).toArray()) {
                const auto record = asset.toObject();
                if (industrial &&
                    record.value(QStringLiteral("identity"))
                            .toObject()
                            .value(QStringLiteral("id")) != QStringLiteral("asset.t01"))
                    continue;
                for (const auto property : record.value(QStringLiteral("common")).toArray()) {
                    const auto savedField = property.toObject();
                    if (savedField.value(QStringLiteral("path")) == QStringLiteral("model.id"))
                        models.append(savedField.value(QStringLiteral("value"))
                                          .toObject()
                                          .value(QStringLiteral("value"))
                                          .toString());
                }
            }
            QCOMPARE(models,
                     QStringList{industrial ? QStringLiteral("transformer.three_winding")
                                            : QStringLiteral("resistor.rated_linear")});
        }
        const auto output = qEnvironmentVariable("AIMORA_EQUIPMENT_CAPTURE_DIRECTORY");
        if (industrial && !output.isEmpty())
            QVERIFY(QFile::copy(path, QDir(output).filePath(QStringLiteral("sized.aimora.yaml"))));
        exerciseFeeder(window, *service.client(), path, industrial);
        if (progress)
            drawingProgress(QStringLiteral("Drawing shutdown requested"));
        service.stop();
        // QTRY stops polling after an earlier failed check, even during teardown.
        const bool stopped = QTest::qWaitFor(
            [&service] { return service.state() == ServiceProcess::State::Stopped; }, 15000);
        qInfo() << "Service stopped" << stopped;
        QVERIFY(stopped);
        if (progress)
            drawingProgress(QStringLiteral("Drawing shutdown complete"));
    }

    void nativeUnboundRouteAliasesRecoverAndPersist() {
        const QString julia = qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE");
        const QString serviceProject = qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT");
        const QString fixture = qEnvironmentVariable("AIMORA_NATIVE_DRAWING_FIXTURE");
        QVERIFY(!julia.isEmpty() && !serviceProject.isEmpty() && QFileInfo::exists(fixture));
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto path = root.filePath(QStringLiteral("route.aimora.yaml"));
        const auto projectPackage =
            QDir{serviceProject}.absoluteFilePath(QStringLiteral("../AIMORAProject"));
        QProcess generator;
        generator.start(julia,
                        {QStringLiteral("--startup-file=no"),
                         QStringLiteral("--threads=1"),
                         QStringLiteral("--project=") + projectPackage,
                         fixture,
                         QStringLiteral("--unbound-route"),
                         path});
        QVERIFY(generator.waitForFinished(-1));
        QCOMPARE(generator.exitCode(), 0);
        QString physicalHash;
        for (const auto& line :
             QString::fromUtf8(generator.readAllStandardOutput()).split(QLatin1Char('\n'))) {
            if (line.startsWith(QStringLiteral("UNBOUND_ROUTE_PHYSICS="))) {
                physicalHash = line.mid(QStringLiteral("UNBOUND_ROUTE_PHYSICS=").size()).trimmed();
            }
        }
        QCOMPARE(physicalHash.size(), qsizetype{64});
        const auto configured =
            aimora::studio::shell::localDrawingServiceConfiguration(julia, serviceProject);
        QVERIFY(configured.has_value());
        auto configuration = *configured;
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Ready, 120000);
        QSettings settings{root.filePath(QStringLiteral("route.ini")), QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController theme{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{theme, settings};
        window.bindProjectService(service.client());
        window.show();
        QSignalSpy responses{service.client(), &ServiceClient::responseReceived};
        QStringList errors;
        QTimer observer;
        connect(&observer, &QTimer::timeout, &window, [&]() {
            if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                errors.append(dialog->text());
                dialog->reject();
            }
        });
        observer.start(10);
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        auto* workspace = window.drawingWorkspace();
        workspace->setGridSnapEnabled(false);
        workspace->setObjectSnapEnabled(false);
        const auto latestScene = [&]() {
            for (qsizetype index = responses.size(); index > 0; --index) {
                const auto payload = qvariant_cast<QJsonObject>(responses[index - 1].at(2));
                if (payload.contains(QStringLiteral("drawing_scene"))) {
                    return payload.value(QStringLiteral("drawing_scene")).toObject();
                }
            }
            return QJsonObject{};
        };
        const auto original = latestScene();
        QVERIFY(!original.isEmpty());
        const QString routeOwner = QStringLiteral("drawing.route.unbound");
        const QString boundaryOwner = QStringLiteral("drawing.route.boundary");
        const auto submit = [&](const QStringList& inputs) {
            for (const auto& input : inputs) {
                if (!workspace->executeCommandText(input)) {
                    return false;
                }
            }
            return true;
        };
        const QList<QStringList> rejectedAliases{
            {QStringLiteral("trim"), QStringLiteral("5,5"), QStringLiteral("1,1"), QString{}},
            {QStringLiteral("extend"), QStringLiteral("15,15"), QStringLiteral("1,1"), QString{}},
            {QStringLiteral("offset"), QStringLiteral("4,0"), QString{}},
            {QStringLiteral("brk"), QStringLiteral("5,5"), QString{}},
            {QStringLiteral("j"), QString{}}};
        QCOMPARE(rejectedAliases.size(), qsizetype{5});
        for (const auto& inputs : rejectedAliases) {
            const bool paired = inputs.first() == QStringLiteral("trim") ||
                                inputs.first() == QStringLiteral("extend") ||
                                inputs.first() == QStringLiteral("j");
            QVERIFY(workspace->replaceSelectionForSemanticIds(
                paired ? QStringList{routeOwner, boundaryOwner} : QStringList{routeOwner}));
            const auto before = window.semanticRevision();
            const auto priorReplies = responses.size();
            const auto retained = workspace->sceneSurface()->scene();
            QVERIFY(submit(inputs));
            QTRY_VERIFY_WITH_TIMEOUT(responses.size() > priorReplies, 120000);
            QTRY_COMPARE_WITH_TIMEOUT(
                service.client()->pendingRequestCount(), qsizetype{0}, 120000);
            QVERIFY(!responses.last().at(1).toBool());
            bool retainedRejection = false;
            for (const auto* input : window.findChildren<QLineEdit*>()) {
                retainedRejection =
                    retainedRejection || input->property("aimoraInputRejected").toBool();
            }
            QVERIFY(retainedRejection);
            QCOMPARE(window.semanticRevision(), before);
            QCOMPARE(workspace->sceneSurface()->scene(), retained);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            QTest::keyClick(workspace->interactionSurface(), Qt::Key_Escape);
            QVERIFY(workspace->replaceSelectionForSemanticIds({routeOwner}));
            QVERIFY(submit({QStringLiteral("reverse"), QString{}}));
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before, 120000);
            const auto reverseRevision = window.semanticRevision();
            QVERIFY(submit({QStringLiteral("undo")}));
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != reverseRevision, 120000);
            QCOMPARE(latestScene(), original);
        }
        QVERIFY(workspace->replaceSelectionForSemanticIds({routeOwner}));
        const auto beforeReverse = window.semanticRevision();
        QVERIFY(submit({QStringLiteral("reverse"), QString{}}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeReverse, 120000);
        auto expected = original;
        auto items = expected.value(QStringLiteral("items")).toArray();
        for (qsizetype index = 0; index < items.size(); ++index) {
            auto item = items[index].toObject();
            if (item.value(QStringLiteral("owner_id")).toString() == routeOwner) {
                item.insert(QStringLiteral("points"),
                            QJsonArray{QJsonArray{10, 10}, QJsonArray{5, 5}, QJsonArray{0, 0}});
                items[index] = item;
            }
        }
        expected.insert(QStringLiteral("items"), items);
        QCOMPARE(latestScene(), expected);
        const auto reversedRevision = window.semanticRevision();
        QVERIFY(submit({QStringLiteral("undo")}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != reversedRevision, 120000);
        QCOMPARE(latestScene(), original);
        const auto undoneRevision = window.semanticRevision();
        QVERIFY(submit({QStringLiteral("redo")}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != undoneRevision, 120000);
        QCOMPARE(latestScene(), expected);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified(), 120000);
        QProcess verifier;
        verifier.start(julia,
                       {QStringLiteral("--startup-file=no"),
                        QStringLiteral("--threads=1"),
                        QStringLiteral("--project=") + projectPackage,
                        fixture,
                        QStringLiteral("--verify-reversed-route"),
                        path,
                        physicalHash});
        QVERIFY(verifier.waitForFinished(-1));
        QCOMPARE(verifier.exitCode(), 0);
        QVERIFY(verifier.readAllStandardOutput().contains("UNBOUND_ROUTE_REOPEN_VERIFIED"));
        qInfo(
            "Unbound route aliases, exact history and fresh-process physics/persistence verified.");
    }
    void nativeMouseEndpointEditsRoundTrip() {
        // QtTest retries trigger a false positive in Qt's internal QPointer cleanup.
        // NOLINTBEGIN(clang-analyzer-cplusplus.NewDelete)
        const auto configured = aimora::studio::shell::localDrawingServiceConfiguration(
            qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
            qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(configured.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto configuration = *configured;
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("mouse.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        window.bindProjectService(service.client());
        window.resize(1024, 768);
        window.show();
        QSignalSpy responses{service.client(), &ServiceClient::responseReceived};
        QStringList errors;
        QTimer dialogs;
        connect(&dialogs, &QTimer::timeout, &window, [&]() {
            if (auto* error = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                errors.append(error->text());
                error->reject();
            }
        });
        dialogs.start(10);
        const QString path = QDir{root.path()}.filePath(QStringLiteral("mouse.aimora.yaml"));
        QVERIFY(window.createDrawingProject(path, QStringLiteral("Mouse drafting")));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        auto* workspace = window.drawingWorkspace();
        QVERIFY(workspace != nullptr);
        workspace->setGridSnapEnabled(false);
        workspace->setObjectSnapEnabled(false);
        const auto scene = [&]() {
            return qvariant_cast<QJsonObject>(responses.last().at(2))
                .value(QStringLiteral("drawing_scene"))
                .toObject();
        };
        QString before = window.semanticRevision();
        for (const auto& input : {QStringLiteral("draw.line"),
                                  QStringLiteral("-40,-10"),
                                  QStringLiteral("40,-10"),
                                  QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject originalScene = scene();
        const QJsonArray originalItems = originalScene.value(QStringLiteral("items")).toArray();
        QCOMPARE(originalItems.size(), 1);
        const QJsonObject originalLine = originalItems.first().toObject();
        const QString owner = originalLine.value(QStringLiteral("owner_id")).toString();
        QVERIFY(workspace->replaceSelectionForSemanticIds({owner}));
        QWidget* surface = workspace->interactionSurface();
        QVERIFY(surface != nullptr);
        const auto pixel = [&](QPointF point) {
            const auto& viewport = workspace->precisionViewport();
            return (QPointF{surface->width() / 2.0, surface->height() / 2.0} +
                    (point - viewport.center) * viewport.zoom)
                .toPoint();
        };
        const auto world = [&](QPoint point) {
            const auto& viewport = workspace->precisionViewport();
            return viewport.center +
                   (QPointF{point} - QPointF{surface->width() / 2.0, surface->height() / 2.0}) /
                       viewport.zoom;
        };
        // Keep the body gesture outside endpoint and midpoint insertion grip hit regions.
        const QPoint bodyStart = pixel({-20, -10});
        const QPoint bodyFinish = bodyStart + QPoint{20, 30};
        const QPointF delta = world(bodyFinish) - world(bodyStart);
        const QPointF movedStart = QPointF{-40, -10} + delta;
        const QPointF movedEnd = QPointF{40, -10} + delta;
        before = window.semanticRevision();
        const auto requests = workspace->dispatchedCanonicalEditCount();
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, bodyStart);
        QTest::mouseMove(surface, bodyFinish);
        QCOMPARE(workspace->dispatchedCanonicalEditCount(), requests);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, bodyFinish);
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(workspace->dispatchedCanonicalEditCount(), requests + 1);
        QJsonObject expectedLine = originalLine;
        expectedLine.insert(QStringLiteral("points"),
                            QJsonArray{QJsonArray{movedStart.x(), movedStart.y()},
                                       QJsonArray{movedEnd.x(), movedEnd.y()}});
        const QJsonObject movedScene = scene();
        QCOMPARE(movedScene.value(QStringLiteral("items")).toArray().first().toObject(),
                 expectedLine);
        QVERIFY(workspace->replaceSelectionForSemanticIds({owner}));
        const QPoint endpoint = pixel(movedStart);
        const QPoint destination = endpoint + QPoint{-25, -20};
        const QPointF destinationWorld = world(destination);
        before = window.semanticRevision();
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, endpoint);
        QTest::mouseMove(surface, destination);
        QCOMPARE(workspace->dispatchedCanonicalEditCount(), requests + 1);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, destination);
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(workspace->dispatchedCanonicalEditCount(), requests + 2);
        expectedLine.insert(QStringLiteral("points"),
                            QJsonArray{QJsonArray{destinationWorld.x(), destinationWorld.y()},
                                       QJsonArray{movedEnd.x(), movedEnd.y()}});
        const QJsonObject reshapedScene = scene();
        QCOMPARE(reshapedScene.value(QStringLiteral("items")).toArray().first().toObject(),
                 expectedLine);
        for (const auto& command : {QStringLiteral("undo"), QStringLiteral("redo")}) {
            before = window.semanticRevision();
            QVERIFY(workspace->executeCommandText(command));
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            QCOMPARE(scene(), command == QStringLiteral("undo") ? movedScene : reshapedScene);
        }
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const qsizetype beforeOpen = responses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(responses.size() > beforeOpen || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(scene(), reshapedScene);
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 10000);
        // NOLINTEND(clang-analyzer-cplusplus.NewDelete)
    }

    void nativePathSplitReverseAndJoinRoundTrip() {
        // QtTest retry helpers trigger a false positive in Qt's internal QPointer cleanup.
        // NOLINTBEGIN(clang-analyzer-cplusplus.NewDelete)
        const auto configured = aimora::studio::shell::localDrawingServiceConfiguration(
            qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
            qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(configured.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto configuration = *configured;
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("paths.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        window.bindProjectService(service.client());
        window.show();
        QSignalSpy responses{service.client(), &ServiceClient::responseReceived};
        QStringList errors;
        QTimer dialogs;
        connect(&dialogs, &QTimer::timeout, &window, [&]() {
            if (auto* error = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                errors.append(error->text());
                error->reject();
            }
        });
        dialogs.start(10);
        const QString path = QDir{root.path()}.filePath(QStringLiteral("paths.aimora.yaml"));
        QVERIFY(window.createDrawingProject(path, QStringLiteral("Path modification")));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QString baselinePath =
            QDir{root.path()}.filePath(QStringLiteral("initial.aimora.yaml"));
        QVERIFY(QFile::copy(path, baselinePath));
        auto* workspace = window.drawingWorkspace();
        QVERIFY(workspace != nullptr);
        const auto responseScene = [&responses]() {
            return qvariant_cast<QJsonObject>(responses.last().at(2))
                .value(QStringLiteral("drawing_scene"))
                .toObject();
        };
        const auto ownerItem = [](const QJsonObject& scene, const QString& owner) {
            for (const auto& value : scene.value(QStringLiteral("items")).toArray()) {
                const QJsonObject item = value.toObject();
                if (item.value(QStringLiteral("owner_id")).toString() == owner) {
                    return item;
                }
            }
            return QJsonObject{};
        };
        const auto hasRetainedRejection = [&window]() {
            for (const auto* input : window.findChildren<QLineEdit*>()) {
                if (input->property("aimoraInputRejected").toBool()) {
                    return true;
                }
            }
            return false;
        };
        QString verificationError;
        const auto verifySavedPhysics = [&baselinePath, &path, &verificationError](
                                            const int expectedEntities,
                                            const QString& expectedJoinedOwner,
                                            const bool reversedPolyline = false) {
            const QString script = QStringLiteral(
                "using AIMORAService, AIMORAProject; "
                "baseline = open_project(ARGS[1]).value.project; "
                "project = open_project(ARGS[2]).value.project; "
                "@assert project_physics_hash(project) == project_physics_hash(baseline); "
                "@assert length(project.drawings.entities) == parse(Int, ARGS[3]); "
                "if !isempty(ARGS[4]); "
                "joined = only(entity for entity in project.drawings.entities "
                "if entity.kind == ProjectId(\"entity.polyline\")); "
                "@assert joined.identity.id == ProjectId(ARGS[4]); "
                "@assert collect(joined.points) == "
                "[DrawingCoordinate(parse_exact_decimal(x), parse_exact_decimal(\"0\")) "
                "for x in (ARGS[5] == \"reverse\" ? (\"10\",\"5\",\"0\") : "
                "(\"0\",\"5\",\"10\"))]; "
                "untouched = only(entity for entity in project.drawings.entities "
                "if entity.kind == ProjectId(\"entity.line\")); "
                "@assert collect(untouched.points) == "
                "[DrawingCoordinate(parse_exact_decimal(x), parse_exact_decimal(\"0\")) "
                "for x in (\"30\",\"40\")]; end");
            QProcess verification;
            QSignalSpy finished{&verification,
                                qOverload<int, QProcess::ExitStatus>(&QProcess::finished)};
            const auto started = std::chrono::steady_clock::now();
            verification.start(
                qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
                QStringList{QStringLiteral("--startup-file=no"),
                            QStringLiteral("--threads=1"),
                            QStringLiteral("--project=") +
                                qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"),
                            QStringLiteral("-e"),
                            script,
                            baselinePath,
                            path,
                            QString::number(expectedEntities),
                            expectedJoinedOwner,
                            reversedPolyline ? QStringLiteral("reverse")
                                             : QStringLiteral("forward")});
            const bool completed = !finished.isEmpty() || finished.wait(120000);
            const double seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
            qInfo("Saved path physical-integrity verification: %.6f seconds", seconds);
            verificationError = QString::fromUtf8(verification.readAllStandardError());
            if (!completed || verification.exitStatus() != QProcess::NormalExit ||
                verification.exitCode() != 0) {
                if (verificationError.isEmpty()) {
                    verificationError = QStringLiteral("Saved path verification did not succeed");
                }
                return false;
            }
            return true;
        };
        QStringList owners;
        for (const auto& inputs : {QStringList{QStringLiteral("draw.line"),
                                               QStringLiteral("0,0"),
                                               QStringLiteral("10,0"),
                                               QString{}},
                                   QStringList{QStringLiteral("draw.line"),
                                               QStringLiteral("30,0"),
                                               QStringLiteral("40,0"),
                                               QString{}}}) {
            const QString before = window.semanticRevision();
            for (const auto& input : inputs) {
                QVERIFY(workspace->executeCommandText(input));
            }
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            const auto changed = qvariant_cast<QJsonObject>(responses.last().at(2))
                                     .value(QStringLiteral("changed_owner_ids"))
                                     .toArray();
            QCOMPARE(changed.size(), 1);
            owners.append(changed.first().toString());
        }
        const QJsonObject originalScene = responseScene();
        const QJsonObject originalLine = ownerItem(originalScene, owners[0]);
        const QJsonObject untouchedLine = ownerItem(originalScene, owners[1]);
        QVERIFY(!originalLine.isEmpty());
        QVERIFY(!untouchedLine.isEmpty());
        QVERIFY(workspace->replaceSelectionForSemanticIds({owners[0]}));
        QString before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"brk"}));
        QVERIFY(workspace->executeCommandText(QStringView{u"0,0"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(hasRetainedRejection(), 120000);
        QCOMPARE(window.semanticRevision(), before);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(workspace->executeCommandText(QStringView{u"5,0"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject splitScene = responseScene();
        QCOMPARE(splitScene.value(QStringLiteral("items")).toArray().size(), 3);
        QVERIFY(ownerItem(splitScene, owners[0]).isEmpty());
        QCOMPARE(ownerItem(splitScene, owners[1]), untouchedLine);
        QStringList parts;
        bool firstHalf = false;
        bool secondHalf = false;
        for (const auto& value : splitScene.value(QStringLiteral("items")).toArray()) {
            const QJsonObject item = value.toObject();
            const QString owner = item.value(QStringLiteral("owner_id")).toString();
            if (owner == owners[1]) {
                continue;
            }
            parts.append(owner);
            const QJsonArray points = item.value(QStringLiteral("points")).toArray();
            const bool first = points == QJsonArray{QJsonArray{0, 0}, QJsonArray{5, 0}};
            const bool second = points == QJsonArray{QJsonArray{5, 0}, QJsonArray{10, 0}};
            QVERIFY(first || second);
            firstHalf = firstHalf || first;
            secondHalf = secondHalf || second;
            for (const auto& property : {QStringLiteral("stroke_color"),
                                         QStringLiteral("stroke_pattern"),
                                         QStringLiteral("stroke_width")}) {
                QCOMPARE(item.value(property), originalLine.value(property));
            }
        }
        QCOMPARE(parts.size(), 2);
        QVERIFY(firstHalf && secondHalf);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY2(verifySavedPhysics(3, QString{}), qPrintable(verificationError));
        for (const auto& command : {QStringLiteral("undo"), QStringLiteral("redo")}) {
            before = window.semanticRevision();
            QVERIFY(workspace->executeCommandText(command));
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            QCOMPARE(responseScene(),
                     command == QStringLiteral("undo") ? originalScene : splitScene);
        }
        QVERIFY(workspace->replaceSelectionForSemanticIds(parts));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"reverse"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject reversedScene = responseScene();
        QCOMPARE(ownerItem(reversedScene, owners[1]), untouchedLine);
        for (const auto& owner : parts) {
            const QJsonObject originalPart = ownerItem(splitScene, owner);
            QJsonObject expected = originalPart;
            QJsonArray reversedPoints;
            const QJsonArray points = originalPart.value(QStringLiteral("points")).toArray();
            for (qsizetype point = points.size(); point > 0; --point) {
                reversedPoints.append(points[point - 1]);
            }
            expected.insert(QStringLiteral("points"), reversedPoints);
            QCOMPARE(ownerItem(reversedScene, owner), expected);
        }
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY2(verifySavedPhysics(3, QString{}), qPrintable(verificationError));
        for (const auto& command : {QStringLiteral("undo"), QStringLiteral("redo")}) {
            before = window.semanticRevision();
            QVERIFY(workspace->executeCommandText(command));
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            QCOMPARE(responseScene(),
                     command == QStringLiteral("undo") ? splitScene : reversedScene);
        }
        QVERIFY(workspace->replaceSelectionForSemanticIds({parts.first(), owners[1]}));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"j"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(hasRetainedRejection(), 120000);
        QCOMPARE(window.semanticRevision(), before);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(workspace->executeCommandText(QStringView{u"cancel"}));
        for (const auto& command : {QStringLiteral("undo"), QStringLiteral("redo")}) {
            before = window.semanticRevision();
            QVERIFY(workspace->executeCommandText(command));
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            QCOMPARE(responseScene(),
                     command == QStringLiteral("undo") ? splitScene : reversedScene);
        }
        std::reverse(parts.begin(), parts.end());
        QVERIFY(workspace->replaceSelectionForSemanticIds(parts));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"join"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject joinedScene = responseScene();
        QCOMPARE(joinedScene.value(QStringLiteral("items")).toArray().size(), 2);
        QCOMPARE(ownerItem(joinedScene, owners[1]), untouchedLine);
        QString joinedOwner;
        for (const auto& value : joinedScene.value(QStringLiteral("items")).toArray()) {
            const QJsonObject item = value.toObject();
            const QString owner = item.value(QStringLiteral("owner_id")).toString();
            if (owner == owners[1]) {
                continue;
            }
            QVERIFY(!parts.contains(owner));
            QVERIFY(owner != owners[0]);
            joinedOwner = owner;
            QCOMPARE(item.value(QStringLiteral("kind")).toString(), QStringLiteral("polyline"));
            QCOMPARE(item.value(QStringLiteral("points")).toArray(),
                     (QJsonArray{QJsonArray{0, 0}, QJsonArray{5, 0}, QJsonArray{10, 0}}));
        }
        QVERIFY(!joinedOwner.isEmpty());
        for (const auto& command : {QStringLiteral("undo"), QStringLiteral("redo")}) {
            before = window.semanticRevision();
            QVERIFY(workspace->executeCommandText(command));
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            QCOMPARE(responseScene(),
                     command == QStringLiteral("undo") ? reversedScene : joinedScene);
        }
        QVERIFY(workspace->replaceSelectionForSemanticIds({joinedOwner}));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"brk"}));
        QVERIFY(workspace->executeCommandText(QStringView{u"5,0"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(hasRetainedRejection(), 120000);
        QCOMPARE(window.semanticRevision(), before);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(workspace->executeCommandText(QStringView{u"cancel"}));
        QVERIFY(workspace->replaceSelectionForSemanticIds({joinedOwner}));
        QVERIFY(workspace->executeCommandText(QStringView{u"reverse"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject reversedPolylineScene = responseScene();
        QJsonObject expectedPolyline = ownerItem(joinedScene, joinedOwner);
        expectedPolyline.insert(QStringLiteral("points"),
                                QJsonArray{QJsonArray{10, 0}, QJsonArray{5, 0}, QJsonArray{0, 0}});
        QCOMPARE(ownerItem(reversedPolylineScene, joinedOwner), expectedPolyline);
        QCOMPARE(ownerItem(reversedPolylineScene, owners[1]), untouchedLine);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY2(verifySavedPhysics(2, joinedOwner, true), qPrintable(verificationError));
        for (const auto& command :
             {QStringLiteral("undo"), QStringLiteral("redo"), QStringLiteral("undo")}) {
            before = window.semanticRevision();
            QVERIFY(workspace->executeCommandText(command));
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            QCOMPARE(responseScene(),
                     command == QStringLiteral("undo") ? joinedScene : reversedPolylineScene);
        }
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY2(verifySavedPhysics(2, joinedOwner), qPrintable(verificationError));
        const qsizetype beforeReopen = responses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(responses.size() > beforeReopen || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(responseScene(), joinedScene);
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
        // NOLINTEND(clang-analyzer-cplusplus.NewDelete)
    }

    void nativeArrangementsRoundTrip_data() {
        QTest::addColumn<int>("arrangementKind");
        QTest::addColumn<bool>("mixedAnnotation");
        QTest::newRow("align-x") << 0 << false;
        QTest::newRow("align-y") << 1 << false;
        QTest::newRow("distribute-x") << 2 << false;
        QTest::newRow("distribute-y") << 3 << false;
        QTest::newRow("mixed-align-x") << 0 << true;
        QTest::newRow("mixed-align-y") << 1 << true;
        QTest::newRow("mixed-distribute-x") << 2 << true;
        QTest::newRow("mixed-distribute-y") << 3 << true;
    }

    void nativeArrangementsRoundTrip() {
        // QtTest retry helpers trigger a false positive in Qt's internal QPointer cleanup.
        // NOLINTBEGIN(clang-analyzer-cplusplus.NewDelete)
        QFETCH(int, arrangementKind);
        QFETCH(bool, mixedAnnotation);
        const auto configured = aimora::studio::shell::localDrawingServiceConfiguration(
            qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
            qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(configured.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto configuration = *configured;
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("arrangements.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        window.bindProjectService(service.client());
        window.show();
        QSignalSpy responses{service.client(), &ServiceClient::responseReceived};
        QStringList errors;
        bool annotationPromptExpected = mixedAnnotation;
        QTimer dialogs;
        connect(&dialogs, &QTimer::timeout, &window, [&]() {
            if (auto* error = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                errors.append(error->text());
                error->reject();
            } else if (auto* prompt =
                           qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                if (!annotationPromptExpected) {
                    errors.append(QStringLiteral("Unexpected arrangement annotation prompt"));
                    prompt->reject();
                } else {
                    annotationPromptExpected = false;
                    prompt->setTextValue(QStringLiteral("Aligned annotation"));
                    prompt->accept();
                }
            }
        });
        dialogs.start(10);
        const QString path = QDir{root.path()}.filePath(QStringLiteral("arrangement.aimora.yaml"));
        QVERIFY(window.createDrawingProject(path, QStringLiteral("Drawing arrangements")));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        auto* workspace = window.drawingWorkspace();
        QVERIFY(workspace != nullptr);
        const auto responseScene = [&responses]() {
            return qvariant_cast<QJsonObject>(responses.last().at(2))
                .value(QStringLiteral("drawing_scene"))
                .toObject();
        };
        const std::array<QPointF, 3> originalAnchors{
            QPointF{0.0, 1.0}, QPointF{2.0, 3.0}, QPointF{10.0, 9.0}};
        QStringList owners;
        for (const QPointF& anchor : originalAnchors) {
            const QString before = window.semanticRevision();
            const bool annotation = mixedAnnotation && owners.size() == 1;
            QVERIFY(workspace->executeCommandText(annotation ? QStringView{u"draw.text"}
                                                             : QStringView{u"draw.line"}));
            QVERIFY(workspace->executeCommandText(
                QStringLiteral("%1,%2").arg(anchor.x()).arg(anchor.y())));
            if (!annotation) {
                QVERIFY(workspace->executeCommandText(
                    QStringLiteral("%1,%2").arg(anchor.x() + 1.0).arg(anchor.y() + 2.0)));
            }
            QVERIFY(workspace->executeCommandText(QStringView{}));
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            const auto changed = qvariant_cast<QJsonObject>(responses.last().at(2))
                                     .value(QStringLiteral("changed_owner_ids"))
                                     .toArray();
            QCOMPARE(changed.size(), 1);
            owners.append(changed.first().toString());
        }
        QVERIFY(!annotationPromptExpected);
        const QJsonObject originalScene = responseScene();
        QStringList reversedOwners = owners;
        std::reverse(reversedOwners.begin(), reversedOwners.end());
        QVERIFY(workspace->replaceSelectionForSemanticIds(reversedOwners));
        const std::array<QString, 4> aliases{
            QStringLiteral("ax"), QStringLiteral("ay"), QStringLiteral("dx"), QStringLiteral("dy")};
        const QString& alias = aliases[static_cast<std::size_t>(arrangementKind)];
        QString before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(alias));
        if (arrangementKind < 2) {
            QVERIFY(workspace->executeCommandText(QStringView{u"0,0"}));
        }
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject arrangedScene = responseScene();
        const QJsonArray items = arrangedScene.value(QStringLiteral("items")).toArray();
        QCOMPARE(items.size(), 3);
        for (qsizetype index = 0; index < owners.size(); ++index) {
            QJsonObject selected;
            for (const auto& value : items) {
                const auto item = value.toObject();
                if (item.value(QStringLiteral("owner_id")).toString() == owners[index]) {
                    selected = item;
                }
            }
            QVERIFY(!selected.isEmpty());
            if (mixedAnnotation && index == 1) {
                continue;
            }
            QPointF expected = originalAnchors[static_cast<std::size_t>(index)];
            if (arrangementKind == 0) {
                expected.setX(0.0);
            } else if (arrangementKind == 1) {
                expected.setY(0.0);
            } else if (arrangementKind == 2 && index == 1) {
                expected.setX(5.0);
            } else if (arrangementKind == 3 && index == 1) {
                expected.setY(5.0);
            }
            const QJsonArray points = selected.value(QStringLiteral("points")).toArray();
            QCOMPARE(points.size(), 2);
            QCOMPARE(points.first().toArray(), (QJsonArray{expected.x(), expected.y()}));
            QCOMPARE(points.last().toArray(), (QJsonArray{expected.x() + 1.0, expected.y() + 2.0}));
        }
        QVERIFY(workspace->replaceSelectionForSemanticIds(reversedOwners));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(alias));
        if (arrangementKind < 2) {
            QVERIFY(workspace->executeCommandText(QStringView{u"0,0"}));
        }
        QVERIFY(workspace->executeCommandText(QStringView{}));
        const auto hasRetainedRejection = [&window]() {
            for (const auto* input : window.findChildren<QLineEdit*>()) {
                if (input->property("aimoraInputRejected").toBool()) {
                    return true;
                }
            }
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(hasRetainedRejection(), 120000);
        QCOMPARE(window.semanticRevision(), before);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(workspace->executeCommandText(QStringView{u"cancel"}));
        for (const auto& command : {QStringLiteral("undo"), QStringLiteral("redo")}) {
            before = window.semanticRevision();
            QVERIFY(workspace->executeCommandText(command));
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            QCOMPARE(responseScene(),
                     command == QStringLiteral("undo") ? originalScene : arrangedScene);
        }
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        if (mixedAnnotation) {
            QPointF expected = originalAnchors[1];
            if (arrangementKind == 0) {
                expected.setX(0.0);
            } else if (arrangementKind == 1) {
                expected.setY(0.0);
            } else if (arrangementKind == 2) {
                expected.setX(5.0);
            } else {
                expected.setY(5.0);
            }
            const QString verificationScript = QStringLiteral(
                "using AIMORAService, AIMORAProject; "
                "project = open_project(ARGS[1]).value.project; "
                "label = only(label for label in project.drawings.labels "
                "if label.identity.id == ProjectId(ARGS[2])); "
                "@assert label.text == \"Aligned annotation\"; "
                "@assert label.anchor == DrawingCoordinate(parse_exact_decimal(ARGS[3]), "
                "parse_exact_decimal(ARGS[4])); "
                "@assert length(project.drawings.entities) == 2");
            QProcess verification;
            QSignalSpy finished{&verification,
                                qOverload<int, QProcess::ExitStatus>(&QProcess::finished)};
            const auto verificationStarted = std::chrono::steady_clock::now();
            verification.start(
                qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
                QStringList{QStringLiteral("--startup-file=no"),
                            QStringLiteral("--threads=1"),
                            QStringLiteral("--project=") +
                                qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"),
                            QStringLiteral("-e"),
                            verificationScript,
                            path,
                            owners[1],
                            QString::number(expected.x()),
                            QString::number(expected.y())});
            QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 120000);
            const double verificationSeconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                              verificationStarted)
                    .count();
            qInfo("Saved canonical annotation verification: %.6f seconds", verificationSeconds);
            const QByteArray verificationErrors = verification.readAllStandardError();
            QVERIFY2(verification.exitStatus() == QProcess::NormalExit &&
                         verification.exitCode() == 0,
                     verificationErrors.constData());
        }
        const qsizetype beforeReopen = responses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(responses.size() > beforeReopen || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(responseScene(), arrangedScene);
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
        // NOLINTEND(clang-analyzer-cplusplus.NewDelete)
    }

    void nativeCurveGripsKeysAndPersistence() {
        // QtTest retry helpers trigger a false positive in Qt's internal QPointer cleanup.
        // NOLINTBEGIN(clang-analyzer-cplusplus.NewDelete)
        const auto configured = aimora::studio::shell::localDrawingServiceConfiguration(
            qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
            qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(configured.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto configuration = *configured;
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("curves.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        window.bindProjectService(service.client());
        window.resize(1200, 800);
        window.show();
        QSignalSpy responses{service.client(), &ServiceClient::responseReceived};
        QStringList errors;
        QTimer dialogs;
        connect(&dialogs, &QTimer::timeout, &window, [&]() {
            if (auto* error = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                errors.append(error->text());
                error->reject();
            } else if (auto* scale = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
                       scale != nullptr &&
                       scale->windowTitle() == QStringLiteral("Scale Drafting Objects")) {
                errors.append(QStringLiteral("Ellipse grip already supplied both scale factors."));
                scale->reject();
            }
        });
        dialogs.start(10);
        const QString path = QDir{root.path()}.filePath(QStringLiteral("curves.aimora.yaml"));
        QVERIFY(window.createDrawingProject(path, QStringLiteral("Curve editing")));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        auto* workspace = window.drawingWorkspace();
        QVERIFY(workspace != nullptr);
        workspace->setGridSnapEnabled(false);
        workspace->setObjectSnapEnabled(false);
        const auto responseScene = [&responses]() {
            return qvariant_cast<QJsonObject>(responses.last().at(2))
                .value(QStringLiteral("drawing_scene"))
                .toObject();
        };
        const auto ownerItem = [](const QJsonObject& scene, const QString& owner) {
            for (const auto& value : scene.value(QStringLiteral("items")).toArray()) {
                const QJsonObject item = value.toObject();
                if (item.value(QStringLiteral("owner_id")).toString() == owner) {
                    return item;
                }
            }
            return QJsonObject{};
        };
        const std::array<QStringList, 2> curves{QStringList{QStringLiteral("draw.circle"),
                                                            QStringLiteral("0,0"),
                                                            QStringLiteral("20,0"),
                                                            QString{}},
                                                QStringList{QStringLiteral("draw.ellipse"),
                                                            QStringLiteral("60,80"),
                                                            QStringLiteral("140,120"),
                                                            QString{}}};
        QStringList owners;
        for (const auto& inputs : curves) {
            const QString before = window.semanticRevision();
            for (const auto& input : inputs) {
                QVERIFY(workspace->executeCommandText(input));
            }
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            const auto changed = qvariant_cast<QJsonObject>(responses.last().at(2))
                                     .value(QStringLiteral("changed_owner_ids"))
                                     .toArray();
            QCOMPARE(changed.size(), 1);
            owners.append(changed.first().toString());
        }
        const QJsonObject beforeResize = responseScene();
        QVERIFY(workspace->replaceSelectionForSemanticIds({owners[1]}));
        auto* ellipseSurface = workspace->interactionSurface();
        const auto ellipseViewport = workspace->precisionViewport();
        const auto grip = ellipseViewport.pixelPoint({140, 100}, ellipseSurface->size()).toPoint();
        const auto destination =
            ellipseViewport.pixelPoint({160, 100}, ellipseSurface->size()).toPoint();
        const QString resizeBase = window.semanticRevision();
        QTest::mousePress(ellipseSurface, Qt::LeftButton, Qt::NoModifier, grip);
        QTest::mouseMove(ellipseSurface, destination);
        QTest::mouseRelease(ellipseSurface, Qt::LeftButton, Qt::NoModifier, destination);
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != resizeBase || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const auto resized =
            ownerItem(responseScene(), owners[1]).value(QStringLiteral("ellipse_bounds")).toArray();
        QCOMPARE(resized, (QJsonArray{QJsonArray{40, 80}, QJsonArray{160, 120}}));
        const QString resizedRevision = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != resizedRevision || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(responseScene(), beforeResize);

        for (qsizetype index = 0; index < owners.size(); ++index) {
            const QString& owner = owners[index];
            const QJsonObject originalScene = responseScene();
            const QJsonObject originalItem = ownerItem(originalScene, owner);
            QVERIFY(!originalItem.isEmpty());
            const QJsonArray originalPoints =
                originalItem.value(QStringLiteral("points")).toArray();
            QVERIFY(!originalPoints.isEmpty());
            QVERIFY(workspace->replaceSelectionForSemanticIds({owner}));
            QWidget* surface = workspace->interactionSurface();
            const QPointF center = index == 0 ? QPointF{} : QPointF{100.0, 100.0};
            const auto viewport = workspace->precisionViewport();
            const QSizeF extent{surface->size()};
            const QPoint start = viewport.pixelPoint(center, extent).toPoint();
            const QPoint end = viewport.pixelPoint(center + QPointF{12.0, 6.0}, extent).toPoint();
            const QPointF delta = viewport.scenePoint(end, extent) - center;
            QString before = window.semanticRevision();
            QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, start);
            QTest::mouseMove(surface, end, 0);
            QCOMPARE(window.semanticRevision(), before);
            QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, end);
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            const QJsonObject movedScene = responseScene();
            const auto movedPoints =
                ownerItem(movedScene, owner).value(QStringLiteral("points")).toArray();
            QCOMPARE(movedPoints.size(), originalPoints.size());
            for (qsizetype point = 0; point < originalPoints.size(); ++point) {
                const QJsonArray original = originalPoints[point].toArray();
                const QJsonArray moved = movedPoints[point].toArray();
                QVERIFY(std::abs(moved[0].toDouble() - original[0].toDouble() - delta.x()) < 1e-8);
                QVERIFY(std::abs(moved[1].toDouble() - original[1].toDouble() - delta.y()) < 1e-8);
            }
            QCOMPARE(ownerItem(movedScene, owners[1 - index]),
                     ownerItem(originalScene, owners[1 - index]));
            for (const auto& command : {QStringLiteral("undo"), QStringLiteral("redo")}) {
                before = window.semanticRevision();
                QVERIFY(workspace->executeCommandText(command));
                QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                         120000);
                QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
                QCOMPARE(responseScene(),
                         command == QStringLiteral("undo") ? originalScene : movedScene);
            }
            QVERIFY(workspace->replaceSelectionForSemanticIds({owner}));
            before = window.semanticRevision();
            QTest::keyClick(surface, Qt::Key_Right);
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            const QJsonObject nudgedScene = responseScene();
            const auto nudgedFirst = ownerItem(nudgedScene, owner)
                                         .value(QStringLiteral("points"))
                                         .toArray()
                                         .first()
                                         .toArray();
            QVERIFY(std::abs(nudgedFirst[0].toDouble() -
                             movedPoints.first().toArray()[0].toDouble() - 1.0) < 1e-8);
            QVERIFY(workspace->replaceSelectionForSemanticIds({owner}));
            before = window.semanticRevision();
            QTest::keyClick(surface, Qt::Key_Delete);
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            QVERIFY(ownerItem(responseScene(), owner).isEmpty());
            before = window.semanticRevision();
            QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            QCOMPARE(responseScene(), nudgedScene);
        }
        const QJsonObject finalScene = responseScene();
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const qsizetype beforeReopen = responses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(responses.size() > beforeReopen || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(responseScene(), finalScene);
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
        // NOLINTEND(clang-analyzer-cplusplus.NewDelete)
    }

    void nativeDimensionsTablesAndHatchesRoundTrip() {
        QCOMPARE(QApplication::platformName(), QStringLiteral("offscreen"));
        const auto configured = aimora::studio::shell::localDrawingServiceConfiguration(
            qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
            qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(configured.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto configuration = *configured;
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("annotations.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        window.bindProjectService(service.client());
        QSignalSpy responses{service.client(), &ServiceClient::responseReceived};
        QStringList errors;
        QStringList answers{QStringLiteral("Feeder note"),
                            QStringLiteral("Name\tRating\nFeeder\t100 A"),
                            QStringLiteral("10"),
                            QStringLiteral("5")};
        bool editDimensionTypography = false;
        QTimer dialogs;
        connect(&dialogs, &QTimer::timeout, &window, [&]() {
            if (auto* error = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                errors.append(error->text());
                error->reject();
                service.stop();
            } else if (auto* prompt =
                           qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                if (answers.isEmpty()) {
                    errors.append(QStringLiteral("Unexpected annotation prompt"));
                    prompt->reject();
                } else {
                    prompt->setTextValue(answers.takeFirst());
                    prompt->accept();
                }
            } else if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                       dialog != nullptr &&
                       dialog->objectName() == QStringLiteral("drawingAppearanceDialog")) {
                auto* size = dialog->findChild<QLineEdit*>(QStringLiteral("fontPointSize"));
                auto* weight = dialog->findChild<QComboBox*>(QStringLiteral("fontWeight"));
                auto* buttons = dialog->findChild<QDialogButtonBox*>();
                if (!editDimensionTypography || size == nullptr || weight == nullptr ||
                    buttons == nullptr) {
                    errors.append(QStringLiteral("Dimension typography controls are missing"));
                    dialog->reject();
                    return;
                }
                size->setText(QStringLiteral("22"));
                weight->setCurrentIndex(weight->findData(true));
                editDimensionTypography = false;
                buttons->button(QDialogButtonBox::Ok)->click();
            }
        });
        dialogs.start(10);
        const QString path = QDir{root.path()}.filePath(QStringLiteral("annotations.aimora.yaml"));
        QVERIFY(window.createDrawingProject(path, QStringLiteral("Drafting annotations")));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        auto* workspace = window.drawingWorkspace();
        const QList<QStringList> journeys{
            {QStringLiteral("dim"),
             QStringLiteral("0,0"),
             QStringLiteral("3,4"),
             QStringLiteral("0,5"),
             QString{}},
            {QStringLiteral("dra"), QStringLiteral("10,0"), QStringLiteral("13,4"), QString{}},
            {QStringLiteral("ddia"), QStringLiteral("20,0"), QStringLiteral("23,4"), QString{}},
            {QStringLiteral("ddia"), QStringLiteral("100,0"), QStringLiteral("101,1"), QString{}},
            {QStringLiteral("dan"),
             QStringLiteral("30,0"),
             QStringLiteral("35,0"),
             QStringLiteral("30,5"),
             QString{}},
            {QStringLiteral("le"), QStringLiteral("20,20"), QStringLiteral("25,25"), QString{}},
            {QStringLiteral("h"),
             QStringLiteral("40,0"),
             QStringLiteral("50,0"),
             QStringLiteral("50,10"),
             QStringLiteral("40,10"),
             QString{}},
            {QStringLiteral("tb"), QStringLiteral("60,0"), QString{}}};
        QJsonObject beforeTableScene;
        for (const auto& journey : journeys) {
            const QString before = window.semanticRevision();
            if (journey.first() == QStringLiteral("tb")) {
                beforeTableScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                       .value(QStringLiteral("drawing_scene"))
                                       .toObject();
            }
            for (const auto& input : journey) {
                QVERIFY2(workspace->executeCommandText(input), qPrintable(input));
            }
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        }
        QVERIFY(answers.isEmpty());
        const QJsonObject tableResult = qvariant_cast<QJsonObject>(responses.last().at(2));
        const QJsonObject completedScene =
            tableResult.value(QStringLiteral("drawing_scene")).toObject();
        QStringList visibleTexts;
        for (const auto& value : completedScene.value(QStringLiteral("items")).toArray()) {
            const auto item = value.toObject();
            if (item.value(QStringLiteral("kind")).toString() == QStringLiteral("text")) {
                visibleTexts.append(item.value(QStringLiteral("text")).toString());
            }
        }
        QCOMPARE(visibleTexts.size(), qsizetype{10});
        for (const QString& expected : {QStringLiteral("5"),
                                        QStringLiteral("R 5"),
                                        QStringLiteral("D 10"),
                                        QStringLiteral("D sqrt(8)"),
                                        QStringLiteral("Feeder note"),
                                        QStringLiteral("Name"),
                                        QStringLiteral("Rating"),
                                        QStringLiteral("Feeder"),
                                        QStringLiteral("100 A")}) {
            QVERIFY2(visibleTexts.contains(expected), qPrintable(visibleTexts.join(',')));
        }
        QVERIFY(std::any_of(visibleTexts.cbegin(), visibleTexts.cend(), [](const QString& text) {
            return text.startsWith(QStringLiteral("90"));
        }));
        const QJsonArray groups = tableResult.value(QStringLiteral("drawing_groups")).toArray();
        QCOMPARE(groups.size(), 1);
        QCOMPARE(groups.first().toObject().value(QStringLiteral("member_ids")).toArray().size(),
                 10);
        QVERIFY(workspace->sceneSurface()->scene() != nullptr);
        QCOMPARE(workspace->sceneSurface()->scene()->texts().size(), qsizetype{10});
        QString before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 beforeTableScene);
        QVERIFY(qvariant_cast<QJsonObject>(responses.last().at(2))
                    .value(QStringLiteral("drawing_groups"))
                    .toArray()
                    .isEmpty());
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 completedScene);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        const qsizetype beforeReopen = responses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(responses.size() > beforeReopen || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 completedScene);
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_groups"))
                     .toArray(),
                 groups);
        QCOMPARE(workspace->sceneSurface()->scene()->texts().size(), qsizetype{10});
        QStringList typographyOwners;
        for (const auto& value : completedScene.value(QStringLiteral("items")).toArray()) {
            const auto item = value.toObject();
            if (item.value(QStringLiteral("kind")).toString() == QStringLiteral("text")) {
                typographyOwners.append(item.value(QStringLiteral("owner_id")).toString());
            }
        }
        typographyOwners.removeDuplicates();
        QCOMPARE(typographyOwners.size(), qsizetype{10});
        editDimensionTypography = true;
        before = window.semanticRevision();
        QVERIFY(
            workspace->beginSemanticCommand(QStringView{u"modify.appearance"}, typographyOwners));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(!editDimensionTypography);
        const QJsonObject styledScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                            .value(QStringLiteral("drawing_scene"))
                                            .toObject();
        for (const auto& text : workspace->sceneSurface()->scene()->texts()) {
            QCOMPARE(text.pointSize, 22.0);
            QVERIFY(text.bold);
        }
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 completedScene);
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 styledScene);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        const qsizetype beforeTypographyReopen = responses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(responses.size() > beforeTypographyReopen || !errors.isEmpty(),
                                 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 styledScene);
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_groups"))
                     .toArray(),
                 groups);
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
    }

    void nativeLineTrimRoundTrip() {
        QCOMPARE(QApplication::platformName(), QStringLiteral("offscreen"));
        const auto configured = aimora::studio::shell::localDrawingServiceConfiguration(
            qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
            qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(configured.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto configuration = *configured;
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("trim.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        window.bindProjectService(service.client());
        QStringList errors;
        bool supplyLink = false;
        bool supplyPlotWidth = false;
        bool supplyProfileText = false;
        QTimer observer;
        connect(&observer, &QTimer::timeout, &window, [&]() {
            if (supplyProfileText) {
                if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                    dialog->setTextValue(QStringLiteral("Not a path"));
                    supplyProfileText = false;
                    dialog->accept();
                }
            }
            if (supplyPlotWidth) {
                if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                    dialog != nullptr &&
                    dialog->objectName() == QStringLiteral("drawingAppearanceDialog")) {
                    if (auto* width =
                            dialog->findChild<QLineEdit*>(QStringLiteral("plotLineweight"))) {
                        width->setText(QStringLiteral("0.35"));
                        supplyPlotWidth = false;
                        dialog->accept();
                    }
                }
            }
            if (supplyLink) {
                if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                    dialog->setTextValue(QStringLiteral("https://example.org/drawing/trim"));
                    supplyLink = false;
                    dialog->accept();
                }
            }
            if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                errors.append(dialog->text());
                dialog->reject();
            }
        });
        observer.start(10);
        QSignalSpy responses{service.client(), &ServiceClient::responseReceived};
        const QString path = QDir{root.path()}.filePath(QStringLiteral("trim.aimora.yaml"));
        QVERIFY(window.createDrawingProject(path, QStringLiteral("Trim journey")));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        auto* workspace = window.drawingWorkspace();
        const QList<QStringList> lines{
            {QStringLiteral("l"), QStringLiteral("0,0"), QStringLiteral("10,10"), QString{}},
            {QStringLiteral("l"), QStringLiteral("5,0"), QStringLiteral("5,10"), QString{}}};
        for (const auto& inputs : lines) {
            const QString before = window.semanticRevision();
            for (const QString& input : inputs) {
                QVERIFY(workspace->executeCommandText(input));
            }
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        }
        const QJsonObject originalScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                              .value(QStringLiteral("drawing_scene"))
                                              .toObject();
        QVERIFY(window.commandAction(QStringView{u"modify.trim"})->isEnabled());
        QVERIFY(workspace->executeCommandText(QStringView{u"selectall"}));
        const QString beforeTrim = window.semanticRevision();
        const auto retainedRejection = [&window]() {
            for (const auto* input : window.findChildren<QLineEdit*>()) {
                if (input->property("aimoraInputRejected").toBool()) {
                    return true;
                }
            }
            return false;
        };
        const auto repliesBeforePolyline = responses.size();
        for (const QString& input : {QStringLiteral("pl"),
                                     QStringLiteral("40,0"),
                                     QStringLiteral("45,5"),
                                     QStringLiteral("50,10"),
                                     QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(responses.size() > repliesBeforePolyline, 120000);
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const auto polylineResponse = qvariant_cast<QJsonObject>(responses.last().at(2));
        const auto polylineOwner = polylineResponse.value(QStringLiteral("changed_owner_ids"))
                                       .toArray()
                                       .first()
                                       .toString();
        QVERIFY(!polylineOwner.isEmpty());
        const auto repliesBeforeLabel = responses.size();
        supplyProfileText = true;
        for (const QString& input : {QStringLiteral("text"), QStringLiteral("60,20"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(responses.size() > repliesBeforeLabel, 120000);
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 120000);
        QVERIFY(!supplyProfileText);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const auto labelResponse = qvariant_cast<QJsonObject>(responses.last().at(2));
        const auto rejectedLabelOwner =
            labelResponse.value(QStringLiteral("changed_owner_ids")).toArray().first().toString();
        QVERIFY(!rejectedLabelOwner.isEmpty());
        const auto recoveryScene = labelResponse.value(QStringLiteral("drawing_scene")).toObject();
        QString cuttingOwner;
        for (const auto& originalItem : originalScene.value(QStringLiteral("items")).toArray()) {
            const auto record = originalItem.toObject();
            if (record.value(QStringLiteral("points")).toArray() ==
                QJsonArray{QJsonArray{5, 0}, QJsonArray{5, 10}}) {
                cuttingOwner = record.value(QStringLiteral("owner_id")).toString();
            }
        }
        QVERIFY(!cuttingOwner.isEmpty());
        const QList<QStringList> unsupportedInputs{
            {QStringLiteral("trim"), QStringLiteral("5,5"), QStringLiteral("1,1"), QString{}},
            {QStringLiteral("extend"), QStringLiteral("15,15"), QStringLiteral("1,1"), QString{}},
            {QStringLiteral("offset"), QStringLiteral("4,0"), QString{}},
            {QStringLiteral("brk"), QStringLiteral("45,5"), QString{}},
            {QStringLiteral("j"), QString{}},
            {QStringLiteral("reverse"), QString{}}};
        qsizetype rejectedAliasCases = 0;
        for (const auto& rejectedOwner : QStringList{polylineOwner, rejectedLabelOwner}) {
            for (const auto& inputs : unsupportedInputs) {
                if (inputs.first() == QStringLiteral("reverse") && rejectedOwner == polylineOwner) {
                    continue;
                }
                ++rejectedAliasCases;
                const bool needsBoundary = inputs.first() == QStringLiteral("trim") ||
                                           inputs.first() == QStringLiteral("extend") ||
                                           inputs.first() == QStringLiteral("j");
                QVERIFY(workspace->replaceSelectionForSemanticIds(
                    needsBoundary ? QStringList{rejectedOwner, cuttingOwner}
                                  : QStringList{rejectedOwner}));
                const auto retainedScene = workspace->sceneSurface()->scene();
                const auto priorRevision = window.semanticRevision();
                const auto priorReplies = responses.size();
                const auto priorDispatches = workspace->dispatchedCanonicalEditCount();
                for (const auto& input : inputs) {
                    QVERIFY(workspace->executeCommandText(input));
                }
                QTRY_VERIFY_WITH_TIMEOUT(responses.size() > priorReplies, 120000);
                QTRY_COMPARE_WITH_TIMEOUT(
                    service.client()->pendingRequestCount(), qsizetype{0}, 120000);
                QTRY_VERIFY_WITH_TIMEOUT(retainedRejection(), 120000);
                QVERIFY(!responses.last().at(1).toBool());
                QCOMPARE(window.semanticRevision(), priorRevision);
                QCOMPARE(workspace->sceneSurface()->scene(), retainedScene);
                QCOMPARE(workspace->dispatchedCanonicalEditCount(), priorDispatches + 1);
                QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
                QTest::keyClick(workspace->interactionSurface(), Qt::Key_Escape);
                QCOMPARE(service.client()->pendingRequestCount(), qsizetype{0});
                QVERIFY(workspace->replaceSelectionForSemanticIds({polylineOwner}));
                for (const QString& input : {QStringLiteral("reverse"), QString{}}) {
                    QVERIFY(workspace->executeCommandText(input));
                }
                QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != priorRevision, 120000);
                const auto priorUndo = window.semanticRevision();
                QVERIFY(workspace->executeCommandText(u"undo"));
                QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != priorUndo, 120000);
                QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                             .value(QStringLiteral("drawing_scene"))
                             .toObject(),
                         recoveryScene);
            }
        }
        QVERIFY(workspace->replaceSelectionForSemanticIds({polylineOwner, rejectedLabelOwner}));
        QCOMPARE(rejectedAliasCases, qsizetype{11});
        qInfo("Native path ownership rejection cases: 11; valid recovery and exact undo verified.");
        const auto beforeErase = window.semanticRevision();
        for (const QString& input : {QStringLiteral("erase"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeErase, 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 originalScene);
        QString geometryTargetOwner;
        for (const auto& value : originalScene.value(QStringLiteral("items")).toArray()) {
            const auto record = value.toObject();
            if (record.value(QStringLiteral("points")).toArray() ==
                QJsonArray{QJsonArray{0, 0}, QJsonArray{10, 10}}) {
                geometryTargetOwner = record.value(QStringLiteral("owner_id")).toString();
            }
        }
        QVERIFY(!geometryTargetOwner.isEmpty());
        const QList<QStringList> boundarySeeds{
            {QStringLiteral("15,0"), QStringLiteral("15,20")},
            {QStringLiteral("10,10"), QStringLiteral("20,10")},
            {QStringLiteral("10.0000000000000000000000000000000001,10"), QStringLiteral("20,10")},
            {QStringLiteral("10,10"), QStringLiteral("10,20")},
            {QStringLiteral("10,10"), QStringLiteral("0,0")}};
        QStringList boundaryOwners;
        for (const auto& coordinates : boundarySeeds) {
            const auto priorRevision = window.semanticRevision();
            for (const auto& input :
                 QStringList{QStringLiteral("l"), coordinates[0], coordinates[1], QString{}}) {
                QVERIFY(workspace->executeCommandText(input));
            }
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != priorRevision, 120000);
            QTRY_COMPARE_WITH_TIMEOUT(
                service.client()->pendingRequestCount(), qsizetype{0}, 120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            boundaryOwners.append(qvariant_cast<QJsonObject>(responses.last().at(2))
                                      .value(QStringLiteral("changed_owner_ids"))
                                      .toArray()
                                      .first()
                                      .toString());
        }
        QCOMPARE(boundaryOwners.size(), qsizetype{5});
        const auto boundaryScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                       .value(QStringLiteral("drawing_scene"))
                                       .toObject();
        struct GeometryBoundaryCase {
            QStringList owners;
            QStringList inputs;
        };
        const QList<GeometryBoundaryCase> boundaryCases{
            {{geometryTargetOwner, boundaryOwners[2]}, {QStringLiteral("j"), QString{}}},
            {{geometryTargetOwner, boundaryOwners[1], boundaryOwners[3]},
             {QStringLiteral("j"), QString{}}},
            {{geometryTargetOwner, boundaryOwners[4]}, {QStringLiteral("j"), QString{}}},
            {{geometryTargetOwner, cuttingOwner},
             {QStringLiteral("trim"), QStringLiteral("6,6"), QStringLiteral("1,1"), QString{}}},
            {{geometryTargetOwner, cuttingOwner},
             {QStringLiteral("trim"), QStringLiteral("5,5"), QStringLiteral("5,5"), QString{}}},
            {{geometryTargetOwner, boundaryOwners[0]},
             {QStringLiteral("extend"), QStringLiteral("15,14"), QStringLiteral("1,1"), QString{}}},
            {{geometryTargetOwner, cuttingOwner},
             {QStringLiteral("extend"), QStringLiteral("5,5"), QStringLiteral("1,1"), QString{}}},
            {{geometryTargetOwner, boundaryOwners[0]},
             {QStringLiteral("extend"),
              QStringLiteral("16,16"),
              QStringLiteral("1,1"),
              QString{}}}};
        QCOMPARE(boundaryCases.size(), qsizetype{8});
        for (const auto& boundaryCase : boundaryCases) {
            QVERIFY(workspace->replaceSelectionForSemanticIds(boundaryCase.owners));
            const auto priorRevision = window.semanticRevision();
            const auto priorReplies = responses.size();
            const auto retained = workspace->sceneSurface()->scene();
            for (const auto& input : boundaryCase.inputs) {
                QVERIFY(workspace->executeCommandText(input));
            }
            QTRY_VERIFY_WITH_TIMEOUT(responses.size() > priorReplies, 120000);
            QTRY_COMPARE_WITH_TIMEOUT(
                service.client()->pendingRequestCount(), qsizetype{0}, 120000);
            QVERIFY(!responses.last().at(1).toBool());
            QCOMPARE(responses.last().at(3).toString(), QStringLiteral("SEMANTIC_EDIT_REJECTED"));
            QVERIFY(retainedRejection());
            QCOMPARE(window.semanticRevision(), priorRevision);
            QCOMPARE(workspace->sceneSurface()->scene(), retained);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            QTest::keyClick(workspace->interactionSurface(), Qt::Key_Escape);
            QVERIFY(workspace->replaceSelectionForSemanticIds({geometryTargetOwner}));
            QVERIFY(workspace->executeCommandText(u"reverse"));
            QVERIFY(workspace->executeCommandText(QStringView{}));
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != priorRevision, 120000);
            const auto beforeBoundaryUndo = window.semanticRevision();
            QVERIFY(workspace->executeCommandText(u"undo"));
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeBoundaryUndo, 120000);
            QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                         .value(QStringLiteral("drawing_scene"))
                         .toObject(),
                     boundaryScene);
        }
        QVERIFY(
            workspace->replaceSelectionForSemanticIds({geometryTargetOwner, geometryTargetOwner}));
        QCOMPARE(workspace->selection().selectedIds().size(), qsizetype{1});
        QVERIFY(workspace->replaceSelectionForSemanticIds(boundaryOwners));
        const auto beforeBoundaryRemoval = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(u"erase"));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeBoundaryRemoval, 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 originalScene);
        qInfo("Native geometry boundaries: eight exact rejections and duplicate-selection "
              "deduplication verified.");
        QVERIFY(workspace->executeCommandText(u"selectall"));
        const auto beforeSupportedTrim = window.semanticRevision();
        for (const QString& input :
             {QStringLiteral("trim"), QStringLiteral("5,5"), QStringLiteral("5,5"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(retainedRejection(), 120000);
        QCOMPARE(window.semanticRevision(), beforeSupportedTrim);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        for (const QString& input : {QStringLiteral("1,1"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(
            window.semanticRevision() != beforeSupportedTrim || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject trimmedScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                             .value(QStringLiteral("drawing_scene"))
                                             .toObject();
        const QJsonArray items = trimmedScene.value(QStringLiteral("items")).toArray();
        QCOMPARE(items.size(), 2);
        bool shortenedTarget = false;
        bool intactBoundary = false;
        for (const auto& item : items) {
            const auto points = item.toObject().value(QStringLiteral("points")).toArray();
            shortenedTarget =
                shortenedTarget || points == QJsonArray{QJsonArray{0, 0}, QJsonArray{5, 5}};
            intactBoundary =
                intactBoundary || points == QJsonArray{QJsonArray{5, 0}, QJsonArray{5, 10}};
        }
        QVERIFY(shortenedTarget && intactBoundary);
        QString before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 originalScene);
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 trimmedScene);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const qsizetype priorResponses = responses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(responses.size() > priorResponses || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 trimmedScene);
        QString targetId;
        for (const auto& item : items) {
            if (item.toObject().value(QStringLiteral("points")).toArray() ==
                QJsonArray{QJsonArray{0, 0}, QJsonArray{5, 5}}) {
                targetId = item.toObject().value(QStringLiteral("owner_id")).toString();
            }
        }
        QVERIFY(!targetId.isEmpty());
        QVERIFY(window.commandAction(QStringView{u"modify.offset_through"})->isEnabled());
        QVERIFY(workspace->replaceSelectionForSemanticIds({targetId}));
        before = window.semanticRevision();
        for (const QString& input : {QStringLiteral("offset"), QStringLiteral("2,2"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(retainedRejection(), 120000);
        QCOMPARE(window.semanticRevision(), before);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        for (const QString& input : {QStringLiteral("20,0"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject offsetScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                            .value(QStringLiteral("drawing_scene"))
                                            .toObject();
        bool offsetPresent = false;
        for (const auto& item : offsetScene.value(QStringLiteral("items")).toArray()) {
            offsetPresent =
                offsetPresent || item.toObject().value(QStringLiteral("points")).toArray() ==
                                     QJsonArray{QJsonArray{20, 0}, QJsonArray{25, 5}};
        }
        QVERIFY(offsetPresent);
        before = window.semanticRevision();
        for (const QString& input :
             {QStringLiteral("l"), QStringLiteral("15,0"), QStringLiteral("15,20"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject boundaryResponse = qvariant_cast<QJsonObject>(responses.last().at(2));
        const QString boundaryId = boundaryResponse.value(QStringLiteral("changed_owner_ids"))
                                       .toArray()
                                       .first()
                                       .toString();
        QVERIFY(!boundaryId.isEmpty());
        const QJsonObject beforeExtension =
            boundaryResponse.value(QStringLiteral("drawing_scene")).toObject();
        QVERIFY(window.commandAction(QStringView{u"modify.extend"})->isEnabled());
        QVERIFY(workspace->replaceSelectionForSemanticIds({targetId, boundaryId}));
        before = window.semanticRevision();
        for (const QString& input : {QStringLiteral("extend"),
                                     QStringLiteral("15,15"),
                                     QStringLiteral("15,15"),
                                     QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(retainedRejection(), 120000);
        QCOMPARE(window.semanticRevision(), before);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        for (const QString& input : {QStringLiteral("1,1"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject extendedScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                              .value(QStringLiteral("drawing_scene"))
                                              .toObject();
        bool extendedTarget = false;
        for (const auto& item : extendedScene.value(QStringLiteral("items")).toArray()) {
            if (item.toObject().value(QStringLiteral("owner_id")).toString() == targetId) {
                extendedTarget = item.toObject().value(QStringLiteral("points")).toArray() ==
                                 QJsonArray{QJsonArray{0, 0}, QJsonArray{15, 15}};
            }
        }
        QVERIFY(extendedTarget);
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 beforeExtension);
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 extendedScene);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const qsizetype beforeReopen = responses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(responses.size() > beforeReopen || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 extendedScene);
        QVERIFY(window.commandAction(QStringView{u"modify.link"})->isEnabled());
        QVERIFY(workspace->replaceSelectionForSemanticIds({targetId}));
        supplyLink = true;
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"link"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonArray linked = qvariant_cast<QJsonObject>(responses.last().at(2))
                                      .value(QStringLiteral("drawing_links"))
                                      .toArray();
        QCOMPARE(linked.size(), 1);
        QCOMPARE(linked.first().toObject().value(QStringLiteral("owner_id")).toString(), targetId);
        QCOMPARE(linked.first().toObject().value(QStringLiteral("target")).toString(),
                 QStringLiteral("https://example.org/drawing/trim"));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(qvariant_cast<QJsonObject>(responses.last().at(2))
                    .value(QStringLiteral("drawing_links"))
                    .toArray()
                    .isEmpty());
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_links"))
                     .toArray(),
                 linked);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        const qsizetype beforeLinkedReopen = responses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(responses.size() > beforeLinkedReopen || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_links"))
                     .toArray(),
                 linked);
        QVERIFY(workspace->replaceSelectionForSemanticIds({targetId}));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"unlink"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(qvariant_cast<QJsonObject>(responses.last().at(2))
                    .value(QStringLiteral("drawing_links"))
                    .toArray()
                    .isEmpty());
        const QJsonObject beforeAppearanceScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                                      .value(QStringLiteral("drawing_scene"))
                                                      .toObject();
        QVERIFY(workspace->replaceSelectionForSemanticIds({targetId, boundaryId}));
        supplyPlotWidth = true;
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"chprop"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject plotScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                          .value(QStringLiteral("drawing_scene"))
                                          .toObject();
        bool plotted = false;
        bool boundaryPlotted = false;
        for (const auto& value : plotScene.value(QStringLiteral("items")).toArray()) {
            const QJsonObject item = value.toObject();
            if (item.value(QStringLiteral("owner_id")).toString() == targetId) {
                plotted = item.value(QStringLiteral("plot_lineweight")).toDouble() == 0.35;
            }
            if (item.value(QStringLiteral("owner_id")).toString() == boundaryId) {
                boundaryPlotted = item.value(QStringLiteral("plot_lineweight")).toDouble() == 0.35;
            }
            bool foundOriginal = false;
            for (const auto& originalValue :
                 beforeAppearanceScene.value(QStringLiteral("items")).toArray()) {
                const auto original = originalValue.toObject();
                if (original.value(QStringLiteral("owner_id")) ==
                    item.value(QStringLiteral("owner_id"))) {
                    foundOriginal = true;
                    QCOMPARE(item.value(QStringLiteral("points")),
                             original.value(QStringLiteral("points")));
                    QCOMPARE(item.value(QStringLiteral("kind")),
                             original.value(QStringLiteral("kind")));
                    if (item.value(QStringLiteral("owner_id")).toString() != targetId &&
                        item.value(QStringLiteral("owner_id")).toString() != boundaryId) {
                        QCOMPARE(item, original);
                    }
                    break;
                }
            }
            QVERIFY(foundOriginal);
        }
        QVERIFY(plotted);
        QVERIFY(boundaryPlotted);
        for (const auto& command : {QStringLiteral("undo"), QStringLiteral("redo")}) {
            before = window.semanticRevision();
            QVERIFY(workspace->executeCommandText(command));
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                         .value(QStringLiteral("drawing_scene"))
                         .toObject(),
                     command == QStringLiteral("undo") ? beforeAppearanceScene : plotScene);
        }
        auto* plotPreview = window.commandAction(QStringView{u"view.plot-lineweights"});
        QVERIFY(plotPreview != nullptr);
        plotPreview->setChecked(true);
        QVERIFY(plotPreview->isChecked());
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        const qsizetype beforePlotReopen = responses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(responses.size() > beforePlotReopen || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 plotScene);
        before = window.semanticRevision();
        for (const QString& input : {QStringLiteral("draw.ellipse"),
                                     QStringLiteral("60,80"),
                                     QStringLiteral("140,120"),
                                     QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        workspace->setGridSnapEnabled(false);
        workspace->setSegmentSnapKind(aimora::studio::commands::SnapKind::Nearest);
        QVERIFY(workspace->executeCommandText(QStringView{u"l"}));
        QVERIFY(workspace->executeCommandText(QStringView{u"160,160"}));
        auto* surface = workspace->interactionSurface();
        const QPoint ellipsePixel =
            workspace->precisionViewport().pixelPoint({133, 115}, surface->size()).toPoint();
        before = window.semanticRevision();
        QTest::mouseMove(surface, ellipsePixel);
        QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, ellipsePixel);
        static_cast<void>(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject snapped = qvariant_cast<QJsonObject>(responses.last().at(2));
        const QString snappedId =
            snapped.value(QStringLiteral("changed_owner_ids")).toArray().first().toString();
        QVERIFY(!snappedId.isEmpty());
        bool analyticalEndpoint = false;
        for (const auto& value : snapped.value(QStringLiteral("drawing_scene"))
                                     .toObject()
                                     .value(QStringLiteral("items"))
                                     .toArray()) {
            const QJsonObject item = value.toObject();
            if (item.value(QStringLiteral("owner_id")).toString() != snappedId) {
                continue;
            }
            const QJsonArray end = item.value(QStringLiteral("points")).toArray().last().toArray();
            const qreal x = (end[0].toDouble() - 100.0) / 40.0;
            const qreal y = (end[1].toDouble() - 100.0) / 20.0;
            analyticalEndpoint = std::abs(x * x + y * y - 1.0) < 1e-10;
        }
        QVERIFY(analyticalEndpoint);
        auto* extensionAction = window.commandAction(QStringView{u"view.segment-snap-extension"});
        QVERIFY(extensionAction != nullptr);
        QVERIFY(extensionAction->isEnabled());
        extensionAction->trigger();
        QCOMPARE(workspace->segmentSnapKind(), aimora::studio::commands::SnapKind::Extension);
        QVERIFY(workspace->executeCommandText(QStringView{u"l"}));
        QVERIFY(workspace->executeCommandText(QStringView{u"30,30"}));
        const QPoint extensionPixel =
            workspace->precisionViewport().pixelPoint({15, 23}, surface->size()).toPoint();
        before = window.semanticRevision();
        QTest::mouseMove(surface, extensionPixel);
        QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, extensionPixel);
        static_cast<void>(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject extensionResponse = qvariant_cast<QJsonObject>(responses.last().at(2));
        const QString extensionId = extensionResponse.value(QStringLiteral("changed_owner_ids"))
                                        .toArray()
                                        .first()
                                        .toString();
        QVERIFY(!extensionId.isEmpty());
        bool extendedSnap = false;
        for (const auto& value : extensionResponse.value(QStringLiteral("drawing_scene"))
                                     .toObject()
                                     .value(QStringLiteral("items"))
                                     .toArray()) {
            const QJsonObject item = value.toObject();
            if (item.value(QStringLiteral("owner_id")).toString() != extensionId) {
                continue;
            }
            const QJsonArray end = item.value(QStringLiteral("points")).toArray().last().toArray();
            extendedSnap = std::abs(end[0].toDouble() - 15.0) < 1e-8 && end[1].toDouble() > 20.0 &&
                           end[1].toDouble() < 30.0;
        }
        QVERIFY(extendedSnap);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const qsizetype beforeExtensionReopen = responses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(responses.size() > beforeExtensionReopen || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 extensionResponse.value(QStringLiteral("drawing_scene")).toObject());
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
    }

    void nativeGroupRenameRoundTrip() {
        QCOMPARE(QApplication::platformName(), QStringLiteral("offscreen"));
        const auto configured = aimora::studio::shell::localDrawingServiceConfiguration(
            qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
            qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(configured.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto configuration = *configured;
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("groups.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        window.bindProjectService(service.client());
        QStringList errors;
        QStringList names{QStringLiteral("Panel"),
                          QStringLiteral("Panel"),
                          QStringLiteral("Panel Review"),
                          QStringLiteral("Panel Review"),
                          QStringLiteral("Panel members"),
                          QStringLiteral("Panel members"),
                          QStringLiteral("Review members"),
                          QStringLiteral("Review members")};
        QTimer observer;
        connect(&observer, &QTimer::timeout, &window, [&]() {
            if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                errors.append(dialog->text());
                dialog->reject();
                service.stop();
            } else if (auto* input =
                           qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                if (names.isEmpty()) {
                    errors.append(QStringLiteral("Unexpected group input dialog"));
                    input->reject();
                    return;
                }
                input->setTextValue(names.takeFirst());
                input->accept();
            }
        });
        observer.start(10);
        QSignalSpy responses{service.client(), &ServiceClient::responseReceived};
        const QString path = QDir{root.path()}.filePath(QStringLiteral("groups.aimora.yaml"));
        QVERIFY(window.createDrawingProject(path, QStringLiteral("Drawing groups")));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        auto* workspace = window.drawingWorkspace();
        QString before = window.semanticRevision();
        for (const QString& input :
             {QStringLiteral("l"), QStringLiteral("0,0"), QStringLiteral("10,0"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(workspace->executeCommandText(QStringView{u"selectall"}));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"group"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject grouped = qvariant_cast<QJsonObject>(responses.last().at(2));
        const QJsonObject originalGroup =
            grouped.value(QStringLiteral("drawing_groups")).toArray().first().toObject();
        QCOMPARE(originalGroup.value(QStringLiteral("name")).toString(), QStringLiteral("Panel"));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"grename"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject renamed = qvariant_cast<QJsonObject>(responses.last().at(2));
        const QJsonObject renamedGroup =
            renamed.value(QStringLiteral("drawing_groups")).toArray().first().toObject();
        QCOMPARE(renamedGroup.value(QStringLiteral("id")),
                 originalGroup.value(QStringLiteral("id")));
        QCOMPARE(renamedGroup.value(QStringLiteral("member_ids")),
                 originalGroup.value(QStringLiteral("member_ids")));
        QCOMPARE(renamedGroup.value(QStringLiteral("name")).toString(),
                 QStringLiteral("Panel Review"));
        QCOMPARE(renamed.value(QStringLiteral("drawing_scene")),
                 grouped.value(QStringLiteral("drawing_scene")));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_groups")),
                 grouped.value(QStringLiteral("drawing_groups")));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_groups")),
                 renamed.value(QStringLiteral("drawing_groups")));
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        const qsizetype beforeReopen = responses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(responses.size() > beforeReopen || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_groups")),
                 renamed.value(QStringLiteral("drawing_groups")));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"ungroup"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(qvariant_cast<QJsonObject>(responses.last().at(2))
                    .value(QStringLiteral("drawing_groups"))
                    .toArray()
                    .isEmpty());
        QVERIFY(workspace->executeCommandText(QStringView{u"selectall"}));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"ssave"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject savedSet = qvariant_cast<QJsonObject>(responses.last().at(2))
                                         .value(QStringLiteral("drawing_selection_sets"))
                                         .toArray()
                                         .first()
                                         .toObject();
        QCOMPARE(savedSet.value(QStringLiteral("name")).toString(),
                 QStringLiteral("Panel members"));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"srename"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject renamedSet = qvariant_cast<QJsonObject>(responses.last().at(2))
                                           .value(QStringLiteral("drawing_selection_sets"))
                                           .toArray()
                                           .first()
                                           .toObject();
        QCOMPARE(renamedSet.value(QStringLiteral("name")).toString(),
                 QStringLiteral("Review members"));
        QCOMPARE(renamedSet.value(QStringLiteral("id")), savedSet.value(QStringLiteral("id")));
        QCOMPARE(renamedSet.value(QStringLiteral("member_ids")),
                 savedSet.value(QStringLiteral("member_ids")));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_selection_sets"))
                     .toArray()
                     .first()
                     .toObject(),
                 savedSet);
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_selection_sets"))
                     .toArray()
                     .first()
                     .toObject(),
                 renamedSet);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        const qsizetype beforeSetReopen = responses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(responses.size() > beforeSetReopen || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_selection_sets"))
                     .toArray()
                     .first()
                     .toObject(),
                 renamedSet);
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"sdel"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(qvariant_cast<QJsonObject>(responses.last().at(2))
                    .value(QStringLiteral("drawing_selection_sets"))
                    .toArray()
                    .isEmpty());
        QVERIFY(names.isEmpty());
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
    }

    void nativeSharedBlockMembershipRoundTrip() {
        QCOMPARE(QApplication::platformName(), QStringLiteral("offscreen"));
        const auto configured = aimora::studio::shell::localDrawingServiceConfiguration(
            qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
            qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(configured.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto configuration = *configured;
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("membership.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        window.bindProjectService(service.client());
        QStringList errors;
        int choices = 0;
        QTimer observer;
        connect(&observer, &QTimer::timeout, &window, [&]() {
            if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                errors.append(dialog->text());
                dialog->reject();
                service.stop();
            } else if (auto* input =
                           qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                ++choices;
                input->setTextValue(QStringLiteral("Shared"));
                input->accept();
            }
        });
        observer.start(10);
        QSignalSpy responses{service.client(), &ServiceClient::responseReceived};
        const QString path = QDir{root.path()}.filePath(QStringLiteral("membership.aimora.yaml"));
        QVERIFY(window.createDrawingProject(path, QStringLiteral("Shared membership")));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        auto* workspace = window.drawingWorkspace();
        QVERIFY(window.commandAction(QStringView{u"block.add"})->isEnabled());
        const QList<QStringList> commands{
            {QStringLiteral("l"), QStringLiteral("10,10"), QStringLiteral("11,10"), QString{}},
            {QStringLiteral("b"), QStringLiteral("10,10"), QString{}},
            {QStringLiteral("bx"), QString{}},
        };
        for (const auto& inputs : commands) {
            QVERIFY(workspace->executeCommandText(QStringView{u"selectall"}));
            const QString before = window.semanticRevision();
            for (const QString& input : inputs) {
                QVERIFY(workspace->executeCommandText(input));
            }
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        }
        const auto independentScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                          .value(QStringLiteral("drawing_scene"))
                                          .toObject();
        QVERIFY(workspace->executeCommandText(QStringView{u"selectall"}));
        QString before = window.semanticRevision();
        for (const QString& input : {QStringLiteral("badd"), QStringLiteral("20,20"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(qvariant_cast<QJsonObject>(responses.last().at(2))
                    .value(QStringLiteral("drawing_scene"))
                    .toObject()
                    .value(QStringLiteral("items"))
                    .toArray()
                    .isEmpty());
        for (const QString& command : {QStringLiteral("undo"), QStringLiteral("redo")}) {
            before = window.semanticRevision();
            QVERIFY(workspace->executeCommandText(command));
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY(errors.isEmpty());
            if (command == QStringLiteral("undo")) {
                QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                             .value(QStringLiteral("drawing_scene"))
                             .toObject(),
                         independentScene);
            }
        }
        before = window.semanticRevision();
        for (const QString& input : {QStringLiteral("i"), QStringLiteral("100,200"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const auto insertedScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                       .value(QStringLiteral("drawing_scene"))
                                       .toObject();
        const auto items = insertedScene.value(QStringLiteral("items")).toArray();
        QCOMPARE(items.size(), 2);
        QCOMPARE(items.first().toObject().value(QStringLiteral("owner_id")),
                 items.last().toObject().value(QStringLiteral("owner_id")));
        QJsonArray paths;
        for (const auto& item : items) {
            paths.append(item.toObject().value(QStringLiteral("points")));
        }
        QVERIFY(paths.contains(QJsonArray{QJsonArray{100, 200}, QJsonArray{101, 200}}));
        QVERIFY(paths.contains(QJsonArray{QJsonArray{90, 190}, QJsonArray{91, 190}}));
        QCOMPARE(choices, 3);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        window.bindProjectService(service.client());
        QSignalSpy reopened{service.client(), &ServiceClient::responseReceived};
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(!reopened.isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 insertedScene);
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
    }

    void nativeAnnotatedBlocksRoundTrip() {
        QCOMPARE(QApplication::platformName(), QStringLiteral("offscreen"));
        const auto configured = aimora::studio::shell::localDrawingServiceConfiguration(
            qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
            qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(configured.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto configuration = *configured;
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("annotation.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        window.bindProjectService(service.client());
        QStringList errors;
        QStringList textInputs{QStringLiteral("Block annotation"),
                               QStringLiteral("Annotated"),
                               QStringLiteral("Updated through panel")};
        bool enterInvalidLink = false;
        bool invalidLinkRejected = false;
        QString linkTarget = QStringLiteral("https://example.org/blocks/visible");
        bool createMemberLayer = false;
        bool assignMemberLayer = false;
        bool editMemberTypography = false;
        QTimer observer;
        connect(&observer, &QTimer::timeout, &window, [&]() {
            if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                dialog != nullptr && dialog->objectName() == QStringLiteral("drawingLayerDialog")) {
                if (createMemberLayer) {
                    auto* name = dialog->findChild<QLineEdit*>(QStringLiteral("layerName"));
                    if (name != nullptr) {
                        name->setText(QStringLiteral("Block member layer"));
                        createMemberLayer = false;
                        dialog->accept();
                    }
                    return;
                }
                if (assignMemberLayer) {
                    auto* choice = dialog->findChild<QComboBox*>(QStringLiteral("layerChoice"));
                    if (choice != nullptr) {
                        choice->setCurrentIndex(
                            choice->findText(QStringLiteral("Block member layer")));
                        assignMemberLayer = false;
                        dialog->accept();
                    }
                    return;
                }
            }
            if (editMemberTypography) {
                if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                    dialog != nullptr &&
                    dialog->objectName() == QStringLiteral("drawingAppearanceDialog")) {
                    auto* size = dialog->findChild<QLineEdit*>(QStringLiteral("fontPointSize"));
                    auto* weight = dialog->findChild<QComboBox*>(QStringLiteral("fontWeight"));
                    if (size != nullptr && weight != nullptr) {
                        size->setText(QStringLiteral("14"));
                        weight->setCurrentIndex(2);
                        editMemberTypography = false;
                        dialog->accept();
                    }
                    return;
                }
            }
            if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                errors.append(dialog->text());
                dialog->reject();
                service.stop();
            } else if (auto* input =
                           qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                if (input->windowTitle() == QStringLiteral("External Drawing Link")) {
                    if (enterInvalidLink) {
                        input->setTextValue(QStringLiteral("http://invalid.example"));
                        enterInvalidLink = false;
                        input->accept();
                        return;
                    }
                    invalidLinkRejected =
                        input->textValue() == QStringLiteral("http://invalid.example");
                    input->setTextValue(linkTarget);
                    input->accept();
                    return;
                }
                if (textInputs.isEmpty()) {
                    errors.append(QStringLiteral("Unexpected annotation input dialog"));
                    input->reject();
                } else {
                    input->setTextValue(textInputs.takeFirst());
                    input->accept();
                }
            }
        });
        observer.start(10);
        QSignalSpy responses{service.client(), &ServiceClient::responseReceived};
        const QString path = QDir{root.path()}.filePath(QStringLiteral("annotated.aimora.yaml"));
        QVERIFY(window.createDrawingProject(path, QStringLiteral("Annotated blocks")));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        auto* workspace = window.drawingWorkspace();
        QString before = window.semanticRevision();
        for (const QString& input : {QStringLiteral("t"), QStringLiteral("1,2"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QVERIFY(workspace->executeCommandText(QStringView{u"selectall"}));
        before = window.semanticRevision();
        for (const QString& input : {QStringLiteral("b"), QStringLiteral("0,0"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject blocked = qvariant_cast<QJsonObject>(responses.last().at(2));
        const QJsonObject originalItem = blocked.value(QStringLiteral("drawing_scene"))
                                             .toObject()
                                             .value(QStringLiteral("items"))
                                             .toArray()
                                             .first()
                                             .toObject();
        QCOMPARE(originalItem.value(QStringLiteral("kind")).toString(), QStringLiteral("text"));
        QCOMPARE(originalItem.value(QStringLiteral("text")).toString(),
                 QStringLiteral("Block annotation"));
        QVERIFY(workspace->executeCommandText(QStringView{u"selectall"}));
        before = window.semanticRevision();
        for (const QString& input :
             {QStringLiteral("m"), QStringLiteral("0,0"), QStringLiteral("10,20"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        const QJsonObject movedScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                           .value(QStringLiteral("drawing_scene"))
                                           .toObject();
        const QJsonObject moved =
            movedScene.value(QStringLiteral("items")).toArray().first().toObject();
        QCOMPARE(moved.value(QStringLiteral("points")).toArray().size(), 1);
        QCOMPARE(moved.value(QStringLiteral("points")).toArray().first().toArray(),
                 (QJsonArray{11, 22}));
        QCOMPARE(moved.value(QStringLiteral("text")), originalItem.value(QStringLiteral("text")));
        QCOMPARE(moved.value(QStringLiteral("owner_id")),
                 originalItem.value(QStringLiteral("owner_id")));
        auto* blockContents =
            window.findChild<QTreeWidget*>(QStringLiteral("aimora.block-contents"));
        auto* editMemberText =
            window.findChild<QAction*>(QStringLiteral("block-contents.edit-text"));
        QVERIFY(blockContents != nullptr);
        QVERIFY(editMemberText != nullptr);
        QCOMPARE(blockContents->topLevelItemCount(), 1);
        QCOMPARE(blockContents->topLevelItem(0)->childCount(), 1);
        blockContents->setCurrentItem(blockContents->topLevelItem(0)->child(0));
        QVERIFY(editMemberText->isEnabled());
        before = window.semanticRevision();
        editMemberText->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject editedScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                            .value(QStringLiteral("drawing_scene"))
                                            .toObject();
        const QJsonObject edited =
            editedScene.value(QStringLiteral("items")).toArray().first().toObject();
        QCOMPARE(edited.value(QStringLiteral("text")).toString(),
                 QStringLiteral("Updated through panel"));
        QCOMPARE(edited.value(QStringLiteral("points")), moved.value(QStringLiteral("points")));
        QCOMPARE(edited.value(QStringLiteral("owner_id")), moved.value(QStringLiteral("owner_id")));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 movedScene);
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 editedScene);
        QVERIFY(textInputs.isEmpty());
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        window.bindProjectService(service.client());
        QSignalSpy reopened{service.client(), &ServiceClient::responseReceived};
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(!reopened.isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 editedScene);
        auto* editMemberLink =
            window.findChild<QAction*>(QStringLiteral("block-contents.edit-link"));
        auto* removeMemberLink =
            window.findChild<QAction*>(QStringLiteral("block-contents.remove-link"));
        QVERIFY(editMemberLink != nullptr);
        QVERIFY(removeMemberLink != nullptr);
        blockContents->setCurrentItem(blockContents->topLevelItem(0)->child(0));
        QVERIFY(editMemberLink->isEnabled());
        before = window.semanticRevision();
        editMemberLink->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonArray visibleMemberLinks = qvariant_cast<QJsonObject>(reopened.last().at(2))
                                                  .value(QStringLiteral("drawing_links"))
                                                  .toArray();
        QCOMPARE(visibleMemberLinks.size(), 1);
        QCOMPARE(visibleMemberLinks.first().toObject().value(QStringLiteral("target")).toString(),
                 linkTarget);
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(qvariant_cast<QJsonObject>(reopened.last().at(2))
                    .value(QStringLiteral("drawing_links"))
                    .toArray()
                    .isEmpty());
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_links"))
                     .toArray(),
                 visibleMemberLinks);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        const qsizetype beforeVisibleLinkReopen = reopened.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(reopened.size() > beforeVisibleLinkReopen || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_links"))
                     .toArray(),
                 visibleMemberLinks);
        QVERIFY(workspace->executeCommandText(QStringView{u"selectall"}));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"erase"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject unusedBlock = qvariant_cast<QJsonObject>(reopened.last().at(2));
        QVERIFY(unusedBlock.value(QStringLiteral("drawing_scene"))
                    .toObject()
                    .value(QStringLiteral("items"))
                    .toArray()
                    .isEmpty());
        QCOMPARE(unusedBlock.value(QStringLiteral("drawing_blocks")).toArray().size(), 1);
        blockContents->setCurrentItem(blockContents->topLevelItem(0)->child(0));
        textInputs.append(QStringLiteral("Edited without an insert"));
        before = window.semanticRevision();
        editMemberText->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject editedUnused = qvariant_cast<QJsonObject>(reopened.last().at(2));
        QCOMPARE(editedUnused.value(QStringLiteral("drawing_blocks"))
                     .toArray()
                     .first()
                     .toObject()
                     .value(QStringLiteral("member_details"))
                     .toArray()
                     .first()
                     .toObject()
                     .value(QStringLiteral("text"))
                     .toString(),
                 QStringLiteral("Edited without an insert"));
        QVERIFY(editedUnused.value(QStringLiteral("drawing_scene"))
                    .toObject()
                    .value(QStringLiteral("items"))
                    .toArray()
                    .isEmpty());
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_blocks"))
                     .toArray(),
                 unusedBlock.value(QStringLiteral("drawing_blocks")).toArray());
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_blocks"))
                     .toArray(),
                 editedUnused.value(QStringLiteral("drawing_blocks")).toArray());
        createMemberLayer = true;
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"layernew"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonArray layers = qvariant_cast<QJsonObject>(reopened.last().at(2))
                                      .value(QStringLiteral("drawing_layers"))
                                      .toArray();
        QString memberLayerId;
        for (const auto& value : layers) {
            if (value.toObject().value(QStringLiteral("name")) ==
                QStringLiteral("Block member layer")) {
                memberLayerId = value.toObject().value(QStringLiteral("id")).toString();
            }
        }
        QVERIFY(!memberLayerId.isEmpty());
        auto* assignLayer =
            window.findChild<QAction*>(QStringLiteral("block-contents.assign-layer"));
        QVERIFY(assignLayer != nullptr);
        blockContents->setCurrentItem(blockContents->topLevelItem(0)->child(0));
        QVERIFY(assignLayer->isEnabled());
        assignMemberLayer = true;
        before = window.semanticRevision();
        assignLayer->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonArray assignedBlocks = qvariant_cast<QJsonObject>(reopened.last().at(2))
                                              .value(QStringLiteral("drawing_blocks"))
                                              .toArray();
        QCOMPARE(assignedBlocks.first()
                     .toObject()
                     .value(QStringLiteral("member_details"))
                     .toArray()
                     .first()
                     .toObject()
                     .value(QStringLiteral("layer_id"))
                     .toString(),
                 memberLayerId);
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_blocks"))
                     .toArray(),
                 assignedBlocks);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        const qsizetype beforeLayerReopen = reopened.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(reopened.size() > beforeLayerReopen || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_blocks"))
                     .toArray(),
                 assignedBlocks);
        blockContents->setCurrentItem(blockContents->topLevelItem(0)->child(0));
        QVERIFY(editMemberLink->isEnabled());
        linkTarget = QStringLiteral("https://example.org/blocks/member");
        enterInvalidLink = true;
        before = window.semanticRevision();
        editMemberLink->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(invalidLinkRejected);
        const QJsonArray memberLinks = qvariant_cast<QJsonObject>(reopened.last().at(2))
                                           .value(QStringLiteral("drawing_links"))
                                           .toArray();
        QCOMPARE(memberLinks.size(), 1);
        QCOMPARE(memberLinks.first().toObject().value(QStringLiteral("target")).toString(),
                 QStringLiteral("https://example.org/blocks/member"));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_links"))
                     .toArray(),
                 visibleMemberLinks);
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_links"))
                     .toArray(),
                 memberLinks);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        const qsizetype beforeLinkReopen = reopened.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(reopened.size() > beforeLinkReopen || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_links"))
                     .toArray(),
                 memberLinks);
        blockContents->setCurrentItem(blockContents->topLevelItem(0)->child(0));
        QVERIFY(removeMemberLink->isEnabled());
        before = window.semanticRevision();
        removeMemberLink->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(qvariant_cast<QJsonObject>(reopened.last().at(2))
                    .value(QStringLiteral("drawing_links"))
                    .toArray()
                    .isEmpty());
        auto* moveMember = window.findChild<QAction*>(QStringLiteral("block-contents.move"));
        QVERIFY(moveMember != nullptr);
        const QJsonObject beforeMemberMoveScene = qvariant_cast<QJsonObject>(reopened.last().at(2))
                                                      .value(QStringLiteral("drawing_scene"))
                                                      .toObject();
        blockContents->setCurrentItem(blockContents->topLevelItem(0)->child(0));
        QVERIFY(moveMember->isEnabled());
        const QString movedMemberId = blockContents->currentItem()->text(4);
        before = window.semanticRevision();
        const qsizetype beforeMoveResponse = reopened.size();
        moveMember->trigger();
        QVERIFY(workspace->executeCommandText(QStringView{u"0,0"}));
        QVERIFY(workspace->executeCommandText(QStringView{u"3,4"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(reopened.size() > beforeMoveResponse || !errors.isEmpty(), 30000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY2(reopened.last().at(1).toBool(), qPrintable(reopened.last().at(4).toString()));
        QVERIFY(window.semanticRevision() != before);
        const QJsonObject movedMemberScene = qvariant_cast<QJsonObject>(reopened.last().at(2))
                                                 .value(QStringLiteral("drawing_scene"))
                                                 .toObject();
        QCOMPARE(movedMemberScene, beforeMemberMoveScene);
        QVERIFY(qvariant_cast<QJsonObject>(reopened.last().at(2))
                    .value(QStringLiteral("changed_owner_ids"))
                    .toArray()
                    .contains(movedMemberId));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 beforeMemberMoveScene);
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 movedMemberScene);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        const qsizetype beforeMoveReopen = reopened.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(reopened.size() > beforeMoveReopen || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 movedMemberScene);
        textInputs.append(QStringLiteral("Annotated"));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"i"}));
        QVERIFY(workspace->executeCommandText(QStringView{u"0,0"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(textInputs.isEmpty());
        auto* editMemberAppearance =
            window.findChild<QAction*>(QStringLiteral("block-contents.edit-appearance"));
        QVERIFY(editMemberAppearance != nullptr);
        blockContents->setCurrentItem(blockContents->topLevelItem(0)->child(0));
        QVERIFY(editMemberAppearance->isEnabled());
        editMemberTypography = true;
        before = window.semanticRevision();
        editMemberAppearance->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(!editMemberTypography);
        const QJsonObject styledMemberScene = qvariant_cast<QJsonObject>(reopened.last().at(2))
                                                  .value(QStringLiteral("drawing_scene"))
                                                  .toObject();
        const QJsonObject styledMember =
            styledMemberScene.value(QStringLiteral("items")).toArray().first().toObject();
        QCOMPARE(styledMember.value(QStringLiteral("font_point_size")).toDouble(), 14.0);
        QCOMPARE(styledMember.value(QStringLiteral("font_bold")).toBool(), true);
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject()
                     .value(QStringLiteral("items"))
                     .toArray()
                     .first()
                     .toObject()
                     .value(QStringLiteral("font_point_size"))
                     .isUndefined(),
                 true);
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 styledMemberScene);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        const qsizetype beforeTypographyReopen = reopened.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(reopened.size() > beforeTypographyReopen || !errors.isEmpty(),
                                 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 styledMemberScene);
        auto* scaleTextMember = window.findChild<QAction*>(QStringLiteral("block-contents.scale"));
        QVERIFY(scaleTextMember != nullptr);
        blockContents->setCurrentItem(blockContents->topLevelItem(0)->child(0));
        QVERIFY(scaleTextMember->isEnabled());
        before = window.semanticRevision();
        scaleTextMember->trigger();
        QVERIFY(workspace->executeCommandText(QStringView{u"0,0"}));
        QVERIFY(workspace->executeCommandText(QStringView{u"2"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject scaledTextScene = qvariant_cast<QJsonObject>(reopened.last().at(2))
                                                .value(QStringLiteral("drawing_scene"))
                                                .toObject();
        const QJsonArray scaledTexts = scaledTextScene.value(QStringLiteral("items")).toArray();
        QVERIFY(!scaledTexts.isEmpty());
        for (const auto& value : scaledTexts) {
            const auto item = value.toObject();
            QCOMPARE(item.value(QStringLiteral("font_point_size")).toDouble(), 28.0);
            QCOMPARE(item.value(QStringLiteral("font_bold")).toBool(), true);
        }
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 styledMemberScene);
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 scaledTextScene);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        const qsizetype beforeScaleReopen = reopened.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(reopened.size() > beforeScaleReopen || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 scaledTextScene);
        auto* rotateTextMember =
            window.findChild<QAction*>(QStringLiteral("block-contents.rotate"));
        QVERIFY(rotateTextMember != nullptr);
        blockContents->setCurrentItem(blockContents->topLevelItem(0)->child(0));
        QVERIFY(rotateTextMember->isEnabled());
        before = window.semanticRevision();
        rotateTextMember->trigger();
        QVERIFY(workspace->executeCommandText(QStringView{u"0,0"}));
        QVERIFY(workspace->executeCommandText(QStringView{u"90"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject rotatedTextScene = qvariant_cast<QJsonObject>(reopened.last().at(2))
                                                 .value(QStringLiteral("drawing_scene"))
                                                 .toObject();
        QVERIFY(rotatedTextScene != scaledTextScene);
        for (const auto& value : rotatedTextScene.value(QStringLiteral("items")).toArray()) {
            const auto item = value.toObject();
            QCOMPARE(item.value(QStringLiteral("font_point_size")).toDouble(), 28.0);
            QCOMPARE(item.value(QStringLiteral("font_bold")).toBool(), true);
        }
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 scaledTextScene);
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 rotatedTextScene);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        const qsizetype beforeTextRotateReopen = reopened.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(reopened.size() > beforeTextRotateReopen || !errors.isEmpty(),
                                 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 rotatedTextScene);
        const QString scaledInstanceId = rotatedTextScene.value(QStringLiteral("items"))
                                             .toArray()
                                             .first()
                                             .toObject()
                                             .value(QStringLiteral("owner_id"))
                                             .toString();
        before = window.semanticRevision();
        QVERIFY(workspace->beginSemanticCommand(QStringLiteral("modify.scale"),
                                                QStringList{scaledInstanceId}));
        QVERIFY(workspace->executeCommandText(QStringView{u"0,0"}));
        QVERIFY(workspace->executeCommandText(QStringView{u"2"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject scaledInstanceScene = qvariant_cast<QJsonObject>(reopened.last().at(2))
                                                    .value(QStringLiteral("drawing_scene"))
                                                    .toObject();
        const auto instanceText =
            scaledInstanceScene.value(QStringLiteral("items")).toArray().first().toObject();
        QCOMPARE(instanceText.value(QStringLiteral("font_point_size")).toDouble(), 56.0);
        QCOMPARE(instanceText.value(QStringLiteral("font_bold")).toBool(), true);
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 rotatedTextScene);
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 scaledInstanceScene);
        before = window.semanticRevision();
        QVERIFY(workspace->beginSemanticCommand(QStringLiteral("block.explode"),
                                                QStringList{scaledInstanceId}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject explodedTypographyScene =
            qvariant_cast<QJsonObject>(reopened.last().at(2))
                .value(QStringLiteral("drawing_scene"))
                .toObject();
        QCOMPARE(explodedTypographyScene.value(QStringLiteral("items"))
                     .toArray()
                     .first()
                     .toObject()
                     .value(QStringLiteral("font_point_size"))
                     .toDouble(),
                 56.0);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        const qsizetype beforeInstanceTypographyReopen = reopened.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(
            reopened.size() > beforeInstanceTypographyReopen || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 explodedTypographyScene);
        QVERIFY(textInputs.isEmpty());
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
    }

    void nativeReadOnlyMeasurements() {
        const auto configured = aimora::studio::shell::localDrawingServiceConfiguration(
            qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
            qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(configured.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto configuration = *configured;
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("measurement.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        window.bindProjectService(service.client());
        QStringList measurements;
        QStringList errors;
        QTimer observer;
        connect(&observer, &QTimer::timeout, &window, [&]() {
            if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                if (dialog->windowTitle() == QStringLiteral("Drawing Measurement")) {
                    measurements.append(dialog->text());
                    dialog->accept();
                } else {
                    errors.append(dialog->text());
                    dialog->reject();
                    service.stop();
                }
            }
        });
        observer.start(10);
        QVERIFY(window.createDrawingProject(
            QDir{root.path()}.filePath(QStringLiteral("measurement.aimora.yaml")),
            QStringLiteral("Measurement")));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        const QString revision = window.semanticRevision();
        QVERIFY(window.commandAction(QStringView{u"measure.distance"})->isEnabled());
        QVERIFY(window.commandAction(QStringView{u"measure.area"})->isEnabled());
        for (const QString& input :
             {QStringLiteral("di"), QStringLiteral("0,0"), QStringLiteral("3,4"), QString{}}) {
            QVERIFY(window.drawingWorkspace()->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(measurements.size() == 1 || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QVERIFY(measurements[0].contains(QStringLiteral("5 (exact)")));
        QVERIFY(measurements[0].contains(QStringLiteral("Delta X: 3")));
        QCOMPARE(window.semanticRevision(), revision);
        QVERIFY(!window.isWindowModified());
        QVERIFY(!window.commandAction(QStringView{u"edit.undo"})->isEnabled());
        for (const QString& input : {QStringLiteral("area"),
                                     QStringLiteral("0,0"),
                                     QStringLiteral("3,0"),
                                     QStringLiteral("3,4"),
                                     QStringLiteral("0,4"),
                                     QString{}}) {
            QVERIFY(window.drawingWorkspace()->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(measurements.size() == 2 || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QVERIFY(measurements[1].contains(QStringLiteral("Area: 12")));
        QCOMPARE(window.semanticRevision(), revision);
        QVERIFY(!window.isWindowModified());
        QVERIFY(!window.commandAction(QStringView{u"edit.undo"})->isEnabled());
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
    }

    void nativeReusableGeometryBlocksRoundTrip() {
        const auto configured = aimora::studio::shell::localDrawingServiceConfiguration(
            qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
            qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(configured.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto configuration = *configured;
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("blocks.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        window.bindProjectService(service.client());
        QStringList errors;
        int blockDialogs = 0;
        QStringList blockDialogInputs;
        QTimer observer;
        connect(&observer, &QTimer::timeout, &window, [&]() {
            if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                errors.append(dialog->text());
                dialog->reject();
                service.stop();
            } else if (auto* input =
                           qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                ++blockDialogs;
                input->setTextValue(blockDialogInputs.isEmpty() ? QStringLiteral("Frame")
                                                                : blockDialogInputs.takeFirst());
                input->accept();
            }
        });
        observer.start(10);
        QSignalSpy responses{service.client(), &ServiceClient::responseReceived};
        const QString path = QDir{root.path()}.filePath(QStringLiteral("blocks.aimora.yaml"));
        QVERIFY(window.createDrawingProject(path, QStringLiteral("Reusable blocks")));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        for (const QString& id : {QStringLiteral("block.create"),
                                  QStringLiteral("block.insert"),
                                  QStringLiteral("block.explode")}) {
            QVERIFY(window.commandAction(QStringView{id})->isEnabled());
        }
        auto* workspace = window.drawingWorkspace();
        QString before = window.semanticRevision();
        for (const QString& input : {QStringLiteral("l"),
                                     QStringLiteral("0,0"),
                                     QStringLiteral("3,4"),
                                     QStringLiteral("6,0"),
                                     QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        const QJsonObject originalScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                              .value(QStringLiteral("drawing_scene"))
                                              .toObject();
        QCOMPARE(originalScene.value(QStringLiteral("items")).toArray().size(), 2);
        QVERIFY(workspace->executeCommandText(QStringView{u"selectall"}));
        before = window.semanticRevision();
        for (const QString& input : {QStringLiteral("b"), QStringLiteral("0,0"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject blocked = qvariant_cast<QJsonObject>(responses.last().at(2));
        const QJsonArray members = blocked.value(QStringLiteral("drawing_scene"))
                                       .toObject()
                                       .value(QStringLiteral("items"))
                                       .toArray();
        QCOMPARE(members.size(), 2);
        QCOMPARE(members[0].toObject().value(QStringLiteral("owner_id")),
                 members[1].toObject().value(QStringLiteral("owner_id")));
        QVERIFY(members[0].toObject().value(QStringLiteral("item_id")) !=
                members[1].toObject().value(QStringLiteral("item_id")));
        QCOMPARE(blocked.value(QStringLiteral("drawing_blocks")).toArray().size(), 1);
        before = window.semanticRevision();
        for (const QString& input : {QStringLiteral("i"), QStringLiteral("10,-5"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject insertedScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                              .value(QStringLiteral("drawing_scene"))
                                              .toObject();
        QCOMPARE(insertedScene.value(QStringLiteral("items")).toArray().size(), 4);
        before = window.semanticRevision();
        for (const QString& input : {QStringLiteral("bbase"), QStringLiteral("1,2"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 insertedScene);
        for (const QString& command : {QStringLiteral("r90"),
                                       QStringLiteral("sc"),
                                       QStringLiteral("mih"),
                                       QStringLiteral("miv")}) {
            QVERIFY(workspace->executeCommandText(QStringView{u"selectall"}));
            if (command == QStringLiteral("sc")) {
                blockDialogInputs = {QStringLiteral("2")};
            }
            before = window.semanticRevision();
            for (const QString& input : {command, QStringLiteral("0,0"), QString{}}) {
                QVERIFY(workspace->executeCommandText(input));
            }
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            QVERIFY(qvariant_cast<QJsonObject>(responses.last().at(2))
                        .value(QStringLiteral("drawing_scene"))
                        .toObject() != insertedScene);
            before = window.semanticRevision();
            window.commandAction(QStringView{u"edit.undo"})->trigger();
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(),
                                     120000);
            QVERIFY(errors.isEmpty());
            QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                         .value(QStringLiteral("drawing_scene"))
                         .toObject(),
                     insertedScene);
        }
        // Clipboard automation must never modify the user's desktop clipboard.
        QCOMPARE(QApplication::platformName(), QStringLiteral("offscreen"));
        struct RestoreBlockClipboard final {
            std::unique_ptr<QMimeData> saved{std::make_unique<QMimeData>()};
            RestoreBlockClipboard() {
                const QMimeData* original = QApplication::clipboard()->mimeData();
                if (original != nullptr) {
                    for (const QString& format : original->formats()) {
                        saved->setData(format, original->data(format));
                    }
                }
            }
            ~RestoreBlockClipboard() {
                QApplication::clipboard()->setMimeData(saved.release());
            }
        } restoreBlockClipboard;
        QVERIFY(workspace->executeCommandText(QStringView{u"selectall"}));
        before = window.semanticRevision();
        responses.clear();
        for (const QString& input :
             {QStringLiteral("copyclip"), QStringLiteral("0,0"), QString{}}) {
            QVERIFY(workspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(!responses.isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(window.semanticRevision(), before);
        const QByteArray blockPayload = QApplication::clipboard()->mimeData()->data(
            QStringLiteral("application/vnd.aimora.drafting+json"));
        const QJsonObject blockEnvelope = QJsonDocument::fromJson(blockPayload).object();
        QCOMPARE(blockEnvelope.value(QStringLiteral("version")).toInt(), 2);
        QCOMPARE(blockEnvelope.value(QStringLiteral("fragment"))
                     .toObject()
                     .value(QStringLiteral("blocks"))
                     .toArray()
                     .size(),
                 1);
        aimora::studio::shell::StudioMainWindow destination{themeController, settings};
        destination.bindProjectService(service.client());
        const QString destinationPath =
            QDir{root.path()}.filePath(QStringLiteral("transferred-blocks.aimora.yaml"));
        QVERIFY(destination.createDrawingProject(destinationPath,
                                                 QStringLiteral("Transferred blocks")));
        QTRY_VERIFY_WITH_TIMEOUT(!destination.semanticRevision().isEmpty() || !errors.isEmpty(),
                                 120000);
        QVERIFY(errors.isEmpty());
        const QString blankDestination = destination.semanticRevision();
        for (const QString& input :
             {QStringLiteral("pasteclip"), QStringLiteral("20,10"), QString{}}) {
            QVERIFY(destination.drawingWorkspace()->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(
            destination.semanticRevision() != blankDestination || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject transfer = qvariant_cast<QJsonObject>(responses.last().at(2));
        const QJsonObject transferredScene =
            transfer.value(QStringLiteral("drawing_scene")).toObject();
        const QJsonArray transferredItems =
            transferredScene.value(QStringLiteral("items")).toArray();
        QCOMPARE(transferredItems.size(), 4);
        QCOMPARE(transfer.value(QStringLiteral("drawing_blocks")).toArray().size(), 1);
        QSet<QString> transferredOwners;
        for (const auto& value : transferredItems) {
            transferredOwners.insert(value.toObject().value(QStringLiteral("owner_id")).toString());
            QVERIFY(value.toObject()
                        .value(QStringLiteral("points"))
                        .toArray()
                        .first()
                        .toArray()
                        .first()
                        .toDouble() >= 20.0);
        }
        QCOMPARE(transferredOwners.size(), 2);
        const QString pastedRevision = destination.semanticRevision();
        destination.commandAction(QStringView{u"edit.undo"})->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(
            destination.semanticRevision() != pastedRevision || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QVERIFY(qvariant_cast<QJsonObject>(responses.last().at(2))
                    .value(QStringLiteral("drawing_scene"))
                    .toObject()
                    .value(QStringLiteral("items"))
                    .toArray()
                    .isEmpty());
        const QString undoneDestination = destination.semanticRevision();
        destination.commandAction(QStringView{u"edit.redo"})->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(
            destination.semanticRevision() != undoneDestination || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 transferredScene);
        QVERIFY(destination.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!destination.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QVERIFY(workspace->executeCommandText(QStringView{u"selectall"}));
        before = window.semanticRevision();
        QVERIFY(workspace->executeCommandText(QStringView{u"bx"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject explodedScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                              .value(QStringLiteral("drawing_scene"))
                                              .toObject();
        QCOMPARE(explodedScene.value(QStringLiteral("items")).toArray().size(), 4);
        before = window.semanticRevision();
        window.commandAction(QStringView{u"edit.undo"})->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 insertedScene);
        before = window.semanticRevision();
        window.commandAction(QStringView{u"edit.redo"})->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 explodedScene);
        before = window.semanticRevision();
        blockDialogInputs = {QStringLiteral("Frame"), QStringLiteral("Renamed")};
        QVERIFY(workspace->executeCommandText(QStringView{u"brename"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_blocks"))
                     .toArray()
                     .first()
                     .toObject()
                     .value(QStringLiteral("name"))
                     .toString(),
                 QStringLiteral("Renamed"));
        before = window.semanticRevision();
        blockDialogInputs = {QStringLiteral("Renamed")};
        QVERIFY(workspace->executeCommandText(QStringView{u"bpurge"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QVERIFY(qvariant_cast<QJsonObject>(responses.last().at(2))
                    .value(QStringLiteral("drawing_blocks"))
                    .toArray()
                    .isEmpty());
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 explodedScene);
        before = window.semanticRevision();
        window.commandAction(QStringView{u"edit.undo"})->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_blocks"))
                     .toArray()
                     .first()
                     .toObject()
                     .value(QStringLiteral("name"))
                     .toString(),
                 QStringLiteral("Renamed"));
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QCOMPARE(blockDialogs, 7);
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        window.bindProjectService(service.client());
        QSignalSpy reopened{service.client(), &ServiceClient::responseReceived};
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(!reopened.isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 explodedScene);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_blocks"))
                     .toArray()
                     .size(),
                 1);
        destination.bindProjectService(service.client());
        reopened.clear();
        QVERIFY(destination.openDrawingProject(destinationPath));
        QTRY_VERIFY_WITH_TIMEOUT(!reopened.isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY(errors.isEmpty());
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 transferredScene);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_blocks"))
                     .toArray()
                     .size(),
                 1);
        auto* destinationBlocks =
            destination.findChild<QTreeWidget*>(QStringLiteral("aimora.block-contents"));
        auto* rotateMember =
            destination.findChild<QAction*>(QStringLiteral("block-contents.rotate"));
        auto* scaleMember = destination.findChild<QAction*>(QStringLiteral("block-contents.scale"));
        QVERIFY(destinationBlocks != nullptr);
        QVERIFY(rotateMember != nullptr);
        QVERIFY(scaleMember != nullptr);
        QCOMPARE(destinationBlocks->topLevelItemCount(), 1);
        destinationBlocks->setCurrentItem(destinationBlocks->topLevelItem(0)->child(0));
        QVERIFY(rotateMember->isEnabled());
        QVERIFY(scaleMember->isEnabled());
        QString destinationBefore = destination.semanticRevision();
        rotateMember->trigger();
        QVERIFY(destination.drawingWorkspace()->executeCommandText(QStringView{u"0,0"}));
        QVERIFY(destination.drawingWorkspace()->executeCommandText(QStringView{u"90"}));
        QTRY_VERIFY_WITH_TIMEOUT(
            destination.semanticRevision() != destinationBefore || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject rotatedSharedScene = qvariant_cast<QJsonObject>(reopened.last().at(2))
                                                   .value(QStringLiteral("drawing_scene"))
                                                   .toObject();
        QVERIFY(rotatedSharedScene != transferredScene);
        destinationBlocks->setCurrentItem(destinationBlocks->topLevelItem(0)->child(0));
        destinationBefore = destination.semanticRevision();
        scaleMember->trigger();
        QVERIFY(destination.drawingWorkspace()->executeCommandText(QStringView{u"0,0"}));
        QVERIFY(destination.drawingWorkspace()->executeCommandText(QStringView{u"2"}));
        QTRY_VERIFY_WITH_TIMEOUT(
            destination.semanticRevision() != destinationBefore || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject scaledSharedScene = qvariant_cast<QJsonObject>(reopened.last().at(2))
                                                  .value(QStringLiteral("drawing_scene"))
                                                  .toObject();
        QVERIFY(scaledSharedScene != rotatedSharedScene);
        destinationBefore = destination.semanticRevision();
        QVERIFY(destination.drawingWorkspace()->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(
            destination.semanticRevision() != destinationBefore || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 rotatedSharedScene);
        destinationBefore = destination.semanticRevision();
        QVERIFY(destination.drawingWorkspace()->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(
            destination.semanticRevision() != destinationBefore || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 scaledSharedScene);
        QVERIFY(destination.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!destination.isWindowModified() || !errors.isEmpty(), 120000);
        const qsizetype beforeSharedReopen = reopened.size();
        QVERIFY(destination.openDrawingProject(destinationPath));
        QTRY_VERIFY_WITH_TIMEOUT(reopened.size() > beforeSharedReopen || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 scaledSharedScene);
        const QStringList sharedTransforms{QStringLiteral("block-contents.mirror-horizontal"),
                                           QStringLiteral("block-contents.mirror-vertical"),
                                           QStringLiteral("block-contents.quarter-turn")};
        QJsonObject previousSharedScene = scaledSharedScene;
        for (const QString& actionName : sharedTransforms) {
            auto* action = destination.findChild<QAction*>(actionName);
            QVERIFY(action != nullptr);
            destinationBlocks->setCurrentItem(destinationBlocks->topLevelItem(0)->child(0));
            QVERIFY(action->isEnabled());
            destinationBefore = destination.semanticRevision();
            action->trigger();
            QVERIFY(destination.drawingWorkspace()->executeCommandText(QStringView{u"0,0"}));
            QVERIFY(destination.drawingWorkspace()->executeCommandText(QStringView{}));
            QTRY_VERIFY_WITH_TIMEOUT(
                destination.semanticRevision() != destinationBefore || !errors.isEmpty(), 120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            const QJsonObject transformedScene = qvariant_cast<QJsonObject>(reopened.last().at(2))
                                                     .value(QStringLiteral("drawing_scene"))
                                                     .toObject();
            QVERIFY(transformedScene != previousSharedScene);
            previousSharedScene = transformedScene;
        }
        destinationBefore = destination.semanticRevision();
        QVERIFY(destination.drawingWorkspace()->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(
            destination.semanticRevision() != destinationBefore || !errors.isEmpty(), 120000);
        destinationBefore = destination.semanticRevision();
        QVERIFY(destination.drawingWorkspace()->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(
            destination.semanticRevision() != destinationBefore || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 previousSharedScene);
        QVERIFY(destination.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!destination.isWindowModified() || !errors.isEmpty(), 120000);
        const qsizetype beforeMirrorReopen = reopened.size();
        QVERIFY(destination.openDrawingProject(destinationPath));
        QTRY_VERIFY_WITH_TIMEOUT(reopened.size() > beforeMirrorReopen || !errors.isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 previousSharedScene);
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
    }

    void nativeClipboardCrossProjectRoundTrip() {
        if (QApplication::platformName() != QStringLiteral("offscreen")) {
            QSKIP("Clipboard automation requires the isolated offscreen platform.");
        }
        struct ClipboardRestore final {
            std::unique_ptr<QMimeData> saved{std::make_unique<QMimeData>()};
            ClipboardRestore() {
                const QMimeData* original = QApplication::clipboard()->mimeData();
                if (original != nullptr) {
                    for (const QString& format : original->formats()) {
                        saved->setData(format, original->data(format));
                    }
                }
            }
            ~ClipboardRestore() {
                QApplication::clipboard()->setMimeData(saved.release());
            }
        } restoreClipboard;
        const auto configured = aimora::studio::shell::localDrawingServiceConfiguration(
            qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
            qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(configured.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto configuration = *configured;
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("clipboard.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow source{themeController, settings};
        aimora::studio::shell::StudioMainWindow target{themeController, settings};
        source.bindProjectService(service.client());
        target.bindProjectService(service.client());
        QStringList dialogs;
        QTimer observer;
        connect(&observer, &QTimer::timeout, &source, [&]() {
            if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                dialogs.append(dialog->text());
                dialog->reject();
                service.stop();
            }
        });
        observer.start(10);
        QSignalSpy responses{service.client(), &ServiceClient::responseReceived};
        QVERIFY(source.createDrawingProject(
            QDir{root.path()}.filePath(QStringLiteral("source.aimora.yaml")),
            QStringLiteral("Clipboard source")));
        QTRY_VERIFY_WITH_TIMEOUT(!source.semanticRevision().isEmpty() || !dialogs.isEmpty(),
                                 120000);
        QVERIFY2(dialogs.isEmpty(), qPrintable(dialogs.join(QStringLiteral("; "))));
        for (const QString& id : {QStringLiteral("clipboard.copy"),
                                  QStringLiteral("clipboard.cut"),
                                  QStringLiteral("clipboard.paste")}) {
            QVERIFY(source.commandAction(QStringView{id}) != nullptr);
            QVERIFY(source.commandAction(QStringView{id})->isEnabled());
            QCOMPARE(source.commandAction(QStringView{id})->shortcutContext(), Qt::WidgetShortcut);
        }
        auto* sourceWorkspace = source.drawingWorkspace();
        const QString blankRevision = source.semanticRevision();
        for (const QString& input : {QStringLiteral("l"),
                                     QStringLiteral("0.1000000000000000000000000000000001,0"),
                                     QStringLiteral("3,4"),
                                     QString{}}) {
            QVERIFY(sourceWorkspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(source.semanticRevision() != blankRevision || !dialogs.isEmpty(),
                                 120000);
        QVERIFY(dialogs.isEmpty());
        const QJsonObject original = qvariant_cast<QJsonObject>(responses.last().at(2));
        const QString drawnRevision = source.semanticRevision();
        QVERIFY(sourceWorkspace->executeCommandText(QStringView{u"selectall"}));
        responses.clear();
        for (const QString& input :
             {QStringLiteral("copyclip"), QStringLiteral("0,0"), QString{}}) {
            QVERIFY(sourceWorkspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(!responses.isEmpty() || !dialogs.isEmpty(), 120000);
        QVERIFY(dialogs.isEmpty());
        const QJsonObject copied = qvariant_cast<QJsonObject>(responses.last().at(2));
        QCOMPARE(copied.value(QStringLiteral("status")).toString(), QStringLiteral("accepted"));
        QCOMPARE(source.semanticRevision(), drawnRevision);
        const QString mimeType = QStringLiteral("application/vnd.aimora.drafting+json");
        QVERIFY(QApplication::clipboard()->mimeData()->hasFormat(mimeType));
        const QByteArray copiedBytes = QApplication::clipboard()->mimeData()->data(mimeType);
        QCOMPARE(copiedBytes, copied.value(QStringLiteral("clipboard_json")).toString().toUtf8());
        const QString targetPath = QDir{root.path()}.filePath(QStringLiteral("target.aimora.yaml"));
        QVERIFY(target.createDrawingProject(targetPath, QStringLiteral("Clipboard target")));
        QTRY_VERIFY_WITH_TIMEOUT(!target.semanticRevision().isEmpty() || !dialogs.isEmpty(),
                                 120000);
        QVERIFY(dialogs.isEmpty());
        const QString targetBlank = target.semanticRevision();
        for (const QString& input :
             {QStringLiteral("pasteclip"), QStringLiteral("10,-5"), QString{}}) {
            QVERIFY(target.drawingWorkspace()->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(target.semanticRevision() != targetBlank || !dialogs.isEmpty(),
                                 120000);
        QVERIFY(dialogs.isEmpty());
        const QJsonObject pastedScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                            .value(QStringLiteral("drawing_scene"))
                                            .toObject();
        const QJsonArray pastedItems = pastedScene.value(QStringLiteral("items")).toArray();
        QCOMPARE(pastedItems.size(), 1);
        QCOMPARE(pastedItems[0].toObject().value(QStringLiteral("points")).toArray(),
                 (QJsonArray{QJsonArray{10.1, -5.0}, QJsonArray{13.0, -1.0}}));
        QVERIFY(pastedItems[0].toObject().value(QStringLiteral("owner_id")) !=
                original.value(QStringLiteral("drawing_scene"))
                    .toObject()
                    .value(QStringLiteral("items"))
                    .toArray()[0]
                    .toObject()
                    .value(QStringLiteral("owner_id")));
        QVERIFY(sourceWorkspace->executeCommandText(QStringView{u"selectall"}));
        for (const QString& input : {QStringLiteral("cutclip"), QStringLiteral("0,0"), QString{}}) {
            QVERIFY(sourceWorkspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(source.semanticRevision() != drawnRevision || !dialogs.isEmpty(),
                                 120000);
        QVERIFY(dialogs.isEmpty());
        QVERIFY(qvariant_cast<QJsonObject>(responses.last().at(2))
                    .value(QStringLiteral("drawing_scene"))
                    .toObject()
                    .value(QStringLiteral("items"))
                    .toArray()
                    .isEmpty());
        QCOMPARE(QApplication::clipboard()->mimeData()->data(mimeType), copiedBytes);
        const QString cutRevision = source.semanticRevision();
        source.commandAction(QStringView{u"edit.undo"})->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(source.semanticRevision() != cutRevision || !dialogs.isEmpty(),
                                 120000);
        QVERIFY(dialogs.isEmpty());
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene")),
                 original.value(QStringLiteral("drawing_scene")));
        QVERIFY(target.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!target.isWindowModified() || !dialogs.isEmpty(), 120000);
        QVERIFY(dialogs.isEmpty());
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        target.bindProjectService(service.client());
        QSignalSpy reopened{service.client(), &ServiceClient::responseReceived};
        QVERIFY(target.openDrawingProject(targetPath));
        QTRY_VERIFY_WITH_TIMEOUT(!reopened.isEmpty() || !dialogs.isEmpty(), 120000);
        QVERIFY(dialogs.isEmpty());
        QCOMPARE(qvariant_cast<QJsonObject>(reopened.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 pastedScene);
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
    }

    void configuredLocalServiceAuthenticatesAndStops() {
        const QString program = qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE");
        const QString project = qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT");
        const auto configured =
            aimora::studio::shell::localDrawingServiceConfiguration(program, project);
        QVERIFY2(configured.has_value(),
                 "A valid Julia executable and AIMORAService project are required.");
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto configuration = *configured;
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        aimora::studio::protocol::ServiceProcess service{configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(
            service.state() == aimora::studio::protocol::ServiceProcess::State::Ready ||
                service.state() == aimora::studio::protocol::ServiceProcess::State::Failed,
            120000);
        QCOMPARE(service.state(), aimora::studio::protocol::ServiceProcess::State::Ready);
        QVERIFY(service.client() != nullptr);
        QVERIFY(service.client()->capabilities().contains(QStringLiteral("project.create")));
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("new-drawing.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        window.bindProjectService(service.client());
        const QString path = QDir{root.path()}.filePath(QStringLiteral("blank.aimora.yaml"));
        QSignalSpy createdResponses{service.client(), &ServiceClient::responseReceived};
        QStringList unexpectedDialogs;
        QTimer dialogObserver;
        connect(&dialogObserver, &QTimer::timeout, &window, [&]() {
            if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                unexpectedDialogs.append(dialog->windowTitle() + QStringLiteral(": ") +
                                         dialog->text());
                dialog->reject();
                service.stop();
            }
        });
        dialogObserver.start(10);
        QElapsedTimer creationTimer;
        creationTimer.start();
        QVERIFY(window.createDrawingProject(path, QStringLiteral("Blank Drawing")));
        QTRY_VERIFY_WITH_TIMEOUT(
            !window.semanticRevision().isEmpty() || !unexpectedDialogs.isEmpty(), 120000);
        if (!unexpectedDialogs.isEmpty()) {
            QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
        }
        QVERIFY2(unexpectedDialogs.isEmpty(),
                 qPrintable(unexpectedDialogs.join(QStringLiteral("; "))));
        qInfo() << "New Drawing request completed in milliseconds:" << creationTimer.elapsed();
        QVERIFY(!window.isWindowModified());
        QVERIFY(QFileInfo::exists(path));
        QVERIFY(window.commandAction(QStringView{u"draw.line"})->isEnabled());
        QVERIFY(!window.commandAction(QStringView{u"edit.undo"})->isEnabled());
        QVERIFY(!createdResponses.isEmpty());
        const QJsonObject created = qvariant_cast<QJsonObject>(createdResponses.last().at(2));
        QVERIFY(created.value(QStringLiteral("drawing_scene"))
                    .toObject()
                    .value(QStringLiteral("items"))
                    .toArray()
                    .isEmpty());
        const QString emptyRevision = window.semanticRevision();
        createdResponses.clear();
        for (const QString& input :
             {QStringLiteral("l"), QStringLiteral("0,0"), QStringLiteral("10,20")}) {
            QVERIFY(window.drawingWorkspace()->executeCommandText(input));
        }
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(
            window.semanticRevision() != emptyRevision || !unexpectedDialogs.isEmpty(), 120000);
        QVERIFY2(unexpectedDialogs.isEmpty(),
                 qPrintable(unexpectedDialogs.join(QStringLiteral("; "))));
        QVERIFY(window.isWindowModified());
        QVERIFY(!createdResponses.isEmpty());
        const QJsonObject edited = qvariant_cast<QJsonObject>(createdResponses.last().at(2));
        QCOMPARE(edited.value(QStringLiteral("status")).toString(), QStringLiteral("accepted"));
        QJsonObject savedScene = edited.value(QStringLiteral("drawing_scene")).toObject();
        QCOMPARE(savedScene.value(QStringLiteral("items")).toArray().size(), 1);
        for (const QStringList& coordinates :
             {QStringList{QStringLiteral("2,3"), QStringLiteral("3,5")},
              QStringList{QStringLiteral("10,9"), QStringLiteral("11,11")}}) {
            const QString before = window.semanticRevision();
            QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"l"}));
            for (const QString& coordinate : coordinates) {
                QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{coordinate}));
            }
            QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
            QTRY_VERIFY_WITH_TIMEOUT(
                window.semanticRevision() != before || !unexpectedDialogs.isEmpty(), 120000);
            QVERIFY2(unexpectedDialogs.isEmpty(),
                     qPrintable(unexpectedDialogs.join(QStringLiteral("; "))));
            savedScene = qvariant_cast<QJsonObject>(createdResponses.last().at(2))
                             .value(QStringLiteral("drawing_scene"))
                             .toObject();
        }
        QCOMPARE(savedScene.value(QStringLiteral("items")).toArray().size(), 3);
        const QJsonObject originalArrangement = savedScene;
        for (const QString& alias : {QStringLiteral("ax"),
                                     QStringLiteral("ay"),
                                     QStringLiteral("dx"),
                                     QStringLiteral("dy")}) {
            const bool alignment = alias.startsWith(QLatin1Char('a'));
            const bool horizontal = alias.endsWith(QLatin1Char('x'));
            const QString operation = QStringLiteral("modify.") +
                                      (alignment ? QStringLiteral("align_anchor_")
                                                 : QStringLiteral("distribute_anchor_")) +
                                      (horizontal ? QStringLiteral("x") : QStringLiteral("y"));
            QAction* action = window.commandAction(QStringView{operation});
            QVERIFY(action != nullptr && action->isEnabled());
            QVERIFY(!action->statusTip().isEmpty());
            QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"selectall"}));
            const QString before = window.semanticRevision();
            if (alignment) {
                action->trigger();
                QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"+007.,+.0"}));
            } else {
                QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{alias}));
            }
            QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
            QTRY_VERIFY_WITH_TIMEOUT(
                window.semanticRevision() != before || !unexpectedDialogs.isEmpty(), 120000);
            QVERIFY2(unexpectedDialogs.isEmpty(),
                     qPrintable(unexpectedDialogs.join(QStringLiteral("; "))));
            const QJsonObject arranged = qvariant_cast<QJsonObject>(createdResponses.last().at(2));
            QCOMPARE(arranged.value(QStringLiteral("status")).toString(),
                     QStringLiteral("accepted"));
            savedScene = arranged.value(QStringLiteral("drawing_scene")).toObject();
            const QJsonArray arrangedItems = savedScene.value(QStringLiteral("items")).toArray();
            QCOMPARE(arrangedItems.size(), 3);
            for (const auto& originalValue :
                 originalArrangement.value(QStringLiteral("items")).toArray()) {
                const QJsonObject original = originalValue.toObject();
                const QJsonArray originalPoints =
                    original.value(QStringLiteral("points")).toArray();
                const QJsonArray anchor = originalPoints[0].toArray();
                const double originalX = anchor[0].toDouble();
                const double originalY = anchor[1].toDouble();
                const double targetX = !horizontal        ? originalX
                                       : alignment        ? 7.0
                                       : originalX == 2.0 ? 5.0
                                                          : originalX;
                const double targetY = horizontal         ? originalY
                                       : alignment        ? 0.0
                                       : originalY == 3.0 ? 4.5
                                                          : originalY;
                bool found = false;
                for (const auto& arrangedValue : arrangedItems) {
                    const QJsonObject item = arrangedValue.toObject();
                    if (item.value(QStringLiteral("owner_id")) !=
                        original.value(QStringLiteral("owner_id"))) {
                        continue;
                    }
                    found = true;
                    const QJsonArray actual = item.value(QStringLiteral("points")).toArray();
                    QCOMPARE(actual.size(), originalPoints.size());
                    for (qsizetype index = 0; index < actual.size(); ++index) {
                        const QJsonArray prior = originalPoints[index].toArray();
                        QCOMPARE(actual[index].toArray(),
                                 (QJsonArray{prior[0].toDouble() + targetX - originalX,
                                             prior[1].toDouble() + targetY - originalY}));
                    }
                }
                QVERIFY(found);
            }
            const QString arrangedRevision = window.semanticRevision();
            window.commandAction(QStringView{u"edit.undo"})->trigger();
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != arrangedRevision ||
                                         !unexpectedDialogs.isEmpty(),
                                     120000);
            QVERIFY2(unexpectedDialogs.isEmpty(),
                     qPrintable(unexpectedDialogs.join(QStringLiteral("; "))));
            QCOMPARE(qvariant_cast<QJsonObject>(createdResponses.last().at(2))
                         .value(QStringLiteral("drawing_scene"))
                         .toObject(),
                     originalArrangement);
            QVERIFY(window.commandAction(QStringView{u"edit.redo"})->isEnabled());
            const QString undoneRevision = window.semanticRevision();
            window.commandAction(QStringView{u"edit.redo"})->trigger();
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != undoneRevision ||
                                         !unexpectedDialogs.isEmpty(),
                                     120000);
            QVERIFY2(unexpectedDialogs.isEmpty(),
                     qPrintable(unexpectedDialogs.join(QStringLiteral("; "))));
            QCOMPARE(qvariant_cast<QJsonObject>(createdResponses.last().at(2))
                         .value(QStringLiteral("drawing_scene"))
                         .toObject(),
                     savedScene);
            if (alias != QStringLiteral("dy")) {
                const QString redoneRevision = window.semanticRevision();
                window.commandAction(QStringView{u"edit.undo"})->trigger();
                QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != redoneRevision ||
                                             !unexpectedDialogs.isEmpty(),
                                         120000);
                QVERIFY2(unexpectedDialogs.isEmpty(),
                         qPrintable(unexpectedDialogs.join(QStringLiteral("; "))));
                QCOMPARE(qvariant_cast<QJsonObject>(createdResponses.last().at(2))
                             .value(QStringLiteral("drawing_scene"))
                             .toObject(),
                         originalArrangement);
            }
        }
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !unexpectedDialogs.isEmpty(),
                                 120000);
        QVERIFY2(unexpectedDialogs.isEmpty(),
                 qPrintable(unexpectedDialogs.join(QStringLiteral("; "))));
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(
            service.state(), aimora::studio::protocol::ServiceProcess::State::Stopped, 10000);
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        QSignalSpy reopenedResponses{service.client(), &ServiceClient::responseReceived};
        window.bindProjectService(service.client());
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(!reopenedResponses.isEmpty() || !unexpectedDialogs.isEmpty(),
                                 120000);
        QVERIFY2(unexpectedDialogs.isEmpty(),
                 qPrintable(unexpectedDialogs.join(QStringLiteral("; "))));
        QVERIFY(!reopenedResponses.isEmpty());
        QVERIFY2(reopenedResponses.last().at(1).toBool(),
                 qPrintable(reopenedResponses.last().at(4).toString()));
        const QJsonObject reopened = qvariant_cast<QJsonObject>(reopenedResponses.last().at(2));
        QCOMPARE(reopened.value(QStringLiteral("drawing_scene")).toObject(), savedScene);
        QVERIFY(!window.isWindowModified());
        QVERIFY(!window.commandAction(QStringView{u"edit.undo"})->isEnabled());
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 10000);
    }

    void nativeTextAndPathEditsThroughJulia() {
        const auto configured = aimora::studio::shell::localDrawingServiceConfiguration(
            qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
            qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(configured.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto configuration = *configured;
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("text.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        window.bindProjectService(service.client());
        QSignalSpy responses{service.client(), &ServiceClient::responseReceived};
        QStringList errors;
        const QString engineeringText = QStringLiteral("馈线 β\nCurrent \\(I_{\\alpha}\\)");
        QStringList answers{QStringLiteral("Feeder A"), engineeringText};
        bool cancelNextTextEdit = false;
        int verifiedLivePreviews = 0;
        int typographyDialogs = 0;
        QTimer dialogs;
        connect(&dialogs, &QTimer::timeout, &window, [&]() {
            if (auto* error = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                errors.append(error->text());
                error->reject();
                service.stop();
            } else if (auto* prompt =
                           qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                if (cancelNextTextEdit) {
                    cancelNextTextEdit = false;
                    prompt->reject();
                } else if (answers.isEmpty()) {
                    errors.append(QStringLiteral("Unexpected text prompt"));
                    prompt->reject();
                } else {
                    const QString answer = answers.takeFirst();
                    if (answer == engineeringText) {
                        auto* preview =
                            prompt->findChild<QTextEdit*>(QStringLiteral("draftingTextPreview"));
                        auto* accept =
                            prompt->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
                        if (prompt->textValue() != QStringLiteral("Feeder A") ||
                            preview == nullptr) {
                            errors.append(QStringLiteral("Missing source or live preview"));
                            prompt->reject();
                            return;
                        }
                        prompt->setTextValue(QStringLiteral("Invalid \\(\\input\\)"));
                        if (accept->isEnabled()) {
                            errors.append(QStringLiteral("Unsupported math was accepted"));
                        }
                        prompt->setTextValue(answer);
                        QTextCursor script{preview->document()};
                        script.movePosition(QTextCursor::End);
                        if (!accept->isEnabled() ||
                            preview->toPlainText() != QStringLiteral("馈线 β\nCurrent Iα") ||
                            script.charFormat().verticalAlignment() !=
                                QTextCharFormat::AlignSubScript) {
                            errors.append(QStringLiteral(
                                "Live preview did not recover and format Unicode math"));
                        }
                        ++verifiedLivePreviews;
                    } else {
                        prompt->setTextValue(answer);
                    }
                    prompt->accept();
                }
            } else if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                       dialog != nullptr &&
                       dialog->objectName() == QStringLiteral("drawingAppearanceDialog")) {
                auto* changeFamily =
                    dialog->findChild<QCheckBox*>(QStringLiteral("changeFontFamily"));
                auto* family = dialog->findChild<QFontComboBox*>(QStringLiteral("fontFamily"));
                auto* size = dialog->findChild<QLineEdit*>(QStringLiteral("fontPointSize"));
                auto* weight = dialog->findChild<QComboBox*>(QStringLiteral("fontWeight"));
                auto* slant = dialog->findChild<QComboBox*>(QStringLiteral("fontSlant"));
                auto* buttons = dialog->findChild<QDialogButtonBox*>();
                if (changeFamily == nullptr || family == nullptr || size == nullptr ||
                    weight == nullptr || slant == nullptr || buttons == nullptr) {
                    errors.append(QStringLiteral("Typography controls are missing"));
                    dialog->reject();
                    return;
                }
                changeFamily->setChecked(true);
                family->setCurrentFont(QApplication::font());
                size->setText(QStringLiteral("18.5"));
                weight->setCurrentIndex(weight->findData(true));
                slant->setCurrentIndex(slant->findData(true));
                ++typographyDialogs;
                buttons->button(QDialogButtonBox::Ok)->click();
            }
        });
        dialogs.start(10);
        const QString path = QDir{root.path()}.filePath(QStringLiteral("text.aimora.yaml"));
        QVERIFY(window.createDrawingProject(path, QStringLiteral("Text Editing")));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QString emptyRevision = window.semanticRevision();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"t"}));
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"1,2"}));
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != emptyRevision || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject originalScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                              .value(QStringLiteral("drawing_scene"))
                                              .toObject();
        QCOMPARE(originalScene.value(QStringLiteral("items")).toArray().size(), 1);
        QCOMPARE(answers.size(), 1);
        QVERIFY(window.commandAction(QStringView{u"modify.text"})->isEnabled());
        window.resize(900, 600);
        window.show();
        QCoreApplication::processEvents();
        auto* workspace = window.drawingWorkspace();
        auto* surface = workspace->interactionSurface();
        const auto textScene = workspace->sceneSurface()->scene();
        QCOMPARE(textScene->texts().size(), 1);
        const QPoint textPixel =
            workspace->precisionViewport()
                .pixelPoint(textScene->texts().front().bounds.center(), surface->size())
                .toPoint();
        QVERIFY(surface->rect().contains(textPixel));
        const QString beforeEdit = window.semanticRevision();
        const auto beforeCancelReplies = responses.size();
        cancelNextTextEdit = true;
        QTest::mouseDClick(surface, Qt::LeftButton, Qt::NoModifier, textPixel);
        QVERIFY(!cancelNextTextEdit);
        QCOMPARE(window.semanticRevision(), beforeEdit);
        QCOMPARE(responses.size(), beforeCancelReplies);
        QTest::mouseDClick(surface, Qt::LeftButton, Qt::NoModifier, textPixel);
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeEdit || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(answers.isEmpty());
        const QJsonObject editedScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                            .value(QStringLiteral("drawing_scene"))
                                            .toObject();
        const QJsonObject originalItem =
            originalScene.value(QStringLiteral("items")).toArray()[0].toObject();
        const QJsonObject editedItem =
            editedScene.value(QStringLiteral("items")).toArray()[0].toObject();
        QCOMPARE(verifiedLivePreviews, 1);
        QCOMPARE(editedItem.value(QStringLiteral("text")).toString(), engineeringText);
        QCOMPARE(editedItem.value(QStringLiteral("owner_id")),
                 originalItem.value(QStringLiteral("owner_id")));
        QCOMPARE(editedItem.value(QStringLiteral("points")),
                 originalItem.value(QStringLiteral("points")));
        const QString editedRevision = window.semanticRevision();
        window.commandAction(QStringView{u"edit.undo"})->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != editedRevision || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 originalScene);
        const QString undoneRevision = window.semanticRevision();
        window.commandAction(QStringView{u"edit.redo"})->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != undoneRevision || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 editedScene);
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"selectall"}));
        const QString beforeTypography = window.semanticRevision();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"chprop"}));
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeTypography || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(typographyDialogs, 1);
        const QJsonObject typographyScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                                .value(QStringLiteral("drawing_scene"))
                                                .toObject();
        const QJsonObject typographyItem =
            typographyScene.value(QStringLiteral("items")).toArray()[0].toObject();
        QCOMPARE(typographyItem.value(QStringLiteral("font_family")).toString(),
                 QApplication::font().family());
        QCOMPARE(typographyItem.value(QStringLiteral("font_point_size")).toDouble(), 18.5);
        QVERIFY(typographyItem.value(QStringLiteral("font_bold")).toBool());
        QVERIFY(typographyItem.value(QStringLiteral("font_italic")).toBool());
        QCOMPARE(typographyItem.value(QStringLiteral("owner_id")),
                 editedItem.value(QStringLiteral("owner_id")));
        QCOMPARE(typographyItem.value(QStringLiteral("points")),
                 editedItem.value(QStringLiteral("points")));
        QVERIFY(!typographyItem.contains(QStringLiteral("stroke_color")));
        for (const QString& operation : {QStringLiteral("undo"), QStringLiteral("redo")}) {
            const QString beforeHistory = window.semanticRevision();
            QVERIFY(window.drawingWorkspace()->executeCommandText(operation));
            QTRY_VERIFY_WITH_TIMEOUT(
                window.semanticRevision() != beforeHistory || !errors.isEmpty(), 120000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
            QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                         .value(QStringLiteral("drawing_scene"))
                         .toObject(),
                     operation == QStringLiteral("undo") ? editedScene : typographyScene);
        }
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const qsizetype beforeTypographyReopen = responses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(responses.size() > beforeTypographyReopen || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 typographyScene);
        const QString beforeNewDrawing = window.semanticRevision();
        const QString pathsFile = QDir{root.path()}.filePath(QStringLiteral("paths.aimora.yaml"));
        QVERIFY(window.createDrawingProject(pathsFile, QStringLiteral("Explode Paths")));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeNewDrawing || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QString beforeRectangle = window.semanticRevision();
        for (const QString& input :
             {QStringLiteral("rec"), QStringLiteral("0,0"), QStringLiteral("10,5")}) {
            QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{input}));
        }
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeRectangle || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject rectangleScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                               .value(QStringLiteral("drawing_scene"))
                                               .toObject();
        QCOMPARE(rectangleScene.value(QStringLiteral("items")).toArray().size(), 1);
        QVERIFY(window.commandAction(QStringView{u"modify.explode_paths"})->isEnabled());
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"selectall"}));
        const QString beforeExplosion = window.semanticRevision();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"x"}));
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeExplosion || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject explodedScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                              .value(QStringLiteral("drawing_scene"))
                                              .toObject();
        const QJsonArray lines = explodedScene.value(QStringLiteral("items")).toArray();
        QCOMPARE(lines.size(), 4);
        QJsonArray expectedEdges{QJsonArray{QJsonArray{0, 0}, QJsonArray{10, 0}},
                                 QJsonArray{QJsonArray{10, 0}, QJsonArray{10, 5}},
                                 QJsonArray{QJsonArray{10, 5}, QJsonArray{0, 5}},
                                 QJsonArray{QJsonArray{0, 5}, QJsonArray{0, 0}}};
        for (const auto& value : lines) {
            const QJsonObject item = value.toObject();
            const QJsonValue points = item.value(QStringLiteral("points"));
            QVERIFY(expectedEdges.contains(points));
            for (qsizetype index = 0; index < expectedEdges.size(); ++index) {
                if (expectedEdges[index] == points) {
                    expectedEdges.removeAt(index);
                    break;
                }
            }
        }
        QVERIFY(expectedEdges.isEmpty());
        const QString explodedRevision = window.semanticRevision();
        window.commandAction(QStringView{u"edit.undo"})->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != explodedRevision || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 rectangleScene);
        const QString restoredRevision = window.semanticRevision();
        window.commandAction(QStringView{u"edit.redo"})->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != restoredRevision || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 explodedScene);
        QVERIFY(window.commandAction(QStringView{u"modify.join_lines"})->isEnabled());
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"selectall"}));
        const QString beforeJoin = window.semanticRevision();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"j"}));
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeJoin || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject joinedScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                            .value(QStringLiteral("drawing_scene"))
                                            .toObject();
        const QJsonArray joinedItems = joinedScene.value(QStringLiteral("items")).toArray();
        QCOMPARE(joinedItems.size(), 1);
        const QJsonArray joinedPoints =
            joinedItems[0].toObject().value(QStringLiteral("points")).toArray();
        QCOMPARE(joinedPoints,
                 (QJsonArray{QJsonArray{0, 0},
                             QJsonArray{0, 5},
                             QJsonArray{10, 5},
                             QJsonArray{10, 0},
                             QJsonArray{0, 0}}));
        const QString joinedRevision = window.semanticRevision();
        window.commandAction(QStringView{u"edit.undo"})->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != joinedRevision || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 explodedScene);
        const QString unjoinedRevision = window.semanticRevision();
        window.commandAction(QStringView{u"edit.redo"})->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != unjoinedRevision || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 joinedScene);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 10000);

        ServiceProcess freshService{configuration};
        freshService.start();
        QTRY_VERIFY_WITH_TIMEOUT(freshService.state() == ServiceProcess::State::Ready ||
                                     freshService.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(freshService.state(), ServiceProcess::State::Ready);
        aimora::studio::shell::StudioMainWindow freshWindow{themeController, settings};
        freshWindow.bindProjectService(freshService.client());
        QSignalSpy freshResponses{freshService.client(), &ServiceClient::responseReceived};
        QVERIFY(freshWindow.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(!freshWindow.semanticRevision().isEmpty(), 120000);
        QCOMPARE(qvariant_cast<QJsonObject>(freshResponses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 typographyScene);
        freshService.stop();
        QTRY_COMPARE_WITH_TIMEOUT(freshService.state(), ServiceProcess::State::Stopped, 10000);
    }

    void nativeLayerControlsPersistAndUndoThroughJulia() {
        const auto configured = aimora::studio::shell::localDrawingServiceConfiguration(
            qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
            qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(configured.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto configuration = *configured;
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        QSettings settings{QDir{root.path()}.filePath(QStringLiteral("layers.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        window.bindProjectService(service.client());
        QSignalSpy responses{service.client(), &ServiceClient::responseReceived};
        QStringList errors;
        QString dialogOperation;
        int completedDialogs = 0;
        int appearanceDialogs = 0;
        QTimer observer;
        connect(&observer, &QTimer::timeout, &window, [&]() {
            QWidget* modal = QApplication::activeModalWidget();
            if (auto* error = qobject_cast<QMessageBox*>(modal)) {
                errors.append(error->text());
                error->reject();
                service.stop();
                return;
            }
            auto* dialog = qobject_cast<QDialog*>(modal);
            if (dialog != nullptr &&
                dialog->objectName() == QStringLiteral("drawingAppearanceDialog")) {
                auto* color = dialog->findChild<QLineEdit*>(QStringLiteral("strokeColor"));
                auto* width = dialog->findChild<QLineEdit*>(QStringLiteral("strokeWidth"));
                auto* pattern = dialog->findChild<QComboBox*>(QStringLiteral("strokePattern"));
                auto* buttons = dialog->findChild<QDialogButtonBox*>();
                if (color == nullptr || width == nullptr || pattern == nullptr ||
                    buttons == nullptr ||
                    (dialogOperation != QStringLiteral("appearance") &&
                     dialogOperation != QStringLiteral("appearanceCancel"))) {
                    errors.append(QStringLiteral("Unexpected or incomplete appearance dialog"));
                    dialog->reject();
                    service.stop();
                    return;
                }
                if (dialogOperation == QStringLiteral("appearanceCancel")) {
                    buttons->button(QDialogButtonBox::Cancel)->click();
                } else {
                    color->setText(QStringLiteral("#c04020"));
                    width->setText(QStringLiteral("0.35"));
                    pattern->setCurrentIndex(pattern->findData(QStringLiteral("dash_dot")));
                    buttons->button(QDialogButtonBox::Ok)->click();
                }
                ++appearanceDialogs;
                dialogOperation.clear();
                return;
            }
            if (dialog == nullptr || dialog->objectName() != QStringLiteral("drawingLayerDialog")) {
                return;
            }
            auto* choice = dialog->findChild<QComboBox*>(QStringLiteral("layerChoice"));
            auto* name = dialog->findChild<QLineEdit*>(QStringLiteral("layerName"));
            auto* visible = dialog->findChild<QCheckBox*>(QStringLiteral("layerVisible"));
            auto* printable = dialog->findChild<QCheckBox*>(QStringLiteral("layerPrintable"));
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (choice == nullptr || name == nullptr || visible == nullptr ||
                printable == nullptr || buttons == nullptr || dialogOperation.isEmpty()) {
                errors.append(
                    QStringLiteral("Layer dialog is missing controls or opened unexpectedly"));
                dialog->reject();
                service.stop();
                return;
            }
            const bool creating = dialogOperation == QStringLiteral("create") ||
                                  dialogOperation == QStringLiteral("cancel");
            const bool assigning = dialogOperation == QStringLiteral("assign") ||
                                   dialogOperation == QStringLiteral("current") ||
                                   dialogOperation == QStringLiteral("delete");
            if (choice->isVisible() == creating || name->isVisible() == assigning ||
                visible->isVisible() == assigning || printable->isVisible() == assigning) {
                errors.append(
                    QStringLiteral("Layer dialog exposes controls for a different operation"));
                dialog->reject();
                service.stop();
                return;
            }
            if (dialogOperation == QStringLiteral("cancel")) {
                buttons->button(QDialogButtonBox::Cancel)->click();
            } else {
                if (dialogOperation != QStringLiteral("create")) {
                    const QString expectedName = (dialogOperation == QStringLiteral("show") ||
                                                  dialogOperation == QStringLiteral("current") ||
                                                  dialogOperation == QStringLiteral("hideCurrent"))
                                                     ? QStringLiteral("Annotations")
                                                     : QStringLiteral("Notes");
                    const int index = choice->findText(expectedName);
                    if (index < 0) {
                        errors.append(QStringLiteral("Layer metadata did not refresh: ") +
                                      expectedName);
                        dialog->reject();
                        service.stop();
                        return;
                    }
                    choice->setCurrentIndex(index);
                }
                if (dialogOperation == QStringLiteral("create")) {
                    name->setText(QStringLiteral("Notes"));
                } else if (dialogOperation == QStringLiteral("hide") ||
                           dialogOperation == QStringLiteral("hideCurrent")) {
                    name->setText(QStringLiteral("Annotations"));
                    visible->setChecked(false);
                    printable->setChecked(false);
                } else if (dialogOperation == QStringLiteral("show")) {
                    if (visible->isChecked() || printable->isChecked()) {
                        errors.append(
                            QStringLiteral("Reopened layer lost visibility or printing flags"));
                    }
                    visible->setChecked(true);
                    printable->setChecked(true);
                }
                buttons->button(QDialogButtonBox::Ok)->click();
            }
            dialogOperation.clear();
            ++completedDialogs;
        });
        observer.start(10);
        const QString path =
            QDir{root.path()}.filePath(QStringLiteral("native-layers.aimora.yaml"));
        QVERIFY(window.createDrawingProject(path, QStringLiteral("Native Layers")));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QString initialRevision = window.semanticRevision();
        const qsizetype initialResponses = responses.size();
        dialogOperation = QStringLiteral("cancel");
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"layernew"}));
        QVERIFY(!window.drawingWorkspace()->executeCommandText(QStringView{}));
        QCOMPARE(window.semanticRevision(), initialRevision);
        QCOMPARE(responses.size(), initialResponses);
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"cancel"}));
        dialogOperation = QStringLiteral("create");
        QVERIFY(window.commandAction(QStringView{u"layer.create"})->isEnabled());
        window.commandAction(QStringView{u"layer.create"})->trigger();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != initialRevision || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_layers"))
                     .toArray()
                     .size(),
                 2);
        const QString beforeLine = window.semanticRevision();
        for (const QString& input :
             {QStringLiteral("l"), QStringLiteral("0,0"), QStringLiteral("10,5")}) {
            QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{input}));
        }
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeLine || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject visibleScene = qvariant_cast<QJsonObject>(responses.last().at(2))
                                             .value(QStringLiteral("drawing_scene"))
                                             .toObject();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"selectall"}));
        const QString beforeAssignment = window.semanticRevision();
        dialogOperation = QStringLiteral("assign");
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"chl"}));
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeAssignment || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QString beforeHide = window.semanticRevision();
        dialogOperation = QStringLiteral("hide");
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"la"}));
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeHide || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(qvariant_cast<QJsonObject>(responses.last().at(2))
                    .value(QStringLiteral("drawing_scene"))
                    .toObject()
                    .value(QStringLiteral("items"))
                    .toArray()
                    .isEmpty());
        const QString hiddenRevision = window.semanticRevision();
        window.commandAction(QStringView{u"edit.undo"})->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != hiddenRevision || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(responses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 visibleScene);
        const QString restoredRevision = window.semanticRevision();
        window.commandAction(QStringView{u"edit.redo"})->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != restoredRevision || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 10000);
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), ServiceProcess::State::Ready);
        window.bindProjectService(service.client());
        QSignalSpy reopenedResponses{service.client(), &ServiceClient::responseReceived};
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(!reopenedResponses.isEmpty() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QString beforeShow = window.semanticRevision();
        dialogOperation = QStringLiteral("show");
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"la"}));
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeShow || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 visibleScene);
        const QString beforeTemporaryLayer = window.semanticRevision();
        dialogOperation = QStringLiteral("create");
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"layernew"}));
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(
            window.semanticRevision() != beforeTemporaryLayer || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                     .value(QStringLiteral("drawing_layers"))
                     .toArray()
                     .size(),
                 3);
        const QString beforeDeletion = window.semanticRevision();
        dialogOperation = QStringLiteral("delete");
        QVERIFY(window.commandAction(QStringView{u"layer.delete"})->isEnabled());
        window.commandAction(QStringView{u"layer.delete"})->trigger();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeDeletion || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject deleted = qvariant_cast<QJsonObject>(reopenedResponses.last().at(2));
        QCOMPARE(deleted.value(QStringLiteral("drawing_layers")).toArray().size(), 2);
        QCOMPARE(deleted.value(QStringLiteral("drawing_scene")).toObject(), visibleScene);
        const QString deletedRevision = window.semanticRevision();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != deletedRevision || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                     .value(QStringLiteral("drawing_layers"))
                     .toArray()
                     .size(),
                 3);
        const QString undoDeletionRevision = window.semanticRevision();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(
            window.semanticRevision() != undoDeletionRevision || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                     .value(QStringLiteral("drawing_layers"))
                     .toArray(),
                 deleted.value(QStringLiteral("drawing_layers")).toArray());
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const qsizetype beforeReopen = reopenedResponses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(reopenedResponses.size() > beforeReopen || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject persisted = qvariant_cast<QJsonObject>(reopenedResponses.last().at(2));
        QCOMPARE(persisted.value(QStringLiteral("drawing_layers")).toArray(),
                 deleted.value(QStringLiteral("drawing_layers")).toArray());
        QCOMPARE(persisted.value(QStringLiteral("drawing_scene")).toObject(), visibleScene);
        const qsizetype beforeChoice = reopenedResponses.size();
        const QString beforeCurrentDrawing = window.semanticRevision();
        dialogOperation = QStringLiteral("current");
        QVERIFY(window.commandAction(QStringView{u"layer.current"})->isEnabled());
        window.commandAction(QStringView{u"layer.current"})->trigger();
        QCOMPARE(reopenedResponses.size(), beforeChoice);
        QCOMPARE(window.semanticRevision(), beforeCurrentDrawing);
        for (const QString& input :
             {QStringLiteral("l"), QStringLiteral("20,20"), QStringLiteral("25,25")}) {
            QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{input}));
        }
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(
            window.semanticRevision() != beforeCurrentDrawing || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject()
                     .value(QStringLiteral("items"))
                     .toArray()
                     .size(),
                 2);
        const QString beforeHidingCurrent = window.semanticRevision();
        dialogOperation = QStringLiteral("hideCurrent");
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"la"}));
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(
            window.semanticRevision() != beforeHidingCurrent || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                    .value(QStringLiteral("drawing_scene"))
                    .toObject()
                    .value(QStringLiteral("items"))
                    .toArray()
                    .isEmpty());
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const qsizetype beforeLayerReset = reopenedResponses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(reopenedResponses.size() > beforeLayerReset || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QVERIFY(qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                    .value(QStringLiteral("drawing_scene"))
                    .toObject()
                    .value(QStringLiteral("items"))
                    .toArray()
                    .isEmpty());
        const QString beforeDefaultDrawing = window.semanticRevision();
        for (const QString& input :
             {QStringLiteral("l"), QStringLiteral("30,30"), QStringLiteral("35,35")}) {
            QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{input}));
        }
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(
            window.semanticRevision() != beforeDefaultDrawing || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject()
                     .value(QStringLiteral("items"))
                     .toArray()
                     .size(),
                 1);
        QCOMPARE(completedDialogs, 9);
        const QJsonObject originalAppearanceScene =
            qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                .value(QStringLiteral("drawing_scene"))
                .toObject();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"selectall"}));
        const QString beforeAppearance = window.semanticRevision();
        const qsizetype beforeAppearanceResponses = reopenedResponses.size();
        dialogOperation = QStringLiteral("appearanceCancel");
        QVERIFY(window.commandAction(QStringView{u"modify.appearance"})->isEnabled());
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"chprop"}));
        QVERIFY(!window.drawingWorkspace()->executeCommandText(QStringView{}));
        QCOMPARE(window.semanticRevision(), beforeAppearance);
        QCOMPARE(reopenedResponses.size(), beforeAppearanceResponses);
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"cancel"}));
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"selectall"}));
        dialogOperation = QStringLiteral("appearance");
        window.commandAction(QStringView{u"modify.appearance"})->trigger();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeAppearance || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject appearanceScene =
            qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                .value(QStringLiteral("drawing_scene"))
                .toObject();
        const QJsonObject appearanceItem =
            appearanceScene.value(QStringLiteral("items")).toArray().first().toObject();
        QCOMPARE(appearanceItem.value(QStringLiteral("stroke_color")).toString(),
                 QStringLiteral("#c04020"));
        QCOMPARE(appearanceItem.value(QStringLiteral("stroke_pattern")).toString(),
                 QStringLiteral("dash_dot"));
        QCOMPARE(appearanceItem.value(QStringLiteral("stroke_width")).toDouble(), 0.35);
        const QJsonObject originalItem =
            originalAppearanceScene.value(QStringLiteral("items")).toArray().first().toObject();
        QCOMPARE(appearanceItem.value(QStringLiteral("points")),
                 originalItem.value(QStringLiteral("points")));
        QCOMPARE(appearanceItem.value(QStringLiteral("owner_id")),
                 originalItem.value(QStringLiteral("owner_id")));
        const QString appearanceRevision = window.semanticRevision();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(
            window.semanticRevision() != appearanceRevision || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 originalAppearanceScene);
        const QString beforeAppearanceRedo = window.semanticRevision();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(
            window.semanticRevision() != beforeAppearanceRedo || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 appearanceScene);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const qsizetype beforeAppearanceReopen = reopenedResponses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(
            reopenedResponses.size() > beforeAppearanceReopen || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 appearanceScene);
        QCOMPARE(appearanceDialogs, 2);
        const QString beforeSplit = window.semanticRevision();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"selectall"}));
        QVERIFY(window.commandAction(QStringView{u"modify.break_at_point"})->isEnabled());
        for (const QString& input : {QStringLiteral("breakatpoint"), QStringLiteral("32.5,32.5")}) {
            QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{input}));
        }
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeSplit || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject splitScene = qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                                           .value(QStringLiteral("drawing_scene"))
                                           .toObject();
        const QJsonArray splitItems = splitScene.value(QStringLiteral("items")).toArray();
        QCOMPARE(splitItems.size(), 2);
        const QJsonArray midpoint{32.5, 32.5};
        bool firstHalf = false;
        bool secondHalf = false;
        for (const auto& value : splitItems) {
            const QJsonObject item = value.toObject();
            QCOMPARE(item.value(QStringLiteral("stroke_color")),
                     appearanceItem.value(QStringLiteral("stroke_color")));
            QCOMPARE(item.value(QStringLiteral("stroke_pattern")),
                     appearanceItem.value(QStringLiteral("stroke_pattern")));
            QCOMPARE(item.value(QStringLiteral("stroke_width")),
                     appearanceItem.value(QStringLiteral("stroke_width")));
            QVERIFY(item.value(QStringLiteral("owner_id")) !=
                    appearanceItem.value(QStringLiteral("owner_id")));
            const QJsonArray points = item.value(QStringLiteral("points")).toArray();
            firstHalf = firstHalf || points == QJsonArray{QJsonArray{30.0, 30.0}, midpoint};
            secondHalf = secondHalf || points == QJsonArray{midpoint, QJsonArray{35.0, 35.0}};
        }
        QVERIFY(firstHalf && secondHalf);
        const QString splitRevision = window.semanticRevision();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != splitRevision || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 appearanceScene);
        const QString beforeSplitRedo = window.semanticRevision();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeSplitRedo || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 splitScene);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const qsizetype beforeSplitReopen = reopenedResponses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(reopenedResponses.size() > beforeSplitReopen || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 splitScene);
        const QString beforeReverse = window.semanticRevision();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"selectall"}));
        QVERIFY(window.commandAction(QStringView{u"modify.reverse_path"})->isEnabled());
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"reverse"}));
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeReverse || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const QJsonObject reversedScene = qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                                              .value(QStringLiteral("drawing_scene"))
                                              .toObject();
        const QJsonArray reversedItems = reversedScene.value(QStringLiteral("items")).toArray();
        QCOMPARE(reversedItems.size(), splitItems.size());
        for (qsizetype index = 0; index < splitItems.size(); ++index) {
            const QJsonObject original = splitItems[index].toObject();
            const QJsonObject reversed = reversedItems[index].toObject();
            QCOMPARE(reversed.value(QStringLiteral("owner_id")),
                     original.value(QStringLiteral("owner_id")));
            QCOMPARE(reversed.value(QStringLiteral("item_id")),
                     original.value(QStringLiteral("item_id")));
            const QJsonArray originalPoints = original.value(QStringLiteral("points")).toArray();
            QCOMPARE(reversed.value(QStringLiteral("points")).toArray(),
                     (QJsonArray{originalPoints[1], originalPoints[0]}));
            for (const QString& field : {QStringLiteral("stroke_color"),
                                         QStringLiteral("stroke_pattern"),
                                         QStringLiteral("stroke_width")}) {
                QCOMPARE(reversed.value(field), original.value(field));
            }
        }
        const QString reversedRevision = window.semanticRevision();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"undo"}));
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != reversedRevision || !errors.isEmpty(),
                                 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 splitScene);
        const QString beforeReverseRedo = window.semanticRevision();
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"redo"}));
        QTRY_VERIFY_WITH_TIMEOUT(
            window.semanticRevision() != beforeReverseRedo || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 reversedScene);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified() || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        const qsizetype beforeReverseReopen = reopenedResponses.size();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(
            reopenedResponses.size() > beforeReverseReopen || !errors.isEmpty(), 120000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(qvariant_cast<QJsonObject>(reopenedResponses.last().at(2))
                     .value(QStringLiteral("drawing_scene"))
                     .toObject(),
                 reversedScene);
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 10000);
    }

    void nativeSemanticSymbolSnapsAfterOpen() {
        QCOMPARE(QApplication::platformName(), QStringLiteral("offscreen"));
        const QString julia = qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE");
        const QString serviceProject = qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT");
        const QString fixtureScript =
            QDir{serviceProject}.filePath(QStringLiteral("test/native_semantic_symbol_fixture.jl"));
        QVERIFY2(!julia.isEmpty() && QFileInfo::exists(fixtureScript),
                 "Connected semantic symbol test requires Julia and the canonical Service fixture");
        const auto configured =
            aimora::studio::shell::localDrawingServiceConfiguration(julia, serviceProject);
        QVERIFY(configured.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString projectPath =
            QDir{root.path()}.filePath(QStringLiteral("semantic-symbol.aimora.yaml"));
        QProcess fixture;
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("JULIA_NUM_THREADS"), QStringLiteral("1"));
        environment.insert(QStringLiteral("OPENBLAS_NUM_THREADS"), QStringLiteral("1"));
        fixture.setProcessEnvironment(environment);
        QSignalSpy fixtureFinished{&fixture,
                                   qOverload<int, QProcess::ExitStatus>(&QProcess::finished)};
        fixture.start(julia,
                      QStringList{QStringLiteral("--startup-file=no"),
                                  QStringLiteral("--threads=1"),
                                  QStringLiteral("--project=") + serviceProject,
                                  fixtureScript,
                                  projectPath});
        QTRY_COMPARE_WITH_TIMEOUT(fixtureFinished.count(), 1, 120000);
        const QByteArray fixtureErrors = fixture.readAllStandardError();
        QVERIFY2(fixture.exitStatus() == QProcess::NormalExit && fixture.exitCode() == 0,
                 fixtureErrors.constData());

        auto configuration = *configured;
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == ServiceProcess::State::Ready ||
                                     service.state() == ServiceProcess::State::Failed,
                                 120000);
        QVERIFY2(
            service.state() == ServiceProcess::State::Ready,
            qPrintable(service.failureCode() + QStringLiteral(": ") + service.failureMessage()));
        ServiceClient* client = service.client();
        QVERIFY(client != nullptr);
        QSignalSpy responses{client, &ServiceClient::responseReceived};
        const QString request =
            client->sendRequest(Method::ProjectOpen,
                                QJsonObject{{QStringLiteral("path"), projectPath},
                                            {QStringLiteral("mode"), QStringLiteral("drafting")}});
        QVERIFY(!request.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(responses.count(), 1, 120000);
        const QList<QVariant>& response = responses.at(0);
        QCOMPARE(response.at(0).toString(), request);
        QVERIFY2(response.at(1).toBool(),
                 qPrintable(response.at(3).toString() + QStringLiteral(": ") +
                            response.at(4).toString()));
        const QJsonObject result = qvariant_cast<QJsonObject>(response.at(2));
        const QJsonObject scenePayload = result.value(QStringLiteral("drawing_scene")).toObject();
        const QJsonArray geometries =
            scenePayload.value(QStringLiteral("symbol_geometries")).toArray();
        const QJsonArray instances =
            scenePayload.value(QStringLiteral("symbol_instances")).toArray();
        QCOMPARE(geometries.size(), 1);
        QCOMPARE(instances.size(), 1);
        QCOMPARE(scenePayload.value(QStringLiteral("unsupported_owner_ids")).toArray().size(), 0);
        const QJsonObject geometry = geometries.first().toObject();
        const QJsonObject instance = instances.first().toObject();
        QCOMPARE(geometry.value(QStringLiteral("symbol_id")).toString(),
                 QStringLiteral("transformer.two_winding"));
        QCOMPARE(
            geometry.value(QStringLiteral("content_sha256")).toString(),
            QStringLiteral("2c68e4e5ec6d1fabb1e90cf69115acc79e28464d3ac9093199b18a046a95b879"));
        QCOMPARE(instance.value(QStringLiteral("owner_id")).toString(), QStringLiteral("bus.demo"));
        const auto decoded = aimora::studio::shell::decodeDrawingScene(scenePayload, Qt::black);
        QVERIFY2(decoded.scene != nullptr, qPrintable(decoded.error));
        QCOMPARE(decoded.scene->symbolGeometries().size(), 1);
        QCOMPARE(decoded.scene->symbolInstances().size(), 1);

        const QJsonArray transformValues = instance.value(QStringLiteral("transform")).toArray();
        QCOMPARE(transformValues.size(), 6);
        const QTransform transform{transformValues[0].toDouble(),
                                   transformValues[1].toDouble(),
                                   transformValues[2].toDouble(),
                                   transformValues[3].toDouble(),
                                   transformValues[4].toDouble(),
                                   transformValues[5].toDouble()};
        std::optional<QLineF> longestLine;
        for (const auto& primitiveValue : geometry.value(QStringLiteral("primitives")).toArray()) {
            const QJsonObject primitive = primitiveValue.toObject();
            const QJsonArray points = primitive.value(QStringLiteral("points")).toArray();
            if (primitive.value(QStringLiteral("kind")).toString() != QStringLiteral("line") ||
                points.size() != 2) {
                continue;
            }
            const QJsonArray first = points[0].toArray();
            const QJsonArray second = points[1].toArray();
            if (first.size() != 2 || second.size() != 2) {
                continue;
            }
            const QLineF line{transform.map(QPointF{first[0].toDouble(), first[1].toDouble()}),
                              transform.map(QPointF{second[0].toDouble(), second[1].toDouble()})};
            if (!longestLine || line.length() > longestLine->length()) {
                longestLine = line;
            }
        }
        QVERIFY(longestLine.has_value());
        QVERIFY(longestLine->length() > 0.0);
        const QPointF midpoint = longestLine->pointAt(0.5);
        const QPointF normal{-longestLine->dy() / longestLine->length(),
                             longestLine->dx() / longestLine->length()};
        const QPointF nearSymbol = midpoint + normal * 2.5;
        aimora::studio::shell::DrawingWorkspace workspace;
        workspace.resize(640, 480);
        workspace.setScene(decoded.scene);
        workspace.setGridSnapEnabled(false);
        workspace.setSegmentSnapKind(aimora::studio::commands::SnapKind::Nearest);
        QVector<aimora::studio::commands::CanonicalEditRequest> edits;
        workspace.setCanonicalEditHandler([&edits](const auto& edit) {
            edits.append(edit);
            return true;
        });
        workspace.show();
        QCoreApplication::processEvents();
        QVERIFY(workspace.executeCommandText(QStringView{u"l"}));
        QVERIFY(workspace.executeCommandText(QStringView{u"100,100"}));
        auto* surface = workspace.interactionSurface();
        const QPoint pixel =
            workspace.precisionViewport().pixelPoint(nearSymbol, surface->size()).toPoint();
        QTest::mouseMove(surface, pixel);
        QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, pixel);
        if (edits.isEmpty()) {
            QVERIFY(workspace.executeCommandText(QStringView{}));
        }
        QCOMPARE(edits.size(), 1);
        QCOMPARE(edits.first().points.size(), 2);
        QVERIFY((QLineF{edits.first().points.last(), nearSymbol}.length() > 0.5));
        workspace.setScene(decoded.scene);
        workspace.setSemanticItemIds(decoded.ownerIds);
        workspace.setObjectSnapEnabled(false);
        workspace.setSegmentSnapKind(aimora::studio::commands::SnapKind::None);
        workspace.setOrthoEnabled(false);
        workspace.setPolarEnabled(false);
        workspace.setCanonicalEditConfirmationRequired(true);
        edits.clear();
        QCOMPARE(workspace.selection().size(), qsizetype{0});
        const QPoint originPixel =
            workspace.precisionViewport().pixelPoint(midpoint, surface->size()).toPoint();
        const QPoint destinationPixel = originPixel + QPoint{40, 30};
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, originPixel);
        QTest::mouseMove(surface, destinationPixel);
        QCOMPARE(edits.size(), qsizetype{0});
        QCOMPARE(workspace.sceneSurface()->scene(), decoded.scene);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, destinationPixel);
        QCOMPARE(edits.size(), qsizetype{1});
        QCOMPARE(edits.first().commandId, QStringLiteral("modify.move"));
        QCOMPARE(edits.first().semanticIds, QStringList{QStringLiteral("bus.demo")});
        QJsonValue revision = result.value(QStringLiteral("revision"));
        QJsonObject received;
        int serial = 0;
        const auto send = [&](Method method, const QJsonObject& parameters) {
            received = {};
            responses.clear();
            const QString id = client->sendRequest(method, parameters);
            QVERIFY(!id.isEmpty());
            QTRY_COMPARE_WITH_TIMEOUT(responses.count(), 1, 120000);
            const auto row = responses.first();
            QCOMPARE(row[0].toString(), id);
            QVERIFY2(row[1].toBool(),
                     qPrintable(row[3].toString() + QStringLiteral(": ") + row[4].toString()));
            received = qvariant_cast<QJsonObject>(row[2]);
        };
        const auto commit = [&](const QString& operation,
                                const QJsonArray& points,
                                const QJsonArray& owners,
                                const QJsonObject& attributes) {
            send(
                Method::SemanticCommit,
                {{QStringLiteral("project_id"), result.value(QStringLiteral("project_id"))},
                 {QStringLiteral("base_revision"), revision},
                 {QStringLiteral("transaction_id"), QStringLiteral("symbol-edit-%1").arg(++serial)},
                 {QStringLiteral("operation"), operation},
                 {QStringLiteral("points"), points},
                 {QStringLiteral("semantic_ids"), owners},
                 {QStringLiteral("attributes"), attributes}});
            revision = received.value(QStringLiteral("revision"));
        };
        QJsonArray movePoints;
        for (const auto& point : edits.first().points) {
            movePoints.append(QJsonArray{point.x(), point.y()});
        }
        commit(edits.first().commandId,
               movePoints,
               QJsonArray{QStringLiteral("bus.demo")},
               edits.first().attributes);
        QCOMPARE(received.value(QStringLiteral("status")).toString(), QStringLiteral("accepted"));
        const auto movedScene = received.value(QStringLiteral("drawing_scene")).toObject();
        const auto movedInstance =
            movedScene.value(QStringLiteral("symbol_instances")).toArray().first().toObject();
        QCOMPARE(movedInstance.value(QStringLiteral("owner_id")),
                 instance.value(QStringLiteral("owner_id")));
        QCOMPARE(movedInstance.value(QStringLiteral("projection_id")),
                 instance.value(QStringLiteral("projection_id")));
        const auto movedTransform = movedInstance.value(QStringLiteral("transform")).toArray();
        QCOMPARE(movedTransform[4].toDouble(), transformValues[4].toDouble() + 40.0);
        QCOMPARE(movedTransform[5].toDouble(), transformValues[5].toDouble() + 30.0);
        workspace.resolveCanonicalEdit(true);
        commit(QStringLiteral("edit.undo"), {}, {}, {});
        QCOMPARE(received.value(QStringLiteral("drawing_scene")).toObject(), scenePayload);
        commit(QStringLiteral("edit.redo"), {}, {}, {});
        QCOMPARE(received.value(QStringLiteral("drawing_scene")).toObject(), movedScene);
        send(Method::ProjectSave,
             {{QStringLiteral("project_id"), result.value(QStringLiteral("project_id"))},
              {QStringLiteral("base_revision"), revision}});
        QVERIFY(received.value(QStringLiteral("saved")).toBool());
        send(Method::ProjectOpen,
             {{QStringLiteral("path"), projectPath},
              {QStringLiteral("mode"), QStringLiteral("drafting")}});
        QCOMPARE(received.value(QStringLiteral("drawing_scene")).toObject(), movedScene);
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
    }

    void initTestCase() {
#ifdef Q_OS_WIN
        if (QGuiApplication::platformName() == QStringLiteral("offscreen")) {
            QVERIFY(QFontDatabase::families().contains(QStringLiteral("Segoe UI")));
            QApplication::setFont(QFont{QStringLiteral("Segoe UI"), 10});
            QCOMPARE(QFontInfo{QApplication::font()}.family(), QStringLiteral("Segoe UI"));
        }
#endif
    }

    void canonicalDrawingCommitsSavesAndReopensThroughNativeTransport() {
        // QtTest retry/assert helpers trigger a false positive in Qt's internal QPointer cleanup.
        // NOLINTBEGIN(clang-analyzer-cplusplus.NewDelete)
        const QString julia = qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE");
        const QString serviceProject = qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT");
        const QString fixtureScript = qEnvironmentVariable("AIMORA_NATIVE_DRAWING_FIXTURE");
        QVERIFY2(!julia.isEmpty() && QFileInfo::exists(serviceProject) &&
                     QFileInfo::exists(fixtureScript),
                 "Real Julia integration requires explicit executable, service project, and "
                 "fixture paths.");
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString drawingPath =
            QDir{root.path()}.filePath(QStringLiteral("native.aimora.yaml"));
        QDir projectDirectory{QFileInfo{fixtureScript}.absolutePath()};
        QVERIFY(projectDirectory.cdUp());

        QProcess fixture;
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("JULIA_NUM_THREADS"), QStringLiteral("1"));
        environment.insert(QStringLiteral("OPENBLAS_NUM_THREADS"), QStringLiteral("1"));
        fixture.setProcessEnvironment(environment);
        QSignalSpy fixtureFinished{&fixture,
                                   qOverload<int, QProcess::ExitStatus>(&QProcess::finished)};
        fixture.start(julia,
                      QStringList{QStringLiteral("--startup-file=no"),
                                  QStringLiteral("--project=") + projectDirectory.absolutePath(),
                                  fixtureScript,
                                  drawingPath});
        QTRY_COMPARE_WITH_TIMEOUT(fixtureFinished.count(), 1, 120000);
        const QByteArray fixtureErrors = fixture.readAllStandardError();
        QVERIFY2(fixture.exitStatus() == QProcess::NormalExit && fixture.exitCode() == 0,
                 fixtureErrors.constData());
        QFile drawing{drawingPath};
        QVERIFY(drawing.open(QIODevice::ReadOnly));
        const QByteArray originalBytes = drawing.readAll();
        drawing.close();
        QVERIFY(!originalBytes.isEmpty());

        ServiceLaunchConfiguration configuration;
        configuration.program = julia;
        configuration.programArguments =
            QStringList{QStringLiteral("--startup-file=no"),
                        QStringLiteral("--threads=1"),
                        QStringLiteral("--project=") + serviceProject,
                        QDir{serviceProject}.filePath(QStringLiteral("bin/aimora-service.jl"))};
        configuration.allowedRoots = QStringList{root.path()};
        configuration.startupTimeoutMs = 120000;
        configuration.shutdownTimeoutMs = 10000;
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess process{configuration};
        process.start();
        QTRY_VERIFY_WITH_TIMEOUT(process.state() == ServiceProcess::State::Ready ||
                                     process.state() == ServiceProcess::State::Failed,
                                 120000);
        QVERIFY2(
            process.state() == ServiceProcess::State::Ready,
            qPrintable(process.failureCode() + QStringLiteral(": ") + process.failureMessage()));
        ServiceClient* client = process.client();
        if (client == nullptr) {
            QFAIL("Missing required test object: client");
        }
        QVERIFY(client->capabilities().contains(QStringLiteral("project.save")));
        QSignalSpy responses{client, &ServiceClient::responseReceived};
        QSignalSpy responseFailures{client, &ServiceClient::responseFailureDetailsReceived};
        const QString request =
            client->sendRequest(Method::ProjectOpen,
                                QJsonObject{{QStringLiteral("path"), drawingPath},
                                            {QStringLiteral("mode"), QStringLiteral("drafting")}});
        QVERIFY(!request.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(responses.count(), 1, 120000);
        const QList<QVariant> response = responses.at(0);
        QCOMPARE(response.at(0).toString(), request);
        QVERIFY2(response.at(1).toBool(),
                 qPrintable(response.at(3).toString() + QStringLiteral(": ") +
                            response.at(4).toString()));
        const QJsonObject result = qvariant_cast<QJsonObject>(response.at(2));
        QVERIFY(!result.isEmpty());
        const QString projectId = result.value(QStringLiteral("project_id")).toString();
        const QString baseRevision = result.value(QStringLiteral("revision")).toString();
        QVERIFY(!projectId.isEmpty());
        QVERIFY(!baseRevision.isEmpty());
        QVERIFY(result.value(QStringLiteral("can_save")).toBool());
        QVERIFY(!result.value(QStringLiteral("modified")).toBool());
        QVERIFY(drawing.open(QIODevice::ReadOnly));
        QCOMPARE(drawing.readAll(), originalBytes);
        drawing.close();

        const auto semanticMethod =
            aimora::studio::protocol::generated::parseMethod(QStringView{u"semantic.commit"});
        QVERIFY(semanticMethod.has_value());
        responses.clear();
        const QString editRequest = client->sendRequest(
            *semanticMethod,
            QJsonObject{
                {QStringLiteral("project_id"), projectId},
                {QStringLiteral("base_revision"), baseRevision},
                {QStringLiteral("transaction_id"), QStringLiteral("native-drawing-line")},
                {QStringLiteral("operation"), QStringLiteral("draw.line")},
                {QStringLiteral("semantic_ids"), QJsonArray{}},
                {QStringLiteral("points"),
                 QJsonArray{QJsonValue{QJsonArray{10, 20}}, QJsonValue{QJsonArray{30, 40}}}},
                {QStringLiteral("attributes"), QJsonObject{}}});
        QVERIFY(!editRequest.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(responses.count(), 1, 120000);
        const QList<QVariant> editResponse = responses.at(0);
        QCOMPARE(editResponse.at(0).toString(), editRequest);
        QVERIFY2(editResponse.at(1).toBool(),
                 qPrintable(editResponse.at(3).toString() + QStringLiteral(": ") +
                            editResponse.at(4).toString()));
        const QJsonObject editResult = qvariant_cast<QJsonObject>(editResponse.at(2));
        QCOMPARE(editResult.value(QStringLiteral("status")).toString(), QStringLiteral("accepted"));
        QString committedRevision = editResult.value(QStringLiteral("revision")).toString();
        QVERIFY(!committedRevision.isEmpty());
        QVERIFY(committedRevision != baseRevision);
        QJsonObject committedScene = editResult.value(QStringLiteral("drawing_scene")).toObject();
        QCOMPARE(committedScene.value(QStringLiteral("items")).toArray().size(), 1);

        const QJsonArray lineOwners =
            editResult.value(QStringLiteral("changed_owner_ids")).toArray();
        QCOMPARE(lineOwners.size(), 1);
        const QString lineOwner = lineOwners.at(0).toString();
        QVERIFY(!lineOwner.isEmpty());
        struct DraftingStep final {
            QString operation;
            QJsonArray points;
            QJsonObject attributes;
            qsizetype expectedItems;
        };
        const std::array<DraftingStep, 8> draftingSteps{{
            {QStringLiteral("draw.circle"),
             QJsonArray{QJsonValue{QJsonArray{100, 100}}, QJsonValue{QJsonArray{110, 100}}},
             {},
             2},
            {QStringLiteral("draw.rectangle"),
             QJsonArray{QJsonValue{QJsonArray{0, 0}}, QJsonValue{QJsonArray{20, 10}}},
             {},
             3},
            {QStringLiteral("draw.polyline"),
             QJsonArray{QJsonValue{QJsonArray{0, 0}},
                        QJsonValue{QJsonArray{5, 0}},
                        QJsonValue{QJsonArray{5, 5}}},
             {},
             4},
            {QStringLiteral("draw.text"),
             QJsonArray{QJsonValue{QJsonArray{3, 4}}},
             QJsonObject{{QStringLiteral("text"), QStringLiteral("Main bus")}},
             5},
            {QStringLiteral("modify.copy"),
             QJsonArray{QJsonValue{QJsonArray{0, 0}}, QJsonValue{QJsonArray{10, 0}}},
             {},
             6},
            {QStringLiteral("modify.move"),
             QJsonArray{QJsonValue{QJsonArray{0, 0}}, QJsonValue{QJsonArray{10, 10}}},
             {},
             6},
            {QStringLiteral("modify.scale"),
             QJsonArray{QJsonValue{QJsonArray{0, 0}}},
             QJsonObject{{QStringLiteral("factor"), QStringLiteral("2")}},
             6},
            {QStringLiteral("modify.erase"), {}, {}, 5},
        }};
        QString copiedOwner;
        qsizetype stepIndex = 0;
        for (const DraftingStep& step : draftingSteps) {
            QJsonArray targets;
            if (step.operation == QStringLiteral("modify.copy")) {
                targets.append(lineOwner);
            } else if (step.operation.startsWith(QStringLiteral("modify."))) {
                QVERIFY(!copiedOwner.isEmpty());
                targets.append(copiedOwner);
            }
            responses.clear();
            const QString stepRequest = client->sendRequest(
                *semanticMethod,
                QJsonObject{{QStringLiteral("project_id"), projectId},
                            {QStringLiteral("base_revision"), committedRevision},
                            {QStringLiteral("transaction_id"),
                             QStringLiteral("native-drawing-step-%1").arg(++stepIndex)},
                            {QStringLiteral("operation"), step.operation},
                            {QStringLiteral("semantic_ids"), targets},
                            {QStringLiteral("points"), step.points},
                            {QStringLiteral("attributes"), step.attributes}});
            QVERIFY(!stepRequest.isEmpty());
            QTRY_COMPARE_WITH_TIMEOUT(responses.count(), 1, 120000);
            const QList<QVariant> stepResponse = responses.at(0);
            QCOMPARE(stepResponse.at(0).toString(), stepRequest);
            QVERIFY2(stepResponse.at(1).toBool(),
                     qPrintable(step.operation + QStringLiteral(": ") +
                                stepResponse.at(3).toString() + QStringLiteral(": ") +
                                stepResponse.at(4).toString()));
            const QJsonObject stepResult = qvariant_cast<QJsonObject>(stepResponse.at(2));
            QCOMPARE(stepResult.value(QStringLiteral("status")).toString(),
                     QStringLiteral("accepted"));
            const QString nextRevision = stepResult.value(QStringLiteral("revision")).toString();
            QVERIFY(!nextRevision.isEmpty());
            QVERIFY(nextRevision != committedRevision);
            committedRevision = nextRevision;
            committedScene = stepResult.value(QStringLiteral("drawing_scene")).toObject();
            QCOMPARE(committedScene.value(QStringLiteral("items")).toArray().size(),
                     step.expectedItems);
            if (step.operation == QStringLiteral("modify.copy")) {
                const QJsonArray copiedOwners =
                    stepResult.value(QStringLiteral("changed_owner_ids")).toArray();
                QCOMPARE(copiedOwners.size(), 1);
                copiedOwner = copiedOwners.at(0).toString();
                QVERIFY(!copiedOwner.isEmpty());
                QVERIFY(copiedOwner != lineOwner);
            }
        }

        responses.clear();
        const QString staleSave =
            client->sendRequest(Method::ProjectSave,
                                QJsonObject{{QStringLiteral("project_id"), projectId},
                                            {QStringLiteral("base_revision"), baseRevision}});
        QVERIFY(!staleSave.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(responses.count(), 1, 120000);
        QCOMPARE(responses.at(0).at(0).toString(), staleSave);
        QVERIFY(!responses.at(0).at(1).toBool());
        QCOMPARE(responses.at(0).at(3).toString(), QStringLiteral("REVISION_CONFLICT"));
        QVERIFY(drawing.open(QIODevice::ReadOnly));
        QCOMPARE(drawing.readAll(), originalBytes);
        drawing.close();

        responses.clear();
        const QString saveRequest =
            client->sendRequest(Method::ProjectSave,
                                QJsonObject{{QStringLiteral("project_id"), projectId},
                                            {QStringLiteral("base_revision"), committedRevision}});
        QVERIFY(!saveRequest.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(responses.count(), 1, 120000);
        const QList<QVariant> saveResponse = responses.at(0);
        QCOMPARE(saveResponse.at(0).toString(), saveRequest);
        QVERIFY2(saveResponse.at(1).toBool(),
                 qPrintable(saveResponse.at(3).toString() + QStringLiteral(": ") +
                            saveResponse.at(4).toString()));
        const QJsonObject saveResult = qvariant_cast<QJsonObject>(saveResponse.at(2));
        QVERIFY(saveResult.value(QStringLiteral("saved")).toBool());
        QVERIFY(!saveResult.value(QStringLiteral("modified")).toBool());
        QCOMPARE(saveResult.value(QStringLiteral("revision")).toString(), committedRevision);
        QVERIFY(drawing.open(QIODevice::ReadOnly));
        QByteArray savedBytes = drawing.readAll();
        drawing.close();
        QVERIFY(!savedBytes.isEmpty());
        QVERIFY(savedBytes != originalBytes);
        {
            QSettings settings{QDir{root.path()}.filePath(QStringLiteral("studio.ini")),
                               QSettings::IniFormat};
            aimora::studio::themes::ThemeSettings themeSettings{settings};
            aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
            aimora::studio::shell::StudioMainWindow window{themeController, settings};
            window.bindProjectService(client);
            QVERIFY(window.openDrawingProject(drawingPath));
            QAction* saveAction = window.commandAction(QStringView{u"file.save"});
            QVERIFY(saveAction != nullptr);
            QTRY_VERIFY_WITH_TIMEOUT(saveAction->isEnabled(), 120000);
            QVERIFY(!window.isWindowModified());
            QLineEdit* commandLine =
                window.findChild<QLineEdit*>(QStringLiteral("aimora.command-line"));
            QVERIFY(commandLine != nullptr);
            for (QWidget* ancestor = commandLine->parentWidget(); ancestor != nullptr;
                 ancestor = ancestor->parentWidget()) {
                if (auto* dock = qobject_cast<QDockWidget*>(ancestor)) {
                    dock->show();
                    break;
                }
            }
            window.show();
            window.activateWindow();
            QTRY_VERIFY(window.isActiveWindow());
            commandLine->setFocus();
            responses.clear();
            for (const QString& input : {QStringLiteral("l"),
                                         QStringLiteral("0.1000000000000000000000000000000001,50"),
                                         QStringLiteral("@0.2,20")}) {
                // QtTest's key helper owns a QPointer whose weak cleanup triggers a false positive.
                // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDelete)
                QTest::keyClicks(commandLine, input);
                QTest::keyClick(commandLine, Qt::Key_Return);
            }
            QTest::keyClick(commandLine, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(window.isWindowModified(), 120000);
            QJsonObject guiEditResult;
            for (const QList<QVariant>& received : responses) {
                const QJsonObject candidate = qvariant_cast<QJsonObject>(received.at(2));
                if (received.at(1).toBool() &&
                    candidate.value(QStringLiteral("status")).toString() ==
                        QStringLiteral("accepted")) {
                    guiEditResult = candidate;
                }
            }
            QVERIFY(!guiEditResult.isEmpty());
            committedScene = guiEditResult.value(QStringLiteral("drawing_scene")).toObject();
            QCOMPARE(committedScene.value(QStringLiteral("items")).toArray().size(), 6);
            const QString beforeMove = window.semanticRevision();
            responses.clear();
            for (const QString& input : {QStringLiteral("selectall"),
                                         QStringLiteral("m"),
                                         QStringLiteral("0,0"),
                                         QStringLiteral("@10,0")}) {
                QTest::keyClicks(commandLine, input);
                QTest::keyClick(commandLine, Qt::Key_Return);
            }
            QTest::keyClick(commandLine, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeMove, 120000);
            QJsonObject guiMoveResult;
            for (const QList<QVariant>& received : responses) {
                const QJsonObject candidate = qvariant_cast<QJsonObject>(received.at(2));
                if (received.at(1).toBool() &&
                    candidate.value(QStringLiteral("status")).toString() ==
                        QStringLiteral("accepted")) {
                    guiMoveResult = candidate;
                }
            }
            QVERIFY(!guiMoveResult.isEmpty());
            QCOMPARE(guiMoveResult.value(QStringLiteral("changed_owner_ids")).toArray().size(), 6);
            committedScene = guiMoveResult.value(QStringLiteral("drawing_scene")).toObject();
            QCOMPARE(committedScene.value(QStringLiteral("items")).toArray().size(), 6);

            QTest::keyClick(commandLine, Qt::Key_Escape);
            QAction* arcAction = window.commandAction(QStringView{u"draw.arc"});
            QVERIFY(arcAction != nullptr);
            QVERIFY(arcAction->isEnabled());
            QVERIFY(!arcAction->statusTip().isEmpty());
            arcAction->trigger();
            commandLine->setFocus();
            const QString beforeArc = window.semanticRevision();
            responses.clear();
            for (const QString& input :
                 {QStringLiteral("50,0"), QStringLiteral("51,0"), QStringLiteral("52,0")}) {
                QTest::keyClicks(commandLine, input);
                QTest::keyClick(commandLine, Qt::Key_Return);
            }
            QTest::keyClick(commandLine, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(!responses.isEmpty(), 120000);
            QCOMPARE(window.semanticRevision(), beforeArc);
            QVERIFY(!responses.last().at(1).toBool());
            QCOMPARE(responses.last().at(3).toString(), QStringLiteral("SEMANTIC_EDIT_REJECTED"));

            responses.clear();
            for (const QString& input : {QStringLiteral("u"), QStringLiteral("@0,1")}) {
                QTest::keyClicks(commandLine, input);
                QTest::keyClick(commandLine, Qt::Key_Return);
            }
            QTest::keyClick(commandLine, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeArc, 120000);
            QVERIFY(!responses.isEmpty());
            const QJsonObject acceptedArc = qvariant_cast<QJsonObject>(responses.last().at(2));
            QCOMPARE(acceptedArc.value(QStringLiteral("status")).toString(),
                     QStringLiteral("accepted"));
            const QJsonArray arcOwners =
                acceptedArc.value(QStringLiteral("changed_owner_ids")).toArray();
            QCOMPARE(arcOwners.size(), 1);
            committedScene = acceptedArc.value(QStringLiteral("drawing_scene")).toObject();
            const QJsonArray arcSceneItems =
                committedScene.value(QStringLiteral("items")).toArray();
            QCOMPARE(arcSceneItems.size(), 7);
            QJsonObject arcItem;
            for (const auto& item : arcSceneItems) {
                const QJsonObject candidate = item.toObject();
                if (candidate.value(QStringLiteral("owner_id")) == arcOwners.first()) {
                    arcItem = candidate;
                }
            }
            QVERIFY(!arcItem.isEmpty());
            QCOMPARE(arcItem.value(QStringLiteral("kind")).toString(), QStringLiteral("polyline"));
            const QJsonArray arcPoints = arcItem.value(QStringLiteral("points")).toArray();
            QVERIFY(arcPoints.size() > 3);
            QCOMPARE(arcPoints.first().toArray(), (QJsonArray{50, 0}));
            QCOMPARE(arcPoints.last().toArray(), (QJsonArray{51, 1}));
            QVERIFY(arcPoints.contains(QJsonValue{QJsonArray{51, 0}}));
            QAction* ellipseAction = window.commandAction(QStringView{u"draw.ellipse"});
            QVERIFY(ellipseAction != nullptr);
            QVERIFY(ellipseAction->isEnabled());
            QVERIFY(!ellipseAction->statusTip().isEmpty());
            ellipseAction->trigger();
            commandLine->setFocus();
            const QString beforeEllipse = window.semanticRevision();
            responses.clear();
            for (const QString& input : {QStringLiteral("80,20"), QStringLiteral("@8,4")}) {
                QTest::keyClicks(commandLine, input);
                QTest::keyClick(commandLine, Qt::Key_Return);
            }
            QTest::keyClick(commandLine, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeEllipse, 120000);
            QVERIFY(!responses.isEmpty());
            QVERIFY2(responses.last().at(1).toBool(),
                     qPrintable(responses.last().at(4).toString()));
            const QJsonObject acceptedEllipse = qvariant_cast<QJsonObject>(responses.last().at(2));
            QCOMPARE(acceptedEllipse.value(QStringLiteral("status")).toString(),
                     QStringLiteral("accepted"));
            const QJsonArray ellipseOwners =
                acceptedEllipse.value(QStringLiteral("changed_owner_ids")).toArray();
            QCOMPARE(ellipseOwners.size(), 1);
            committedScene = acceptedEllipse.value(QStringLiteral("drawing_scene")).toObject();
            const QJsonArray ellipseSceneItems =
                committedScene.value(QStringLiteral("items")).toArray();
            QCOMPARE(ellipseSceneItems.size(), 8);
            QJsonObject ellipseItem;
            for (const auto& item : ellipseSceneItems) {
                const QJsonObject candidate = item.toObject();
                if (candidate.value(QStringLiteral("owner_id")) == ellipseOwners.first()) {
                    ellipseItem = candidate;
                }
            }
            QVERIFY(!ellipseItem.isEmpty());
            QCOMPARE(ellipseItem.value(QStringLiteral("kind")).toString(),
                     QStringLiteral("polyline"));
            const QJsonArray ellipsePoints = ellipseItem.value(QStringLiteral("points")).toArray();
            QCOMPARE(ellipsePoints.size(), 129);
            QCOMPARE(ellipsePoints.first().toArray(), (QJsonArray{88, 22}));
            QCOMPARE(ellipsePoints.first(), ellipsePoints.last());
            for (const auto& point : ellipsePoints) {
                const QJsonArray coordinates = point.toArray();
                QCOMPARE(coordinates.size(), 2);
                const double x = (coordinates.at(0).toDouble() - 84) / 4;
                const double y = (coordinates.at(1).toDouble() - 22) / 2;
                QVERIFY(qAbs(x * x + y * y - 1) < 1e-12);
            }
            QAction* rotationAction = window.commandAction(QStringView{u"modify.rotate_quarter"});
            QVERIFY(rotationAction != nullptr);
            QVERIFY(rotationAction->isEnabled());
            const QJsonObject beforeRotationScene = committedScene;
            for (int turn = 0; turn < 4; ++turn) {
                const QString beforeRotationRevision = window.semanticRevision();
                responses.clear();
                QTest::keyClicks(commandLine, "selectall");
                QTest::keyClick(commandLine, Qt::Key_Return);
                rotationAction->trigger();
                commandLine->setFocus();
                QTest::keyClicks(commandLine, "1.25,-2.5");
                QTest::keyClick(commandLine, Qt::Key_Return);
                QTest::keyClick(commandLine, Qt::Key_Return);
                QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeRotationRevision,
                                         120000);
                QVERIFY(!responses.isEmpty());
                QVERIFY2(responses.last().at(1).toBool(),
                         qPrintable(responses.last().at(4).toString()));
                const QJsonObject rotated = qvariant_cast<QJsonObject>(responses.last().at(2));
                QCOMPARE(rotated.value(QStringLiteral("status")).toString(),
                         QStringLiteral("accepted"));
                QCOMPARE(rotated.value(QStringLiteral("changed_owner_ids")).toArray().size(), 8);
                committedScene = rotated.value(QStringLiteral("drawing_scene")).toObject();
                QCOMPARE(committedScene.value(QStringLiteral("items")).toArray().size(), 8);
                if (turn < 3) {
                    QVERIFY(committedScene != beforeRotationScene);
                } else {
                    QCOMPARE(committedScene, beforeRotationScene);
                }
            }
            QAction* undoAction = window.commandAction(QStringView{u"edit.undo"});
            QAction* redoAction = window.commandAction(QStringView{u"edit.redo"});
            QVERIFY(undoAction != nullptr);
            QVERIFY(redoAction != nullptr);
            QVERIFY(undoAction->isEnabled());
            QVERIFY(!redoAction->isEnabled());
            const QJsonObject beforeHistoryScene = committedScene;
            const QString beforeUndoRevision = window.semanticRevision();
            responses.clear();
            QTest::keySequence(&window, QKeySequence{QKeySequence::Undo});
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeUndoRevision, 120000);
            QVERIFY(!responses.isEmpty());
            QVERIFY2(responses.last().at(1).toBool(),
                     qPrintable(responses.last().at(4).toString()));
            const QJsonObject undoneDrawing = qvariant_cast<QJsonObject>(responses.last().at(2));
            QCOMPARE(undoneDrawing.value(QStringLiteral("status")).toString(),
                     QStringLiteral("accepted"));
            QVERIFY(undoneDrawing.value(QStringLiteral("drawing_scene")).toObject() !=
                    beforeHistoryScene);
            QCOMPARE(undoneDrawing.value(QStringLiteral("changed_owner_ids")).toArray().size(), 8);
            QVERIFY(redoAction->isEnabled());
            const QString beforeRedoRevision = window.semanticRevision();
            responses.clear();
            redoAction->trigger();
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeRedoRevision, 120000);
            QVERIFY(!responses.isEmpty());
            QVERIFY2(responses.last().at(1).toBool(),
                     qPrintable(responses.last().at(4).toString()));
            const QJsonObject redoneDrawing = qvariant_cast<QJsonObject>(responses.last().at(2));
            QCOMPARE(redoneDrawing.value(QStringLiteral("status")).toString(),
                     QStringLiteral("accepted"));
            committedScene = redoneDrawing.value(QStringLiteral("drawing_scene")).toObject();
            QCOMPARE(committedScene, beforeHistoryScene);
            QVERIFY(undoAction->isEnabled());
            QVERIFY(!redoAction->isEnabled());
            const QString beforeBranchUndo = window.semanticRevision();
            responses.clear();
            undoAction->trigger();
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeBranchUndo, 120000);
            QVERIFY(redoAction->isEnabled());
            const QString beforeBranchEdit = window.semanticRevision();
            responses.clear();
            commandLine->setFocus();
            for (const QString& input : {QStringLiteral("selectall"),
                                         QStringLiteral("r90"),
                                         QStringLiteral("1.25,-2.5")}) {
                QTest::keyClicks(commandLine, input);
                QTest::keyClick(commandLine, Qt::Key_Return);
            }
            QTest::keyClick(commandLine, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeBranchEdit, 120000);
            QVERIFY(!responses.isEmpty());
            QVERIFY2(responses.last().at(1).toBool(),
                     qPrintable(responses.last().at(4).toString()));
            const QJsonObject branchedDrawing = qvariant_cast<QJsonObject>(responses.last().at(2));
            QCOMPARE(branchedDrawing.value(QStringLiteral("status")).toString(),
                     QStringLiteral("accepted"));
            committedScene = branchedDrawing.value(QStringLiteral("drawing_scene")).toObject();
            QCOMPARE(committedScene, beforeRotationScene);
            QVERIFY(undoAction->isEnabled());
            QVERIFY(!redoAction->isEnabled());
            const QJsonObject beforeMirrorScene = committedScene;
            for (const QString& alias : {QStringLiteral("miv"), QStringLiteral("mih")}) {
                const QString commandId = alias == QStringLiteral("miv")
                                              ? QStringLiteral("modify.mirror_vertical")
                                              : QStringLiteral("modify.mirror_horizontal");
                QAction* mirrorAction = window.commandAction(QStringView{commandId});
                QVERIFY(mirrorAction != nullptr);
                QVERIFY(mirrorAction->isEnabled());
                for (int reflection = 0; reflection < 2; ++reflection) {
                    const QString beforeMirrorRevision = window.semanticRevision();
                    responses.clear();
                    for (const QString& input :
                         {QStringLiteral("selectall"), alias, QStringLiteral("0,0")}) {
                        QTest::keyClicks(commandLine, input);
                        QTest::keyClick(commandLine, Qt::Key_Return);
                    }
                    QTest::keyClick(commandLine, Qt::Key_Return);
                    QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != beforeMirrorRevision,
                                             120000);
                    QVERIFY(!responses.isEmpty());
                    QVERIFY2(responses.last().at(1).toBool(),
                             qPrintable(responses.last().at(4).toString()));
                    const QJsonObject mirrored = qvariant_cast<QJsonObject>(responses.last().at(2));
                    QCOMPARE(mirrored.value(QStringLiteral("status")).toString(),
                             QStringLiteral("accepted"));
                    QCOMPARE(mirrored.value(QStringLiteral("changed_owner_ids")).toArray().size(),
                             8);
                    committedScene = mirrored.value(QStringLiteral("drawing_scene")).toObject();
                    QCOMPARE(committedScene.value(QStringLiteral("items")).toArray().size(), 8);
                    if (reflection == 0) {
                        QVERIFY(committedScene != beforeMirrorScene);
                    } else {
                        QCOMPARE(committedScene, beforeMirrorScene);
                    }
                }
            }
            QTest::keyClick(commandLine, Qt::Key_S, Qt::ControlModifier);
            QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified(), 120000);
            const QString savedContentRevision = window.semanticRevision();
            responses.clear();
            responseFailures.clear();
            QTest::keyClicks(commandLine, "selectall");
            QTest::keyClick(commandLine, Qt::Key_Return);
            QAction* angleRotationAction = window.commandAction(QStringView{u"modify.rotate"});
            QVERIFY(angleRotationAction != nullptr);
            QVERIFY(angleRotationAction->isEnabled());
            angleRotationAction->trigger();
            commandLine->setFocus();
            QTest::keyClicks(commandLine, "1.25,-2.5");
            QTest::keyClick(commandLine, Qt::Key_Return);
            QTest::keyClicks(commandLine, "-45");
            QTest::keyClick(commandLine, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != savedContentRevision, 120000);
            QVERIFY(window.isWindowModified());
            QVERIFY(!responses.isEmpty());
            const QJsonObject angleRotationResponse =
                qvariant_cast<QJsonObject>(responses.last().at(2));
            const QJsonObject angleRotationFailure =
                responseFailures.isEmpty()
                    ? QJsonObject{}
                    : qvariant_cast<QJsonObject>(responseFailures.last().at(1));
            QVERIFY2(responses.last().at(1).toBool(),
                     qPrintable(QString::fromUtf8(
                         QJsonDocument{angleRotationFailure}.toJson(QJsonDocument::Compact))));
            QCOMPARE(angleRotationResponse.value(QStringLiteral("status")).toString(),
                     QStringLiteral("accepted"));
            QCOMPARE(
                angleRotationResponse.value(QStringLiteral("changed_owner_ids")).toArray().size(),
                8);
            const QJsonObject rotatedSavedContent =
                angleRotationResponse.value(QStringLiteral("drawing_scene")).toObject();
            QCOMPARE(rotatedSavedContent.value(QStringLiteral("items")).toArray().size(), 8);
            QVERIFY(rotatedSavedContent != committedScene);
            const QString modifiedContentRevision = window.semanticRevision();
            responses.clear();
            undoAction->trigger();
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != modifiedContentRevision, 120000);
            QVERIFY(!window.isWindowModified());
            QVERIFY(redoAction->isEnabled());
            QVERIFY(!responses.isEmpty());
            const QJsonObject restoredSavedDrawing =
                qvariant_cast<QJsonObject>(responses.last().at(2));
            QCOMPARE(restoredSavedDrawing.value(QStringLiteral("status")).toString(),
                     QStringLiteral("accepted"));
            QCOMPARE(restoredSavedDrawing.value(QStringLiteral("drawing_scene")).toObject(),
                     committedScene);
            const QString artifactDirectory =
                qEnvironmentVariable("AIMORA_NATIVE_GUI_ARTIFACT_DIR");
            if (!artifactDirectory.isEmpty()) {
                QTest::keyClicks(commandLine, "ze");
                QTest::keyClick(commandLine, Qt::Key_Return);
                QVERIFY(commandLine->text().isEmpty());
                QVERIFY(QDir{}.mkpath(artifactDirectory));
                QVERIFY(window.grab().save(
                    QDir{artifactDirectory}.filePath(QStringLiteral("drafting-window.png"))));
            }
            QVERIFY(drawing.open(QIODevice::ReadOnly));
            const QByteArray guiSavedBytes = drawing.readAll();
            drawing.close();
            QVERIFY(!guiSavedBytes.isEmpty());
            QVERIFY(guiSavedBytes != savedBytes);
            savedBytes = guiSavedBytes;
        }
        process.stop();
        QTRY_COMPARE_WITH_TIMEOUT(process.state(), ServiceProcess::State::Stopped, 15000);

        process.start();
        QTRY_VERIFY_WITH_TIMEOUT(process.state() == ServiceProcess::State::Ready ||
                                     process.state() == ServiceProcess::State::Failed,
                                 120000);
        QVERIFY2(process.state() == ServiceProcess::State::Ready,
                 qPrintable(process.failureMessage()));
        QVERIFY(process.client() != nullptr);
        QSignalSpy reopenedResponses{process.client(), &ServiceClient::responseReceived};
        const QString reopenRequest = process.client()->sendRequest(
            Method::ProjectOpen,
            QJsonObject{{QStringLiteral("path"), drawingPath},
                        {QStringLiteral("mode"), QStringLiteral("drafting")}});
        QVERIFY(!reopenRequest.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(reopenedResponses.count(), 1, 120000);
        const QList<QVariant>& reopenResponse = reopenedResponses.at(0);
        QCOMPARE(reopenResponse.at(0).toString(), reopenRequest);
        QVERIFY2(reopenResponse.at(1).toBool(), qPrintable(reopenResponse.at(4).toString()));
        const QJsonObject reopened = qvariant_cast<QJsonObject>(reopenResponse.at(2));
        QCOMPARE(reopened.value(QStringLiteral("drawing_scene")).toObject(), committedScene);
        QVERIFY(!reopened.value(QStringLiteral("modified")).toBool());
        QVERIFY(drawing.open(QIODevice::ReadOnly));
        QCOMPARE(drawing.readAll(), savedBytes);
        drawing.close();
        process.stop();
        QTRY_COMPARE_WITH_TIMEOUT(process.state(), ServiceProcess::State::Stopped, 15000);

        fixtureFinished.clear();
        fixture.start(julia,
                      QStringList{QStringLiteral("--startup-file=no"),
                                  QStringLiteral("--project=") + projectDirectory.absolutePath(),
                                  fixtureScript,
                                  QStringLiteral("--verify-exact-line"),
                                  drawingPath});
        QTRY_COMPARE_WITH_TIMEOUT(fixtureFinished.count(), 1, 120000);
        const QByteArray verificationErrors = fixture.readAllStandardError();
        QVERIFY2(fixture.exitStatus() == QProcess::NormalExit && fixture.exitCode() == 0,
                 verificationErrors.constData());
    }
};

QTEST_MAIN(JuliaDraftingIntegrationTests)
// NOLINTEND(clang-analyzer-cplusplus.NewDelete)
#include "julia_drafting_integration_tests.moc"
