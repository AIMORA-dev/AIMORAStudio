// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/protocol/service_process.hpp"
#include "aimora/studio/shell/local_service_configuration.hpp"
#include "aimora/studio/shell/sheet_plot.hpp"
#include "aimora/studio/shell/studio_shell.hpp"
#include "aimora/studio/themes/theme_system.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <cmath>

using namespace aimora::studio::shell;
using namespace aimora::studio::protocol;

class FeederIntegrationTests final : public QObject {
    Q_OBJECT
    static QString field(QTableWidget& table, const QString& id, int column) {
        QString result;
        for (int i = 0; i < table.rowCount(); ++i) {
            if (table.item(i, 0)->text() == id) {
                if (!result.isEmpty())
                    return {};
                result = table.item(i, column)->text();
            }
        }
        return result;
    }

  private slots:
    void operatingPoints() {
        const auto julia = qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE");
        const auto serviceProject = qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT");
        const auto output = qEnvironmentVariable("AIMORA_EQUIPMENT_CAPTURE_DIRECTORY");
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto path = root.filePath(QStringLiteral("feeder.aimora.yaml"));
        const auto example =
            QDir(serviceProject)
                .absoluteFilePath(QStringLiteral("../../AIMORAResources/AIMORACases/examples/core/"
                                                 "balanced_feeder/feeder.aimora.yaml"));
        QVERIFY2(QFile::copy(example, path), qPrintable(example));
        auto configuration = localDrawingServiceConfiguration(julia, serviceProject);
        QVERIFY(configuration.has_value());
        configuration->programArguments.prepend(QStringLiteral("-O0"));
        configuration->allowedRoots = {root.path()};
        configuration->maximumAutomaticRestarts = 0;
        ServiceProcess service{*configuration};
        service.start();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Ready, 120000);
        auto& client = *service.client();
        QSignalSpy replies{&client, &ServiceClient::responseReceived};
        QSettings settings{root.filePath(QStringLiteral("study.ini")), QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController theme{*qApp, themeSettings};
        StudioMainWindow window{theme, settings};
        window.bindProjectService(&client);
        window.resize(1280, 800);
        window.show();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty(), 300000);
        auto* run = window.commandAction(QStringView{u"study.run-transient"});
        auto* setup = window.commandAction(QStringView{u"study.transient-setup"});
        auto* results = window.commandAction(QStringView{u"results.last-transient"});
        QVERIFY(run && setup && results && run->isEnabled() && setup->isEnabled());
        QVERIFY(!results->isEnabled());
        QVERIFY(run->text().contains(QStringLiteral("Power Flow")));
        const auto choose = [&](const QString& name, bool edit, bool supplied = true) {
            bool submitted = false;
            QTimer::singleShot(0, &window, [&]() {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                QTimer::singleShot(0, dialog, &QDialog::reject);
                auto* cases = dialog->findChild<QComboBox*>(QStringLiteral("feeder.case"));
                auto* buttons = dialog->findChild<QDialogButtonBox*>();
                QVERIFY(cases && buttons);
                auto* ok = buttons->button(QDialogButtonBox::Ok);
                QCOMPARE(cases->currentIndex(), -1);
                QVERIFY(!ok->isEnabled());
                cases->setCurrentText(name);
                if (!supplied) {
                    auto* reason = dialog->findChild<QLabel*>(QStringLiteral("feeder.guidance"));
                    QVERIFY(reason && reason->isVisible());
                    QVERIFY(reason->height() >= reason->heightForWidth(reason->width()));
                    for (const auto& bus :
                         {QStringLiteral("bus.w35"), QStringLiteral("bus.load35")})
                        QVERIFY2(reason->text().contains(bus + QStringLiteral(" · unsupplied_bus")),
                                 qPrintable(reason->text()));
                    QVERIFY(!ok->isEnabled());
                    if (!output.isEmpty())
                        QVERIFY(dialog->grab().save(
                            QDir(output).filePath(name + QStringLiteral("-island.png"))));
                    submitted = true;
                    return;
                }
                QVERIFY(ok->isEnabled());
                if (edit) {
                    auto* loads = dialog->findChild<QComboBox*>(QStringLiteral("feeder.load"));
                    auto* p = dialog->findChild<QLineEdit*>(QStringLiteral("feeder.active"));
                    auto* q = dialog->findChild<QLineEdit*>(QStringLiteral("feeder.reactive"));
                    QVERIFY(loads && p && q);
                    loads->setCurrentText(QStringLiteral("L35"));
                    QCOMPARE(p->text(), QStringLiteral("35"));
                    QCOMPARE(q->text(), QStringLiteral("15"));
                    p->selectAll();
                    QTest::keyClicks(p, QStringLiteral("45"));
                    q->selectAll();
                    QTest::keyClicks(q, QStringLiteral("18"));
                }
                submitted = true;
                QTest::mouseClick(ok, Qt::LeftButton);
            });
            (edit ? setup : run)->trigger();
            QVERIFY(submitted);
        };
        enum class Activation { Return, KeypadEnter, DoubleClick };
        const auto solve = [&](const QString& name,
                               double voltage,
                               double loading,
                               const QString& label,
                               Activation activation = Activation::Return) {
            if (QTest::currentTestFailed())
                return;
            bool received = false;
            QTimer observer;
            connect(&observer, &QTimer::timeout, &window, [&]() {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                observer.stop();
                received = true;
                if (auto* error = qobject_cast<QMessageBox*>(dialog))
                    qWarning() << error->text();
                const auto cleanup = qScopeGuard([dialog] {
                    if (dialog->isVisible())
                        dialog->reject();
                });
                QCOMPARE(dialog->objectName(), QStringLiteral("feeder.results"));
                auto* tabs = dialog->findChild<QTabWidget*>();
                QVERIFY(tabs && tabs->count() == 3);
                auto* buses = qobject_cast<QTableWidget*>(tabs->widget(0));
                auto* ports = qobject_cast<QTableWidget*>(tabs->widget(1));
                auto* branches = qobject_cast<QTableWidget*>(tabs->widget(2));
                QVERIFY(buses && ports && branches);
                QCOMPARE(buses->rowCount(), 6);
                QCOMPARE(ports->rowCount(), 13);
                QCOMPARE(branches->rowCount(), 5);
                QVERIFY(std::abs(field(*buses, QStringLiteral("bus.load35"), 2).toDouble() -
                                 voltage) < 0.0001);
                QCOMPARE(field(*ports, QStringLiteral("W21.to"), 1), QStringLiteral("bus.lp2"));
                QVERIFY(field(*ports, QStringLiteral("GRID01.terminal"), 3).toDouble() < 0);
                QVERIFY(std::abs(field(*branches, QStringLiteral("W21"), 3).toDouble() - loading) <
                        0.05);
                tabs->setCurrentIndex(2);
                if (!output.isEmpty())
                    QVERIFY(dialog->grab().save(
                        QDir(output).filePath(label + QStringLiteral("-table.png"))));
                const auto matches = branches->findItems(QStringLiteral("W21"), Qt::MatchExactly);
                QCOMPARE(matches.size(), 1);
                branches->setCurrentItem(matches.first());
                branches->setFocus();
                const auto* cell = branches->item(matches.first()->row(), 3);
                QVERIFY(cell);
                const double raw = cell->data(Qt::UserRole).toDouble();
                QVERIFY(std::abs(raw - loading) < 0.00001);
                QCOMPARE(cell->text(), QString::number(raw, 'f', 2));
                QCOMPARE(cell->toolTip().toDouble(), raw);
                QSignalSpy accepted{dialog, &QDialog::accepted};
                QSignalSpy rejected{dialog, &QDialog::rejected};
                if (activation == Activation::DoubleClick) {
                    const auto point = branches->visualItemRect(matches.first()).center();
                    QTest::mouseClick(branches->viewport(), Qt::LeftButton, Qt::NoModifier, point);
                    QTest::mouseDClick(branches->viewport(), Qt::LeftButton, Qt::NoModifier, point);
                } else if (activation == Activation::KeypadEnter) {
                    QTest::keyClick(branches, Qt::Key_Enter, Qt::KeypadModifier);
                } else {
                    QTest::keyClick(branches, Qt::Key_Return);
                }
                QCOMPARE(accepted.count(), 1);
                QCOMPARE(rejected.count(), 0);
                QCOMPARE(dialog->result(), int(QDialog::Accepted));
            });
            choose(name, false);
            if (QTest::currentTestFailed())
                return;
            observer.start(30);
            QTRY_VERIFY_WITH_TIMEOUT(received, 300000);
            QVERIFY(results->isEnabled());
            auto* dock = window.findChild<QDockWidget*>(QStringLiteral("panel.project-browser"));
            QVERIFY(dock);
            auto* tree = dock->findChild<QTreeWidget*>();
            QVERIFY(tree && tree->currentItem());
            QCOMPARE(tree->currentItem()->data(0, Qt::UserRole).toString(), QStringLiteral("W21"));
            QJsonObject scene;
            for (const auto& reply : replies) {
                const auto payload = reply.at(2).toJsonObject();
                if (payload.contains(QStringLiteral("branches")))
                    scene = payload.value(QStringLiteral("drawing_scene")).toObject();
            }
            const auto owners = decodeDrawingScene(scene, Qt::black).ownerIds;
            const auto selection = window.drawingWorkspace()->selection().selectedIds();
            QVERIFY(!selection.isEmpty());
            for (const auto id : selection)
                QCOMPARE(owners.value(id), QStringLiteral("W21"));
            if (!output.isEmpty())
                QVERIFY(window.grab().save(QDir(output).filePath(label + QStringLiteral(".png"))));
        };
        const auto opened = [&]() {
            for (const auto& message : replies) {
                const auto row = message.at(2).toJsonObject();
                if (row.contains(QStringLiteral("balanced_feeder")))
                    return row;
            }
            return QJsonObject{};
        };
        const auto plot = [&](const QString& file) {
            const auto revision = window.semanticRevision();
            const auto project = opened().value(QStringLiteral("project_id")).toString();
            {
                QVERIFY(!project.isEmpty());
                QSignalSpy plots{&client, &ServiceClient::responseReceived};
                const QJsonObject range{{QStringLiteral("first"), 1}, {QStringLiteral("last"), 2}};
                const auto id = client.sendRequest(generated::Method::ProjectDescribe,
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
                const PlotStyle style{PlotInk::Monochrome, true};
                QList<std::shared_ptr<const aimora::studio::canvas::RetainedScene>> retained;
                QList<PlotPage> pages;
                for (const auto& value : rows) {
                    const auto row = value.toObject();
                    const auto raw = QJsonDocument(row).toJson();
                    QVERIFY(raw.contains("Base  "));
                    QVERIFY(raw.contains("60.18%"));
                    QVERIFY(raw.contains(revision.mid(7, 12).toUtf8()));
                    const bool panel = row.value(QStringLiteral("view")).toString() ==
                                       QStringLiteral("paper.panel");
                    QVERIFY(
                        raw.contains(panel ? "To  393.22 V  210.63 A" : "From  397.7 V  210.63 A"));
                    QVERIFY(
                        raw.contains(panel ? "-135.17 kW  -48.05 kvar" : "136.59 kW  48.95 kvar"));
                    QVERIFY(raw.contains(panel ? "01 / F4" : "02 / A4"));
                    const auto decoded =
                        decodePlotScene(row.value(QStringLiteral("scene")).toObject(), style);
                    QVERIFY2(decoded.scene, qPrintable(decoded.error));
                    QVERIFY(decoded.unsupportedOwnerIds.isEmpty());
                    qInfo() << "Sheet review" << row.value(QStringLiteral("view")).toString()
                            << "crossing" << decoded.crossedLabel << "clip"
                            << mayClipLabel(*decoded.scene) << "overlap"
                            << mayOverlapLabels(*decoded.scene);
                    QVERIFY(decoded.crossedLabel.isEmpty());
                    QVERIFY(!mayClipLabel(*decoded.scene));
                    QVERIFY(!mayOverlapLabels(*decoded.scene));
                    retained.append(decoded.scene);
                    pages.append(
                        {std::cref(*decoded.scene), row.value(QStringLiteral("view")).toString()});
                }
                const auto pdf = plotSheetSetPdf(pages, revision, style);
                QVERIFY2(pdf.error.isEmpty(), qPrintable(pdf.error));
                QVERIFY(pdf.bytes.startsWith("%PDF"));
                QCOMPARE(pdf.bytes.count("/Type /Page\n"), 2);
                QVERIFY(pdf.bytes.contains("/FontFile2"));
                QVERIFY(pdf.bytes.contains("/ToUnicode"));
                QVERIFY(!pdf.bytes.contains("/Subtype /Image"));
                if (!output.isEmpty()) {
                    QFile document(QDir(output).filePath(file));
                    QVERIFY(document.open(QIODevice::WriteOnly));
                    QCOMPARE(document.write(pdf.bytes), pdf.bytes.size());
                }
                QCOMPARE(window.semanticRevision(), revision);
            }
        };
        const auto base = QStringLiteral("Base");
        const auto peak = QStringLiteral("Peak");
        const auto before = window.semanticRevision();
        solve(base, 0.39259685, 55.70873, QStringLiteral("base"));
        solve(peak, 0.38850879, 83.70728, QStringLiteral("peak"), Activation::KeypadEnter);
        if (QTest::currentTestFailed())
            return;
        choose(base, true);
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before, 180000);
        QVERIFY(!results->isEnabled());
        solve(base, 0.39179711, 60.18036, QStringLiteral("edited"), Activation::DoubleClick);
        if (QTest::currentTestFailed())
            return;
        plot(QStringLiteral("edited.pdf"));
        if (QTest::currentTestFailed())
            return;
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified(), 180000);
        const auto copy = root.filePath(QStringLiteral("reopened.aimora.yaml"));
        QVERIFY(QFile::copy(path, copy));
        replies.clear();
        QVERIFY(window.openDrawingProject(copy));
        QTRY_VERIFY_WITH_TIMEOUT(!opened().isEmpty(), 240000);
        QVERIFY(!results->isEnabled());
        solve(peak, 0.38850879, 83.70728, QStringLiteral("preserved"));
        solve(base, 0.39179711, 60.18036, QStringLiteral("reopened"));
        if (QTest::currentTestFailed())
            return;
        plot(QStringLiteral("feeder.pdf"));
        if (QTest::currentTestFailed())
            return;
        const auto revision = window.semanticRevision();
        const auto capture = [&](const QString& sheet) {
            for (const auto& mode : {QStringLiteral("dark"), QStringLiteral("light")}) {
                const auto key = QStringLiteral("view.theme.") + mode;
                auto* change = window.commandAction(QStringView{key});
                QVERIFY(change);
                change->trigger();
                QTRY_VERIFY(change->isChecked());
                QCOMPARE(window.semanticRevision(), revision);
                QVERIFY(results->isEnabled());
                if (!output.isEmpty())
                    QVERIFY(window.grab().save(QDir(output).filePath(
                        sheet + QStringLiteral("-") + mode + QStringLiteral(".png"))));
            }
        };
        capture(QStringLiteral("overview"));
        replies.clear();
        bool switched = false;
        for (auto* action : window.findChildren<QAction*>()) {
            if (action->text() == QStringLiteral("Panel LP-2 outgoing ways · model") &&
                action->isEnabled()) {
                action->trigger();
                switched = true;
                break;
            }
        }
        QVERIFY(switched);
        QTRY_COMPARE_WITH_TIMEOUT(opened().value(QStringLiteral("drawing_view_id")).toString(),
                                  QStringLiteral("model.panel"),
                                  180000);
        QVERIFY(QJsonDocument(opened()).toJson().contains("To  393.22 V  210.63 A"));
        capture(QStringLiteral("panel"));
        // Reopening the cached table on LP-2 must not restore the overview scene.
        QVERIFY(results->isEnabled());
        bool viewed = false;
        QTimer::singleShot(0, &window, [&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            QTimer::singleShot(0, dialog, &QDialog::reject);
            QCOMPARE(dialog->objectName(), QStringLiteral("feeder.results"));
            auto* tabs = dialog->findChild<QTabWidget*>();
            QVERIFY(tabs);
            auto* branches = qobject_cast<QTableWidget*>(tabs->widget(2));
            QVERIFY(branches);
            QVERIFY(std::abs(field(*branches, QStringLiteral("W21"), 3).toDouble() - 60.18036) <
                    0.05);
            viewed = true;
        });
        results->trigger();
        QVERIFY(viewed);
        QCOMPARE(window.semanticRevision(), revision);
        const auto changeBreaker = [&](const QString& from, const QString& to) {
            auto* dock = window.findChild<QDockWidget*>(QStringLiteral("panel.project-browser"));
            QVERIFY(dock);
            auto* tree = dock->findChild<QTreeWidget*>();
            QVERIFY(tree);
            QTreeWidgetItem* breaker = nullptr;
            for (QTreeWidgetItemIterator it(tree); *it; ++it) {
                if ((*it)->data(0, Qt::UserRole).toString() == QStringLiteral("Q35")) {
                    QVERIFY(!breaker);
                    breaker = *it;
                }
            }
            QVERIFY(breaker);
            tree->setCurrentItem(breaker);
            const auto selector = [&window] {
                return window.findChild<QComboBox*>(
                    QStringLiteral("aimora.inspector.field.model.id"));
            };
            QTRY_VERIFY_WITH_TIMEOUT(selector() && selector()->isEnabled() &&
                                         selector()->currentData().toString() == from,
                                     120000);
            const auto index = selector()->findData(to);
            QVERIFY(index >= 0);
            const auto previous = window.semanticRevision();
            selector()->setCurrentIndex(index);
            auto* apply = window.findChild<QPushButton*>(QStringLiteral("aimora.inspector.apply"));
            QVERIFY(apply && apply->isEnabled());
            apply->click();
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != previous, 180000);
            QTRY_VERIFY_WITH_TIMEOUT(selector() && selector()->isEnabled() &&
                                         selector()->currentData().toString() == to,
                                     120000);
            QVERIFY(!results->isEnabled());
            QVERIFY(run->isEnabled());
            // The schema reply can precede the scroll area's next layout request.
            // Check both actual fields and the entire wrapped labels in the viewport.
            auto* area = selector()->parentWidget();
            while (area && !qobject_cast<QScrollArea*>(area))
                area = area->parentWidget();
            auto* scroll = qobject_cast<QScrollArea*>(area);
            QVERIFY(scroll);
            QTRY_VERIFY(scroll->verticalScrollBar()->maximum() > 0);
            QTRY_VERIFY(selector() &&
                        selector()->height() >= selector()->minimumSizeHint().height());
            const auto fieldWidget = [&](const QString& name) {
                return scroll->findChild<QLineEdit*>(
                    QStringLiteral("aimora.inspector.field.nameplate.") + name);
            };
            auto* voltage = fieldWidget(QStringLiteral("voltage"));
            auto* current = fieldWidget(QStringLiteral("current"));
            QVERIFY(voltage && current);
            QCOMPARE(voltage->text(), QStringLiteral("0.4"));
            QCOMPARE(current->text(), QStringLiteral("160"));
            scroll->ensureWidgetVisible(current, 0, 40);
            for (auto* editor : {voltage, current}) {
                QLabel* caption = nullptr;
                for (auto* candidate : scroll->findChildren<QLabel*>())
                    if (candidate->buddy() == editor)
                        caption = candidate;
                QVERIFY(caption && caption->isVisible());
                QCOMPARE(caption->text(), editor->accessibleName());
                QTRY_VERIFY(caption->height() >= caption->heightForWidth(caption->width()));
                QVERIFY(editor->height() >= editor->minimumSizeHint().height());
                for (QWidget* part : QList<QWidget*>{caption, editor}) {
                    const QRect bounds(part->mapTo(scroll->viewport(), QPoint{}), part->size());
                    QVERIFY(scroll->viewport()->rect().contains(bounds));
                }
            }
            if (!output.isEmpty())
                QVERIFY(window.grab().save(QDir(output).filePath(to + QStringLiteral(".png"))));
        };
        const auto closed = QStringLiteral("breaker.rated_closed");
        const auto isolated = QStringLiteral("breaker.rated_open");
        changeBreaker(closed, isolated);
        if (QTest::currentTestFailed())
            return;
        const auto openRevision = window.semanticRevision();
        choose(base, false, false);
        choose(peak, false, false);
        QCOMPARE(window.semanticRevision(), openRevision);
        QVERIFY(!results->isEnabled());
        changeBreaker(isolated, closed);
        if (QTest::currentTestFailed())
            return;
        solve(base, 0.39179711, 60.18036, QStringLiteral("reclosed"));
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
    }
};
QTEST_MAIN(FeederIntegrationTests)
#include "feeder_integration_tests.moc"
