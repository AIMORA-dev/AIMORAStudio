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
#include <QFileInfo>
#include <QInputDialog>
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
#include <QWheelEvent>
#include <cmath>

using namespace aimora::studio::shell;
using namespace aimora::studio::protocol;

class FeederIntegrationTests final : public QObject {
    Q_OBJECT
    static void switchContact(StudioMainWindow& window,
                              ServiceClient& client,
                              const QString& owner,
                              bool close,
                              bool onDrawing) {
        auto* drawing = window.drawingWorkspace();
        auto* inspector = window.schemaInspector();
        const auto settled = [&](const QString& asset) {
            const auto* doc = inspector->document();
            return doc && doc->identity.assetId == asset && !doc->revision.isEmpty() &&
                   !inspector->hasOutstandingWork() && client.pendingRequestCount() == 0;
        };
        qInfo() << "Contact selection" << owner << close << onDrawing << window.isActiveWindow()
                << client.pendingRequestCount();
        QVERIFY(drawing->replaceSelectionForSemanticIds({owner}));
        QTRY_VERIFY_WITH_TIMEOUT(settled(owner), 90000);
        if (onDrawing && owner == QStringLiteral("Q35")) {
            auto* surface = drawing->interactionSurface();
            const auto ids = drawing->selection().selectedIds();
            QCOMPARE(ids.size(), 1);
            std::optional<QPointF> center;
            for (const auto& instance : drawing->sceneSurface()->scene()->symbolInstances())
                if (ids.contains(instance.id))
                    center = instance.transform.map(QPointF{});
            QVERIFY(center.has_value());
            QVERIFY(drawing->replaceSelectionForSemanticIds({QStringLiteral("L35")}));
            QTRY_VERIFY_WITH_TIMEOUT(settled(QStringLiteral("L35")), 90000);
            QVERIFY(!drawing->selection().selectedIds().contains(ids.first()));
            QVERIFY(drawing->zoomToExtents());
            const QPoint hit =
                drawing->precisionViewport().pixelPoint(*center, surface->size()).toPoint();
            QVERIFY(surface->rect().contains(hit));
            QVERIFY(!surface->childAt(hit));
            qInfo() << "Contact canvas click" << hit << window.isActiveWindow();
            QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, hit);
            QCOMPARE(drawing->selection().selectedIds(), ids);
            QTRY_VERIFY_WITH_TIMEOUT(settled(owner), 90000);
            QEvent leave{QEvent::Leave};
            QApplication::sendEvent(surface, &leave);
        }
        const auto key = onDrawing ? QStringLiteral("aimora.canvas.contact.")
                                   : QStringLiteral("aimora.inspector.contact.");
        auto* button = window.findChild<QPushButton*>(
            key + (close ? QStringLiteral("close") : QStringLiteral("open")));
        auto* label = window.findChild<QLabel*>(key + QStringLiteral("state"));
        QVERIFY(button && label);
        const auto hitReady = [&] {
            const auto point = button->rect().center();
            return button->isVisible() && button->isEnabled() &&
                   button->visibleRegion().contains(point) &&
                   window.childAt(button->mapTo(&window, point)) == button &&
                   !QApplication::activeModalWidget();
        };
        qInfo() << "Contact readiness" << hitReady() << button->geometry()
                << window.isActiveWindow();
        QTRY_VERIFY_WITH_TIMEOUT(hitReady() && settled(owner), 90000);
        if (QGuiApplication::platformName() == QStringLiteral("cocoa"))
            QTRY_VERIFY_WITH_TIMEOUT(window.isActiveWindow(), 90000);
        const auto from = close ? QStringLiteral("OPEN") : QStringLiteral("CLOSED");
        const auto to = close ? QStringLiteral("CLOSED") : QStringLiteral("OPEN");
        QVERIFY(label->text().endsWith(from));
        const auto revision = window.semanticRevision();
        const auto inspectionRevision = inspector->document()->revision;
        QSignalSpy clicked(button, &QPushButton::clicked);
        QSignalSpy requested(inspector,
                             &aimora::studio::inspector::SchemaInspectorWidget::contactRequested);
        qInfo() << "Contact dispatch" << owner << revision << hitReady()
                << client.pendingRequestCount();
        QTest::mouseClick(button, Qt::LeftButton);
        qInfo() << "Contact delivered" << clicked.count() << requested.count()
                << client.pendingRequestCount() << inspector->hasOutstandingWork();
        QCOMPARE(clicked.count(), 1);
        QCOMPARE(requested.count(), 1);
        QVERIFY(client.pendingRequestCount() > 0 || window.semanticRevision() != revision);
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != revision, 180000);
        qInfo() << "Contact applied" << owner << window.semanticRevision()
                << client.pendingRequestCount();
        QVERIFY(!window.commandAction(QStringView{u"results.last-transient"})->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(label->isVisible() && label->text().endsWith(to), 90000);
        QVERIFY(!button->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(settled(owner), 90000);
        QVERIFY(inspector->document()->revision != inspectionRevision);
        qInfo() << "Contact settled" << owner << to;
    }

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

    static void plotStudy(StudioMainWindow& window,
                          ServiceClient& client,
                          const QString& project,
                          const QString& output,
                          const QString& file,
                          bool phase,
                          bool unstudied = false) {
        const auto revision = window.semanticRevision();
        const int count = phase ? 1 : 2;
        {
            QVERIFY(!project.isEmpty());
            QSignalSpy plots{&client, &ServiceClient::responseReceived};
            const QJsonObject range{{QStringLiteral("first"), 1}, {QStringLiteral("last"), count}};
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
            QCOMPARE(rows.size(), count);
            const PlotStyle style{PlotInk::Monochrome, true};
            QList<std::shared_ptr<const aimora::studio::canvas::RetainedScene>> retained;
            QList<PlotPage> pages;
            for (const auto& value : rows) {
                const auto row = value.toObject();
                const auto raw = QJsonDocument(row).toJson();
                if (unstudied) {
                    QVERIFY(raw.contains("IEEE13_Assets"));
                    QVERIFY(raw.contains("Awaiting study"));
                    QVERIFY(raw.contains("load.671CA"));
                } else if (phase) {
                    QVERIFY(raw.contains("Peak   /   Rev"));
                    QVERIFY(raw.contains(revision.mid(7, 12).toUtf8()));
                    QVERIFY(raw.contains("N to earth"));
                    QVERIFY(raw.contains("Overload   A"));
                    QVERIFY(raw.contains("Rating unknown   N"));
                    QVERIFY(raw.contains("VUF   "));
                    QVERIFY(raw.contains("A RMS"));
                    QVERIFY(!raw.contains("Awaiting study"));
                } else {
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
                }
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
            QCOMPARE(pdf.bytes.count("/Type /Page\n"), count);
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
    }

  private slots:
    void cableDraft() {
        const auto output = qEnvironmentVariable("AIMORA_EQUIPMENT_CAPTURE_DIRECTORY");
        QVERIFY(qEnvironmentVariableIsEmpty("AIMORA_STUDY_SOLVER_PATH"));
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto launch =
            localDrawingServiceConfiguration(qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
                                             qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(launch.has_value());
        launch->programArguments.prepend(QStringLiteral("-O0"));
        QSettings settings{root.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController theme{*qApp, themeSettings};
        StudioMainWindow window{theme, settings};
        window.configureDraftCalculators(*launch, settings);
        window.show();
        auto* action = window.commandAction(QStringView{u"calculator.draft"});
        QVERIFY(action && action->isEnabled());
        QVERIFY(window.semanticRevision().isEmpty());
        bool complete = false;
        QTimer::singleShot(0, &window, [&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            auto close = qScopeGuard([dialog]() { dialog->reject(); });
            auto* inputs = dialog->findChild<QTableWidget*>(QStringLiteral("draft.inputs"));
            auto* values = dialog->findChild<QTableWidget*>(QStringLiteral("draft.outputs"));
            auto* info = dialog->findChild<QLabel*>(QStringLiteral("draft.status"));
            auto* preview = dialog->findChild<QPushButton*>(QStringLiteral("draft.preview"));
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            QVERIFY(inputs && values && info && preview && buttons);
            QVERIFY(!buttons->button(QDialogButtonBox::Apply));
            QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 180000);
            QCOMPARE(inputs->rowCount(), 13);
            auto* state = dialog->findChild<QComboBox*>(QStringLiteral("state"));
            QVERIFY(state && state->currentIndex() == -1);
            state->setCurrentText(QStringLiteral("Closed"));
            const QMap<QString, QString> fields{
                {QStringLiteral("id"), QStringLiteral("C-01")},
                {QStringLiteral("from"), QStringLiteral("bus.grid")},
                {QStringLiteral("to"), QStringLiteral("bus.load")},
                {QStringLiteral("length_m"), QStringLiteral("4000")},
                {QStringLiteral("r"), QStringLiteral("0.20")},
                {QStringLiteral("x"), QStringLiteral("0.12")},
                {QStringLiteral("temperature"), QStringLiteral("unknown")},
                {QStringLiteral("circuits"), QStringLiteral("1")},
                {QStringLiteral("rating"), QStringLiteral("200")},
                {QStringLiteral("base"), QStringLiteral("10")},
                {QStringLiteral("voltage"), QStringLiteral("11")},
                {QStringLiteral("frequency"), QStringLiteral("50")}};
            for (auto it = fields.begin(); it != fields.end(); ++it) {
                auto* edit = inputs->findChild<QLineEdit*>(it.key());
                QVERIFY(edit && edit->text().isEmpty());
                QTest::keyClicks(edit, it.value());
            }
            QTest::mouseClick(preview, Qt::LeftButton);
            QTRY_COMPARE_WITH_TIMEOUT(values->rowCount(), 3, 90000);
            QCOMPARE(field(*values, QStringLiteral("impedance"), 1), QStringLiteral("0.8"));
            QCOMPARE(field(*values, QStringLiteral("impedance"), 2), QStringLiteral("0.48"));
            QCOMPARE(field(*values, QStringLiteral("impedance"), 3), QStringLiteral("ohm"));
            QVERIFY(info->text().contains(QStringLiteral("manual.cable")));
            if (!output.isEmpty())
                QVERIFY(dialog->grab().save(QDir(output).filePath(QStringLiteral("draft.png"))));
            auto* length = inputs->findChild<QLineEdit*>(QStringLiteral("length_m"));
            length->selectAll();
            QTest::keyClicks(length, QStringLiteral("0"));
            QCOMPARE(values->rowCount(), 0);
            QTest::mouseClick(preview, Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 90000);
            QVERIFY2(info->text().contains(QStringLiteral("length")), qPrintable(info->text()));
            QCOMPARE(values->rowCount(), 0);
            length->selectAll();
            QTest::keyClicks(length, QStringLiteral("1000"));
            QTest::mouseClick(preview, Qt::LeftButton);
            QTest::keyClicks(length, QStringLiteral("0"));
            QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 90000);
            QCOMPARE(values->rowCount(), 0);
            QTest::mouseClick(preview, Qt::LeftButton);
            QTRY_COMPARE_WITH_TIMEOUT(values->rowCount(), 3, 90000);
            QCOMPARE(field(*values, QStringLiteral("impedance"), 1), QStringLiteral("2"));
            complete = true;
        });
        action->trigger();
        QVERIFY(complete);
        QVERIFY(window.semanticRevision().isEmpty());
        QVERIFY(!window.isWindowModified());
    }
    void loadDraft() {
        const auto output = qEnvironmentVariable("AIMORA_EQUIPMENT_CAPTURE_DIRECTORY");
        QVERIFY(qEnvironmentVariableIsEmpty("AIMORA_STUDY_SOLVER_PATH"));
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto launch =
            localDrawingServiceConfiguration(qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
                                             qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(launch.has_value());
        launch->programArguments.prepend(QStringLiteral("-O0"));
        QSettings settings{root.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController theme{*qApp, themeSettings};
        StudioMainWindow window{theme, settings};
        window.configureDraftCalculators(*launch, settings);
        window.show();
        auto* action = window.commandAction(QStringView{u"calculator.load-draft"});
        QVERIFY(action && action->isEnabled());
        QVERIFY(window.semanticRevision().isEmpty());
        bool complete = false;
        QTimer::singleShot(0, &window, [&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            auto close = qScopeGuard([dialog]() { dialog->reject(); });
            auto* inputs = dialog->findChild<QTableWidget*>(QStringLiteral("draft.inputs"));
            auto* values = dialog->findChild<QTableWidget*>(QStringLiteral("draft.outputs"));
            auto* info = dialog->findChild<QLabel*>(QStringLiteral("draft.status"));
            auto* preview = dialog->findChild<QPushButton*>(QStringLiteral("draft.preview"));
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            QVERIFY(inputs && values && info && preview && buttons);
            QVERIFY(!buttons->button(QDialogButtonBox::Apply));
            QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 180000);
            QCOMPARE(dialog->objectName(), QStringLiteral("load.draft"));
            QCOMPARE(inputs->rowCount(), 4);
            auto* id = inputs->findChild<QLineEdit*>(QStringLiteral("id"));
            auto* p = inputs->findChild<QLineEdit*>(QStringLiteral("p"));
            auto* q = inputs->findChild<QLineEdit*>(QStringLiteral("q"));
            auto* v = inputs->findChild<QLineEdit*>(QStringLiteral("v"));
            QVERIFY(id && p && q && v);
            QVERIFY(id->text().isEmpty() && p->text().isEmpty() && q->text().isEmpty() &&
                    v->text().isEmpty());
            QTest::keyClicks(id, QStringLiteral("L35"));
            QTest::keyClicks(p, QStringLiteral("60"));
            QTest::keyClicks(q, QStringLiteral("25"));
            QTest::keyClicks(v, QStringLiteral("0.4"));
            QTest::mouseClick(preview, Qt::LeftButton);
            QTRY_COMPARE_WITH_TIMEOUT(values->rowCount(), 3, 90000);
            QCOMPARE(field(*values, QStringLiteral("Apparent power"), 1), QStringLiteral("65"));
            QCOMPARE(field(*values, QStringLiteral("Apparent power"), 3), QStringLiteral("kVA"));
            QVERIFY(field(*values, QStringLiteral("Line current"), 1)
                        .startsWith(QStringLiteral("93.8194")));
            QCOMPARE(field(*values, QStringLiteral("Line current"), 3), QStringLiteral("A"));
            QVERIFY(field(*values, QStringLiteral("Power factor"), 1)
                        .startsWith(QStringLiteral("0.9230769")));
            QVERIFY(info->text().contains(QStringLiteral("Inductive")));
            if (!output.isEmpty())
                QVERIFY(
                    dialog->grab().save(QDir(output).filePath(QStringLiteral("load-draft.png"))));
            preview->click();
            QVERIFY(!preview->isEnabled());
            q->setText(QStringLiteral("-25"));
            QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 90000);
            QCOMPARE(values->rowCount(), 0);
            preview->click();
            QTRY_COMPARE_WITH_TIMEOUT(values->rowCount(), 3, 90000);
            QVERIFY(info->text().contains(QStringLiteral("Capacitive")));
            p->setText(QStringLiteral("0"));
            q->setText(QStringLiteral("0"));
            QCOMPARE(values->rowCount(), 0);
            preview->click();
            QTRY_COMPARE_WITH_TIMEOUT(values->rowCount(), 2, 90000);
            QVERIFY(info->text().contains(QStringLiteral("undefined")));
            v->setText(QStringLiteral("0"));
            preview->click();
            QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 90000);
            QCOMPARE(values->rowCount(), 0);
            QVERIFY2(info->text().contains(QStringLiteral("voltage")), qPrintable(info->text()));
            v->setText(QStringLiteral("11"));
            preview->click();
            QVERIFY(!preview->isEnabled());
            complete = true;
        });
        action->trigger();
        QVERIFY(complete);
        QVERIFY(window.semanticRevision().isEmpty());
        QVERIFY(!window.isWindowModified());
    }
    void cableCalculator() {
        const auto julia = qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE");
        const auto serviceProject = qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT");
        const auto output = qEnvironmentVariable("AIMORA_EQUIPMENT_CAPTURE_DIRECTORY");
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto path = root.filePath(QStringLiteral("feeder.aimora.yaml"));
        const auto fixtures = qEnvironmentVariable("AIMORA_CALCULATION_FIXTURES");
        QVERIFY(!fixtures.isEmpty());
        const auto example = QDir(fixtures).filePath(QStringLiteral("cable-false.aimora.yaml"));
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
        auto* calculate = window.commandAction(QStringView{u"calculator.cable"});
        QVERIFY(calculate && calculate->isEnabled());
        const auto initial = window.semanticRevision();
        const auto armDialog = [](QObject& scope, auto callback) {
            QTimer::singleShot(0, &scope, callback);
        };
        auto interact = [&](const QString& saved, bool commit, bool locked) {
            bool completed = false;
            QPushButton* embedded = nullptr;
            if (commit) {
                auto* inspector = window.schemaInspector();
                const auto ready = [&]() {
                    const auto* document = inspector->document();
                    embedded = inspector->findChild<QPushButton*>(
                        QStringLiteral("aimora.inspector.calculate"));
                    return document && document->identity.assetId == QStringLiteral("W21") &&
                           !inspector->hasLocalEdits() && embedded && embedded->isEnabled() &&
                           embedded->isVisible() &&
                           embedded->size().expandedTo(embedded->minimumSizeHint()) ==
                               embedded->size() &&
                           embedded->visibleRegion().contains(embedded->rect().center()) &&
                           inspector->childAt(
                               embedded->mapTo(inspector, embedded->rect().center())) == embedded;
                };
                QTRY_VERIFY_WITH_TIMEOUT(ready(), 90000);
            }
            QVERIFY(calculate->isEnabled());
            QSignalSpy triggered{calculate, &QAction::triggered};
            // Cancel the callback if the modal window fails to open.
            QObject interaction;
            armDialog(interaction, [&]() {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                auto close = qScopeGuard([dialog]() { dialog->reject(); });
                QCOMPARE(dialog->objectName(), QStringLiteral("calculator.cable.dialog"));
                QCOMPARE(dialog->parentWidget(), static_cast<QWidget*>(&window));
                auto* id = dialog->findChild<QLineEdit*>(QStringLiteral("calculator.asset"));
                auto* scenario =
                    dialog->findChild<QComboBox*>(QStringLiteral("calculator.scenario"));
                auto* length = dialog->findChild<QLineEdit*>(QStringLiteral("calculator.length"));
                auto* preview =
                    dialog->findChild<QPushButton*>(QStringLiteral("calculator.preview"));
                auto* info = dialog->findChild<QLabel*>(QStringLiteral("calculator.message"));
                auto* values = dialog->findChild<QTableWidget*>();
                auto* buttons = dialog->findChild<QDialogButtonBox*>();
                QVERIFY(id && scenario && length && preview && info && values && buttons);
                auto* apply = buttons->button(QDialogButtonBox::Apply);
                QVERIFY(apply && !apply->isEnabled());
                if (commit)
                    QCOMPARE(id->text(), QStringLiteral("W21"));
                else
                    id->setText(QStringLiteral("W21"));
                scenario->setCurrentText(QStringLiteral("Base"));
                QTest::mouseClick(preview, Qt::LeftButton);
                QTRY_VERIFY_WITH_TIMEOUT(info->text().contains(saved), 90000);
                QCOMPARE(values->rowCount(), 3);
                auto* sources =
                    dialog->findChild<QTableWidget*>(QStringLiteral("calculator.sources"));
                QVERIFY(sources);
                QCOMPARE(field(*sources, QStringLiteral("W21.electrical.length"), 1) +
                             QStringLiteral(" m"),
                         saved);
                QCOMPARE(field(*sources, QStringLiteral("W21.electrical.length"), 3),
                         locked ? QStringLiteral("Protected") : QStringLiteral("Editable"));
                QCOMPARE(apply->isEnabled(), !locked && saved == QStringLiteral("85 m"));
                if (apply->isEnabled())
                    QCOMPARE(apply->text(), QStringLiteral("Record parameters"));
                QTest::keyClicks(length, QStringLiteral("95"));
                QCOMPARE(sources->rowCount(), 0);
                QCOMPARE(values->rowCount(), 0);
                QTest::mouseClick(preview, Qt::LeftButton);
                if (locked) {
                    QTRY_VERIFY_WITH_TIMEOUT(
                        info->text().contains(QStringLiteral("protected"), Qt::CaseInsensitive),
                        90000);
                    QVERIFY(!apply->isEnabled());
                } else if (saved == QStringLiteral("85 m")) {
                    QTRY_VERIFY_WITH_TIMEOUT(apply->isEnabled(), 90000);
                    QVERIFY(values->item(0, 1)->text() != values->item(0, 2)->text());
                    if (!output.isEmpty())
                        QVERIFY(dialog->grab().save(
                            QDir(output).filePath(QStringLiteral("preview.png"))));
                    if (commit) {
                        QTest::mouseClick(apply, Qt::LeftButton);
                        QCOMPARE(dialog->result(), int(QDialog::Accepted));
                        close.dismiss();
                    } else {
                        QTest::keyClicks(length, QStringLiteral("0"));
                        QVERIFY(!apply->isEnabled());
                        QCOMPARE(values->rowCount(), 0);
                    }
                } else {
                    QTRY_COMPARE_WITH_TIMEOUT(values->rowCount(), 3, 90000);
                    QVERIFY(!apply->isEnabled());
                }
                completed = true;
            });
            if (commit) {
                QSignalSpy clicked{embedded, &QPushButton::clicked};
                QTest::mouseClick(embedded, Qt::LeftButton);
                QCOMPARE(clicked.count(), 1);
            } else {
                calculate->trigger();
            }
            QCOMPARE(triggered.count(), 1);
            QVERIFY(completed);
        };
        interact(QStringLiteral("85 m"), false, false);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(window.semanticRevision(), initial);
        QVERIFY(!window.isWindowModified());
        QVERIFY(window.drawingWorkspace()->replaceSelectionForSemanticIds({QStringLiteral("W21")}));
        // A pending Inspector edit must refuse launch without leaving a queued
        // interaction that could operate on the next dialog.
        {
            auto* inspector = window.schemaInspector();
            const auto designator = [inspector] {
                return inspector->findChild<QLineEdit*>(
                    QStringLiteral("aimora.inspector.field.asset.name"));
            };
            QTRY_VERIFY_WITH_TIMEOUT(designator() && designator()->isEnabled() &&
                                         designator()->text() == QStringLiteral("W21"),
                                     90000);
            designator()->setText(QStringLiteral("W21B"));
            QVERIFY(inspector->hasLocalEdits());
            QVERIFY(calculate->isEnabled());
            bool entered = false;
            {
                QObject refused;
                armDialog(refused, [&entered]() {
                    entered = true;
                    if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
                        dialog->reject();
                });
                calculate->trigger();
            }
            QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
            QVERIFY(!entered);
            QVERIFY(!QApplication::activeModalWidget());
            auto* command = window.findChild<QLineEdit*>(QStringLiteral("aimora.command-line"));
            QVERIFY(command && command->property("aimoraInputRejected").toBool());
            QVERIFY(command->accessibleDescription().contains(
                QStringLiteral("pending Inspector changes")));
            QCOMPARE(window.semanticRevision(), initial);
            QVERIFY(inspector->hasLocalEdits());
            auto* revert =
                inspector->findChild<QPushButton*>(QStringLiteral("aimora.inspector.revert"));
            QVERIFY(revert && revert->isEnabled());
            QTest::mouseClick(revert, Qt::LeftButton);
            QVERIFY(!inspector->hasLocalEdits());
            QVERIFY(designator());
            QCOMPARE(designator()->text(), QStringLiteral("W21"));
        }
        interact(QStringLiteral("85 m"), true, false);
        if (QTest::currentTestFailed())
            return;
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != initial, 180000);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified(), 180000);
        auto openCopy = [&](const QString& from, const QString& name) {
            const auto prior = window.semanticRevision();
            const auto copy = root.filePath(name);
            QVERIFY(QFile::copy(from, copy));
            QVERIFY(window.openDrawingProject(copy));
            QTRY_VERIFY_WITH_TIMEOUT(
                !window.semanticRevision().isEmpty() && window.semanticRevision() != prior, 180000);
        };
        openCopy(path, QStringLiteral("reopened.aimora.yaml"));
        if (QTest::currentTestFailed())
            return;
        interact(QStringLiteral("95 m"), false, false);
        if (QTest::currentTestFailed())
            return;
        openCopy(QDir(fixtures).filePath(QStringLiteral("cable-true.aimora.yaml")),
                 QStringLiteral("locked.aimora.yaml"));
        if (QTest::currentTestFailed())
            return;
        const auto prior = window.semanticRevision();
        interact(QStringLiteral("85 m"), false, true);
        QCOMPARE(window.semanticRevision(), prior);
        for (const auto& asset : {QStringLiteral("T01"), QStringLiteral("C-01")}) {
            const bool transformer = asset == QStringLiteral("T01");
            const auto file = asset + QStringLiteral(".aimora.yaml");
            openCopy(QDir(fixtures).filePath(file), file);
            if (QTest::currentTestFailed())
                return;
            const auto base = window.semanticRevision();
            auto record = [&](bool saved) {
                bool completed = false;
                QObject interaction;
                armDialog(interaction, [&]() {
                    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                    QVERIFY(dialog);
                    auto close = qScopeGuard([dialog]() { dialog->reject(); });
                    QCOMPARE(dialog->objectName(), QStringLiteral("calculator.cable.dialog"));
                    QCOMPARE(dialog->parentWidget(), static_cast<QWidget*>(&window));
                    auto* id = dialog->findChild<QLineEdit*>(QStringLiteral("calculator.asset"));
                    auto* scenario =
                        dialog->findChild<QComboBox*>(QStringLiteral("calculator.scenario"));
                    auto* preview =
                        dialog->findChild<QPushButton*>(QStringLiteral("calculator.preview"));
                    auto* info = dialog->findChild<QLabel*>(QStringLiteral("calculator.message"));
                    auto* values = dialog->findChild<QTableWidget*>();
                    auto* buttons = dialog->findChild<QDialogButtonBox*>();
                    QVERIFY(id && scenario && preview && info && values && buttons);
                    id->setText(asset);
                    scenario->setCurrentText(saved ? QStringLiteral("Peak")
                                                   : QStringLiteral("Base"));
                    QTest::mouseClick(preview, Qt::LeftButton);
                    QTRY_COMPARE_WITH_TIMEOUT(values->rowCount(), transformer ? 2 : 3, 90000);
                    QVERIFY(info->text().contains(transformer
                                                      ? QStringLiteral("Protected nominal test")
                                                      : QStringLiteral("temperature unknown")));
                    QVERIFY(values->item(0, 1)->text().contains(
                        transformer ? QStringLiteral("0.045") : QStringLiteral("0.48")));
                    auto* apply = buttons->button(QDialogButtonBox::Apply);
                    if (transformer) {
                        QVERIFY(info->text().contains(QStringLiteral("Primary 33.07 A")));
                        QVERIFY(info->text().contains(QStringLiteral("Secondary 909.33 A")));
                    }
                    QCOMPARE(apply->isEnabled(), !saved);
                    if (saved) {
                        QVERIFY(info->text().contains(QStringLiteral("Recorded")));
                    } else {
                        if (!output.isEmpty())
                            QVERIFY(dialog->grab().save(
                                QDir(output).filePath(asset + QStringLiteral(".png"))));
                        QTest::mouseClick(apply, Qt::LeftButton);
                        QCOMPARE(dialog->result(), int(QDialog::Accepted));
                        close.dismiss();
                    }
                    completed = true;
                });
                QSignalSpy triggered{calculate, &QAction::triggered};
                calculate->trigger();
                QCOMPARE(triggered.count(), 1);
                QVERIFY(completed);
            };
            record(false);
            if (QTest::currentTestFailed())
                return;
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != base, 180000);
            QVERIFY(window.saveDrawingProject());
            QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified(), 180000);
            openCopy(root.filePath(file), QStringLiteral("saved-") + file);
            if (QTest::currentTestFailed())
                return;
            record(true);
            if (QTest::currentTestFailed())
                return;
        }
        auto* run = window.commandAction(QStringView{u"study.run-transient"});
        auto* switching = window.commandAction(QStringView{u"study.switch-link"});
        auto* results = window.commandAction(QStringView{u"results.last-transient"});
        QVERIFY(run && switching && results && run->isEnabled() && switching->isEnabled());
        QVERIFY(!results->isEnabled());
        QVERIFY(run->text().contains(QStringLiteral("Power Flow")));
        const auto choose = [&](const QString& name, bool supplied) {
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
                    QVERIFY2(reason->text().contains(QStringLiteral("unsupplied_bus")) &&
                                 reason->text().contains(QStringLiteral("bus.load")),
                             qPrintable(reason->text()));
                    QVERIFY(!ok->isEnabled());
                    if (!output.isEmpty())
                        QVERIFY(dialog->grab().save(
                            QDir(output).filePath(QStringLiteral("island.png"))));
                    submitted = true;
                    return;
                }
                QVERIFY(ok->isEnabled());
                submitted = true;
                QTest::mouseClick(ok, Qt::LeftButton);
            });
            run->trigger();
            QVERIFY(submitted);
        };
        const auto solve = [&](const QString& name,
                               double voltage,
                               double loading,
                               double current,
                               double loss,
                               const QString& label) {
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
                QTimer::singleShot(0, dialog, &QDialog::reject);
                QCOMPARE(dialog->objectName(), QStringLiteral("feeder.results"));
                auto* tabs = dialog->findChild<QTabWidget*>();
                QVERIFY(tabs && tabs->count() == 4);
                auto* series = qobject_cast<QTableWidget*>(tabs->widget(3));
                QVERIFY(series);
                QCOMPARE(series->rowCount(), 3);
                QCOMPARE(series->columnCount(), 10);
                const auto phases = series->findItems(QStringLiteral("C-01"), Qt::MatchExactly);
                QCOMPARE(phases.size(), 3);
                for (int k = 0; k < 3; ++k) {
                    const auto row = phases.at(k)->row();
                    QCOMPARE(series->item(row, 1)->text(), QStringLiteral("ABC").mid(k, 1));
                    QVERIFY(series->item(row, 8)->data(Qt::UserRole).toDouble() > 0.0);
                    QVERIFY(series->item(row, 9)->data(Qt::UserRole).toDouble() > 0.0);
                }
                auto* buses = qobject_cast<QTableWidget*>(tabs->widget(0));
                auto* ports = qobject_cast<QTableWidget*>(tabs->widget(1));
                auto* branches = qobject_cast<QTableWidget*>(tabs->widget(2));
                QVERIFY(buses && ports && branches);
                auto* heading = dialog->findChild<QLabel*>(QString(), Qt::FindDirectChildrenOnly);
                QVERIFY(heading &&
                        heading->text().startsWith(name + QStringLiteral(" · Revision ") +
                                                   window.semanticRevision().mid(7, 12)));
                QCOMPARE(ports->horizontalHeaderItem(2)->text(), QStringLiteral("Current (A)"));
                QCOMPARE(field(*ports, QStringLiteral("C-01.from"), 1), QStringLiteral("bus.grid"));
                tabs->setCurrentIndex(1);
                if (!output.isEmpty())
                    QVERIFY(dialog->grab().save(
                        QDir(output).filePath(label + QStringLiteral("-current.png"))));
                QCOMPARE(buses->rowCount(), 2);
                QCOMPARE(ports->rowCount(), 4);
                QCOMPARE(branches->rowCount(), 1);
                QVERIFY(std::abs(field(*buses, QStringLiteral("bus.load"), 2).toDouble() -
                                 voltage) < 0.001);
                QCOMPARE(field(*ports, QStringLiteral("C-01.to"), 1), QStringLiteral("bus.load"));
                QVERIFY(field(*ports, QStringLiteral("GRID01.terminal"), 3).toDouble() < 0);
                QVERIFY(std::abs(field(*branches, QStringLiteral("C-01"), 3).toDouble() - loading) <
                        0.05);
                QCOMPARE(branches->columnCount(), 8);
                QCOMPARE(field(*branches, QStringLiteral("C-01"), 1), QStringLiteral("C-01.from"));
                QCOMPARE(field(*branches, QStringLiteral("C-01"), 2), QStringLiteral("C-01.to"));
                QCOMPARE(field(*branches, QStringLiteral("C-01"), 6), QStringLiteral("200.0 A"));
                QCOMPARE(field(*branches, QStringLiteral("C-01"), 7),
                         name == QStringLiteral("Peak") ? QStringLiteral("Overload")
                                                        : QStringLiteral("Within rating"));
                QVERIFY(std::abs(field(*branches, QStringLiteral("C-01"), 4).toDouble() - loss) <
                        0.1);
                QVERIFY(std::abs(field(*ports, QStringLiteral("C-01.from"), 2).toDouble() -
                                 current) < 0.05);
                QCOMPARE(branches->horizontalHeaderItem(3)->text(), QStringLiteral("Loading (%)"));
                QCOMPARE(branches->horizontalHeaderItem(4)->text(), QStringLiteral("Loss (kW)"));
                tabs->setCurrentIndex(2);
                if (!output.isEmpty())
                    QVERIFY(dialog->grab().save(
                        QDir(output).filePath(label + QStringLiteral("-table.png"))));
                const auto matches = branches->findItems(QStringLiteral("C-01"), Qt::MatchExactly);
                QCOMPARE(matches.size(), 1);
                branches->setCurrentItem(matches.first());
                branches->setFocus();
                QTest::keyClick(branches, Qt::Key_Return);
                QCOMPARE(dialog->result(), int(QDialog::Accepted));
            });
            choose(name, true);
            if (QTest::currentTestFailed())
                return;
            observer.start(30);
            QTRY_VERIFY_WITH_TIMEOUT(received, 300000);
            QVERIFY(results->isEnabled());
            auto* dock = window.findChild<QDockWidget*>(QStringLiteral("panel.project-browser"));
            QVERIFY(dock);
            auto* tree = dock->findChild<QTreeWidget*>();
            QVERIFY(tree && tree->currentItem());
            QCOMPARE(tree->currentItem()->data(0, Qt::UserRole).toString(), QStringLiteral("C-01"));
            auto* identity = window.findChild<QLabel*>(QStringLiteral("aimora.inspector.identity"));
            QVERIFY(identity);
            QTRY_VERIFY_WITH_TIMEOUT(identity->text().startsWith(QStringLiteral("C-01 ")) &&
                                         !identity->text().contains(QStringLiteral("Refreshing")),
                                     90000);
            QTRY_VERIFY_WITH_TIMEOUT(
                window.findChild<QPushButton*>(QStringLiteral("aimora.inspector.calculate")),
                90000);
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

        const auto reload = [&](const QString& file, const QString& copy) {
            replies.clear();
            QVERIFY(QFile::copy(root.filePath(file), root.filePath(copy)));
            QVERIFY(window.openDrawingProject(root.filePath(copy)));
            QTRY_VERIFY_WITH_TIMEOUT(!opened().isEmpty(), 240000);
            QVERIFY(!results->isEnabled());
            const auto refreshed = QJsonDocument(opened()).toJson();
            QVERIFY(!refreshed.contains("OVERLOAD"));
            QVERIFY(!refreshed.contains("113.82%"));
            QVERIFY(!refreshed.contains("90.42%"));
            QVERIFY(refreshed.contains(copy.startsWith(QStringLiteral("unsupplied"))
                                           ? "4000 m · OPEN"
                                           : "4000 m · CLOSED"));
            if (!output.isEmpty())
                QVERIFY(window.grab().save(QDir(output).filePath(copy + QStringLiteral(".png"))));
        };
        solve(QStringLiteral("Peak"),
              10.63319,
              113.82356,
              227.647,
              124.376,
              QStringLiteral("overload"));
        if (QTest::currentTestFailed())
            return;
        reload(QStringLiteral("saved-C-01.aimora.yaml"), QStringLiteral("rated.aimora.yaml"));
        if (QTest::currentTestFailed())
            return;
        solve(QStringLiteral("Base"), 10.70862, 90.41740, 180.835, 78.483, QStringLiteral("rated"));
        if (QTest::currentTestFailed())
            return;
        const auto suppliedRevision = window.semanticRevision();
        replies.clear();
        QVERIFY(switching->isEnabled());
        QTimer::singleShot(0, &window, [&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            QTimer::singleShot(0, dialog, &QDialog::reject);
            auto* links = dialog->findChild<QComboBox*>(QStringLiteral("feeder.link"));
            auto* state = dialog->findChild<QComboBox*>(QStringLiteral("feeder.state"));
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            QVERIFY(links && state && buttons);
            QCOMPARE(links->currentText(), QStringLiteral("C-01"));
            QCOMPARE(state->currentText(), QStringLiteral("Closed"));
            auto* ok = buttons->button(QDialogButtonBox::Ok);
            QVERIFY(!ok->isEnabled());
            state->setCurrentText(QStringLiteral("Open"));
            QVERIFY(ok->isEnabled());
            QTest::mouseClick(ok, Qt::LeftButton);
        });
        switching->trigger();
        if (QTest::currentTestFailed())
            return;
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != suppliedRevision, 180000);
        QVERIFY(!results->isEnabled());
        choose(QStringLiteral("Base"), false);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified(), 180000);
        reload(QStringLiteral("rated.aimora.yaml"), QStringLiteral("unsupplied.aimora.yaml"));
        if (QTest::currentTestFailed())
            return;
        choose(QStringLiteral("Peak"), false);
        QVERIFY(!results->isEnabled());
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
    }
    void fixedTerminalEditor() {
        const auto julia = qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE");
        const auto serviceProject = qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT");
        QVERIFY(qEnvironmentVariableIsEmpty("AIMORA_STUDY_SOLVER_PATH"));
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto path = root.filePath(QStringLiteral("feeder.aimora.yaml"));
        const auto example =
            QDir(serviceProject)
                .absoluteFilePath(QStringLiteral("../../AIMORAResources/references/distribution/"
                                                 "IEEE13_Assets.aimora.yaml"));
        const auto notice = QStringLiteral("IEEE13_Assets.NOTICE.txt");
        QVERIFY(QFile::copy(QFileInfo(example).dir().filePath(notice), root.filePath(notice)));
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
        QVERIFY(run->text().contains(QStringLiteral("Unbalanced")));
        auto countLabels = [&](const QString& text) {
            const auto scene = window.drawingWorkspace()->sceneSurface()->scene();
            int count = 0;
            if (scene)
                for (const auto& label : scene->texts())
                    if (label.text.contains(text))
                        ++count;
            return count;
        };
        const auto blank = QStringLiteral("Awaiting study");
        QCOMPARE(countLabels(blank), 39);
        const auto project = [&]() {
            for (const auto& reply : replies) {
                const auto row = reply.at(2).toJsonObject();
                if (row.contains(QStringLiteral("conductor_feeder")))
                    return row.value(QStringLiteral("project_id")).toString();
            }
            return QString{};
        };
        QTRY_VERIFY_WITH_TIMEOUT(!project().isEmpty(), 240000);
        const auto editor = [&](const QString& id,
                                const QString& fieldName,
                                const QString& from,
                                const QString& to,
                                bool plain) {
            QVERIFY(window.drawingWorkspace()->replaceSelectionForSemanticIds({id}));
            auto* inspector = window.schemaInspector();
            const auto key = QStringLiteral("aimora.inspector.field.terminal.") + fieldName;
            const auto previous = window.semanticRevision();
            if (plain) {
                const auto input = [&] { return inspector->findChild<QLineEdit*>(key); };
                QTRY_VERIFY_WITH_TIMEOUT(input() && input()->isEnabled() && input()->text() == from,
                                         90000);
                input()->setFocus();
                input()->selectAll();
                QTest::keyClicks(input(), to);
            } else {
                const auto input = [&] { return inspector->findChild<QComboBox*>(key); };
                QTRY_VERIFY_WITH_TIMEOUT(input() && input()->isEnabled() &&
                                             input()->currentData().toString() == from,
                                         90000);
                const auto index = input()->findData(to);
                QVERIFY(index >= 0);
                input()->setCurrentIndex(index);
            }
            auto* apply =
                inspector->findChild<QPushButton*>(QStringLiteral("aimora.inspector.apply"));
            QVERIFY(apply && apply->isEnabled());
            QTest::mouseClick(apply, Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != previous, 180000);
            QVERIFY(!results->isEnabled());
            QCOMPARE(countLabels(blank), 39);
        };
        auto history = [&](QStringView key) {
            auto* action = window.commandAction(key);
            QVERIFY(action && action->isEnabled());
            const auto previous = window.semanticRevision();
            action->trigger();
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != previous, 180000);
            QVERIFY(!results->isEnabled());
            QCOMPARE(countLabels(blank), 39);
        };
        const auto base = QStringLiteral("Base");
        editor(QStringLiteral("eload.e634a"),
               QStringLiteral("base.active"),
               QStringLiteral("160000"),
               QStringLiteral("150000"),
               true);
        if (QTest::currentTestFailed())
            return;
        history(u"edit.undo");
        history(u"edit.redo");
        history(u"edit.undo");
        if (QTest::currentTestFailed())
            return;
        editor(QStringLiteral("etransformer.ereg1"),
               QStringLiteral("secondary.ratio"),
               QStringLiteral("1.0625"),
               QStringLiteral("1.025"),
               false);
        if (QTest::currentTestFailed())
            return;
        editor(QStringLiteral("etransformer.ereg3"),
               QStringLiteral("secondary.ratio"),
               QStringLiteral("1.06875"),
               QStringLiteral("1.03125"),
               false);
        if (QTest::currentTestFailed())
            return;
        const auto link = QStringLiteral("eline.e671692");
        const auto closed = QStringLiteral("closed");
        const auto opened = QStringLiteral("open");
        const auto state = QStringLiteral("closed");
        editor(link, state, closed, opened, false);
        if (QTest::currentTestFailed())
            return;
        bool rejected = false;
        {
            QObject context;
            QTimer::singleShot(0, &context, [&]() {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                auto close = qScopeGuard([dialog]() { dialog->reject(); });
                auto* scenarios = dialog->findChild<QComboBox*>(QStringLiteral("feeder.case"));
                QVERIFY(scenarios);
                scenarios->setCurrentText(base);
                QCOMPARE(scenarios->currentText(), base);
                auto* buttons = dialog->findChild<QDialogButtonBox*>();
                QVERIFY(buttons && buttons->button(QDialogButtonBox::Ok));
                QVERIFY(!buttons->button(QDialogButtonBox::Ok)->isEnabled());
                for (const auto* label : dialog->findChildren<QLabel*>())
                    if (label->text().contains(QStringLiteral("Unsupplied")) &&
                        label->text().contains(QStringLiteral("692")) &&
                        label->text().contains(QStringLiteral("675")))
                        rejected = true;
            });
            QVERIFY(run->isEnabled());
            run->trigger();
        }
        QVERIFY(rejected);
        if (QTest::currentTestFailed())
            return;
        editor(link, state, opened, closed, false);
        if (QTest::currentTestFailed())
            return;
        switchContact(window, client, link, false, true);
        if (QTest::currentTestFailed())
            return;
        switchContact(window, client, link, true, false);
        if (QTest::currentTestFailed())
            return;
        auto* workspace = window.drawingWorkspace();
        auto* surface = workspace->interactionSurface();
        QVERIFY(surface);
        QVERIFY(workspace->replaceSelectionForSemanticIds({QStringLiteral("eboundary")}));
        auto* grid = window.commandAction(QStringView{u"view.grid-snap"});
        QVERIFY(grid);
        if (!grid->isChecked())
            grid->trigger();
        QVERIFY(grid->isChecked());
        auto* snap = window.commandAction(QStringView{u"view.object-snap"});
        QVERIFY(snap);
        if (snap->isChecked())
            snap->trigger();
        const auto center = [&] {
            for (const auto& item : workspace->sceneSurface()->scene()->symbolInstances())
                if (workspace->selection().selectedIds().contains(item.id))
                    return item.transform.map(QPointF{});
            return QPointF{};
        };
        QCOMPARE(center(), QPointF(2260, 130));
        QVERIFY(workspace->zoomToSelection());
        const auto midpoint = surface->rect().center();
        for (int i = 0; i < 32 && workspace->precisionViewport().zoom > 5.0; ++i) {
            QWheelEvent wheel{midpoint,
                              surface->mapToGlobal(midpoint),
                              QPoint{},
                              QPoint{0, -120},
                              Qt::NoButton,
                              Qt::NoModifier,
                              Qt::NoScrollPhase,
                              false};
            QVERIFY(QApplication::sendEvent(surface, &wheel));
        }
        const auto vp = workspace->precisionViewport();
        const auto start = vp.pixelPoint(center(), surface->size()).toPoint();
        const auto end = vp.pixelPoint(QPointF(2301, 131), surface->size()).toPoint();
        QVERIFY(surface->rect().contains(start) && surface->rect().contains(end));
        const auto previousMove = window.semanticRevision();
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(surface, end);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, end);
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != previousMove, 180000);
        QCOMPARE(center(), QPointF(2300, 130));
        QVERIFY(!results->isEnabled());
        history(u"edit.undo");
        QVERIFY(workspace->replaceSelectionForSemanticIds({QStringLiteral("eboundary")}));
        QCOMPARE(center(), QPointF(2260, 130));
        history(u"edit.redo");
        QVERIFY(workspace->replaceSelectionForSemanticIds({QStringLiteral("eboundary")}));
        QCOMPARE(center(), QPointF(2300, 130));
        QVERIFY(workspace->zoomToExtents());
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified(), 180000);
        const auto copy = root.filePath(QStringLiteral("again.aimora.yaml"));
        QVERIFY(QFile::copy(path, copy));
        replies.clear();
        QVERIFY(window.openDrawingProject(copy));
        QTRY_VERIFY_WITH_TIMEOUT(!project().isEmpty(), 240000);
        QVERIFY(!results->isEnabled());
        QCOMPARE(countLabels(blank), 39);
        QVERIFY(workspace->replaceSelectionForSemanticIds({QStringLiteral("eboundary")}));
        QCOMPARE(center(), QPointF(2300, 130));
        const auto tap = QStringLiteral("etransformer.ereg3");
        QVERIFY(workspace->replaceSelectionForSemanticIds({tap}));
        const auto ratio = [&] {
            auto* input = window.schemaInspector()->findChild<QComboBox*>(
                QStringLiteral("aimora.inspector.field.terminal.secondary.ratio"));
            return input && input->isEnabled() ? input->currentData().toString() : QString{};
        };
        QTRY_COMPARE_WITH_TIMEOUT(ratio(), QStringLiteral("1.03125"), 90000);
        plotStudy(window, client, project(), {}, QStringLiteral("feeder.pdf"), true, true);
        if (QTest::currentTestFailed())
            return;
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
    }
    void workshop() {
        const auto julia = qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE");
        const auto serviceProject = qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT");
        const auto output = qEnvironmentVariable("AIMORA_EQUIPMENT_CAPTURE_DIRECTORY");
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto path = root.filePath(QStringLiteral("feeder.aimora.yaml"));
        const auto example =
            QDir(serviceProject)
                .absoluteFilePath(QStringLiteral("../../AIMORAResources/AIMORACases/examples/core/"
                                                 "workshop_feeder/workshop.aimora.yaml"));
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
        QVERIFY(run->text().contains(QStringLiteral("Unbalanced")));
        auto countLabels = [&](const QString& text) {
            const auto scene = window.drawingWorkspace()->sceneSurface()->scene();
            int count = 0;
            if (scene)
                for (const auto& label : scene->texts())
                    if (label.text.contains(text))
                        ++count;
            return count;
        };
        const auto blank = QStringLiteral("Awaiting study");
        QCOMPARE(countLabels(blank), 7);
        auto choose = [&](const QString& name, bool edit) {
            bool accepted = false;
            QTimer::singleShot(0, &window, [&]() {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                QTimer::singleShot(0, dialog, &QDialog::reject);
                auto* list = dialog->findChild<QComboBox*>(QStringLiteral("feeder.case"));
                auto* buttons = dialog->findChild<QDialogButtonBox*>();
                QVERIFY(list && buttons);
                list->setCurrentText(name);
                auto* ok = buttons->button(QDialogButtonBox::Ok);
                QVERIFY(ok && ok->isEnabled());
                if (edit) {
                    auto* loads = dialog->findChild<QComboBox*>(QStringLiteral("feeder.load"));
                    auto* p = dialog->findChild<QLineEdit*>(QStringLiteral("feeder.active"));
                    auto* q = dialog->findChild<QLineEdit*>(QStringLiteral("feeder.reactive"));
                    QVERIFY(loads && p && q);
                    const auto* leg =
                        dialog->findChild<QLabel*>(QStringLiteral("feeder.connection"));
                    QVERIFY(leg);
                    loads->setCurrentText(QStringLiteral("machine"));
                    QCOMPARE(leg->text(), QStringLiteral("B–C at shop"));
                    QCOMPARE(p->text(), QStringLiteral("5100"));
                    loads->setCurrentText(QStringLiteral("lights"));
                    QCOMPARE(leg->text(), QStringLiteral("A–N at shop"));
                    auto* pair = dialog->findChild<QComboBox*>(QStringLiteral("feeder.conductors"));
                    QVERIFY(pair && pair->isEnabled());
                    QCOMPARE(pair->currentIndex(), 0);
                    pair->setCurrentText(QStringLiteral("C–N"));
                    QCOMPARE(ok->text(), QStringLiteral("Reconnect and apply"));
                    pair->setCurrentIndex(0);
                    QCOMPARE(ok->text(), QStringLiteral("Apply"));
                    QCOMPARE(p->text(), QStringLiteral("3600"));
                    QCOMPARE(q->text(), QStringLiteral("540"));
                    p->setText(QStringLiteral("4200"));
                    q->setText(QStringLiteral("630"));
                }
                accepted = true;
                QTest::mouseClick(ok, Qt::LeftButton);
            });
            (edit ? setup : run)->trigger();
            QVERIFY(accepted);
        };
        auto solve = [&](const QString& name, const QString& capture, bool overloaded) {
            bool received = false;
            QTimer observer;
            connect(&observer, &QTimer::timeout, &window, [&]() {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                observer.stop();
                received = true;
                const auto cleanup = qScopeGuard([dialog] {
                    if (dialog->isVisible())
                        dialog->reject();
                });
                auto* tabs = dialog->findChild<QTabWidget*>();
                QVERIFY(tabs && tabs->count() == 3);
                auto* drops = qobject_cast<QTableWidget*>(tabs->widget(2));
                QVERIFY(drops && drops->rowCount() == 6);
                int bases = 0;
                for (int i = 0; i < drops->rowCount(); ++i) {
                    const bool known = drops->item(i, 8)->data(Qt::UserRole).isValid();
                    QCOMPARE(drops->item(i, 9)->data(Qt::UserRole).isValid(), known);
                    if (known) {
                        ++bases;
                        QCOMPARE(drops->item(i, 1)->text(), QStringLiteral("A"));
                        QCOMPARE(drops->item(i, 2)->text(), QStringLiteral("N"));
                        QCOMPARE(drops->item(i, 8)->data(Qt::UserRole).toDouble(), 230.0);
                    }
                }
                QCOMPARE(bases, 1);
                auto* terminals = qobject_cast<QTableWidget*>(tabs->widget(0));
                auto* unbalance = qobject_cast<QTableWidget*>(tabs->widget(1));
                QVERIFY(terminals && unbalance);
                QCOMPARE(terminals->rowCount(), 16);
                QCOMPARE(unbalance->rowCount(), 2);
                QVERIFY(field(*unbalance, QStringLiteral("shop"), 2).toDouble() > 0);
                int neutral = -1;
                bool above = false;
                for (int i = 0; i < terminals->rowCount(); ++i) {
                    if (terminals->item(i, 0)->text() == QStringLiteral("yard.to") &&
                        terminals->item(i, 2)->text() == QStringLiteral("N")) {
                        neutral = i;
                        QCOMPARE(terminals->item(i, 10)->text(), QStringLiteral("Unknown"));
                        QVERIFY(!terminals->item(i, 10)->data(Qt::UserRole).isValid());
                    }
                    above |= terminals->item(i, 10)->data(Qt::UserRole).toDouble() > 100;
                }
                QVERIFY(neutral >= 0);
                QCOMPARE(above, overloaded);
                if (!output.isEmpty())
                    QVERIFY(dialog->grab().save(
                        QDir(output).filePath(capture + QStringLiteral(".png"))));
                tabs->setCurrentIndex(1);
                if (!output.isEmpty())
                    QVERIFY(dialog->grab().save(
                        QDir(output).filePath(capture + QStringLiteral("-vuf.png"))));
                tabs->setCurrentIndex(2);
                if (!output.isEmpty())
                    QVERIFY(dialog->grab().save(
                        QDir(output).filePath(capture + QStringLiteral("-legs.png"))));
                tabs->setCurrentIndex(0);
                terminals->setCurrentCell(neutral, 0);
                terminals->setFocus();
                QTest::keyClick(terminals, Qt::Key_Return);
                QCOMPARE(dialog->result(), int(QDialog::Accepted));
            });
            choose(name, false);
            if (QTest::currentTestFailed())
                return;
            observer.start(30);
            QTRY_VERIFY_WITH_TIMEOUT(received, 300000);
            QVERIFY(results->isEnabled());
            QCOMPARE(countLabels(blank), 0);
            QCOMPARE(countLabels(QStringLiteral("VUF   ")), 1);
            QCOMPARE(countLabels(QStringLiteral("Overload")), overloaded ? 1 : 0);
            auto* dock = window.findChild<QDockWidget*>(QStringLiteral("panel.project-browser"));
            QVERIFY(dock && dock->isVisible());
            auto* tree = dock->findChild<QTreeWidget*>();
            QVERIFY(tree && tree->currentItem());
            QCOMPARE(tree->currentItem()->data(0, Qt::UserRole).toString(), QStringLiteral("yard"));
            QVERIFY(!window.drawingWorkspace()->selection().selectedIds().isEmpty());
        };
        solve(QStringLiteral("Base"), QStringLiteral("base"), false);
        if (QTest::currentTestFailed())
            return;
        const auto initial = window.semanticRevision();
        QTimer::singleShot(0, &window, [&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            const auto cleanup = qScopeGuard([dialog] {
                if (dialog->isVisible())
                    dialog->reject();
            });
            auto* scenario = dialog->findChild<QComboBox*>(QStringLiteral("feeder.case"));
            auto* load = dialog->findChild<QComboBox*>(QStringLiteral("feeder.load"));
            auto* pair = dialog->findChild<QComboBox*>(QStringLiteral("feeder.conductors"));
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            QVERIFY(scenario && load && pair && buttons);
            scenario->setCurrentText(QStringLiteral("Base"));
            load->setCurrentText(QStringLiteral("lights"));
            QCOMPARE(pair->count(), 9);
            pair->setCurrentText(QStringLiteral("C–N"));
            QCOMPARE(pair->currentText(), QStringLiteral("C–N"));
            const auto* confirm = buttons->button(QDialogButtonBox::Ok);
            QVERIFY(confirm);
            QCOMPARE(confirm->text(), QStringLiteral("Reconnect and apply"));
            QVERIFY(confirm->width() >= confirm->sizeHint().width());
            QVERIFY(confirm->width() > confirm->fontMetrics().horizontalAdvance(confirm->text()));
            if (!output.isEmpty())
                QVERIFY(
                    dialog->grab().save(QDir(output).filePath(QStringLiteral("reconnect.png"))));
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton);
        });
        setup->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != initial, 180000);
        QVERIFY(!results->isEnabled());
        QCOMPARE(countLabels(QStringLiteral("lights   C–N")), 1);
        QCOMPARE(countLabels(QStringLiteral("machine   B–C")), 1);
        QCOMPARE(countLabels(blank), 7);
        const auto history = [&](QStringView key, const QString& expected) {
            auto* action = window.commandAction(key);
            QVERIFY(action && action->isEnabled());
            const auto previous = window.semanticRevision();
            action->trigger();
            QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != previous, 180000);
            QCOMPARE(countLabels(expected), 1);
            QCOMPARE(countLabels(QStringLiteral("machine   B–C")), 1);
        };
        history(u"edit.undo", QStringLiteral("lights   A–N"));
        history(u"edit.redo", QStringLiteral("lights   C–N"));
        history(u"edit.undo", QStringLiteral("lights   A–N"));
        if (QTest::currentTestFailed())
            return;
        const QString before = window.semanticRevision();
        choose(QStringLiteral("Base"), true);
        QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != before, 180000);
        QVERIFY(!results->isEnabled());
        QCOMPARE(countLabels(blank), 7);
        solve(QStringLiteral("Base"), QStringLiteral("edited"), false);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified(), 180000);
        const auto copy = root.filePath(QStringLiteral("reopened.aimora.yaml"));
        QVERIFY(QFile::copy(path, copy));
        replies.clear();
        QVERIFY(window.openDrawingProject(copy));
        const auto project = [&]() {
            for (const auto& reply : replies) {
                const auto row = reply.at(2).toJsonObject();
                if (row.contains(QStringLiteral("conductor_feeder")))
                    return row.value(QStringLiteral("project_id")).toString();
            }
            return QString{};
        };
        QTRY_VERIFY_WITH_TIMEOUT(!project().isEmpty(), 240000);
        QVERIFY(!results->isEnabled());
        QCOMPARE(countLabels(blank), 7);
        solve(QStringLiteral("Peak"), QStringLiteral("peak"), true);
        if (QTest::currentTestFailed())
            return;
        plotStudy(window, client, project(), output, QStringLiteral("workshop.pdf"), true);
        if (QTest::currentTestFailed())
            return;
        if (!output.isEmpty())
            QVERIFY(window.grab().save(QDir(output).filePath(QStringLiteral("workshop.png"))));
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
        QTRY_VERIFY(!results->isEnabled());
        QCOMPARE(countLabels(QStringLiteral("Overload")), 0);
        QCOMPARE(countLabels(blank), 7);
    }
    void previousService() {
        const auto julia = qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE");
        const auto serviceProject = qEnvironmentVariable("AIMORA_PREVIOUS_SERVICE_PROJECT");
        QVERIFY(!serviceProject.isEmpty());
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
        QVERIFY(!client.capabilities().contains(QStringLiteral("calculator.load_draft")));
        QVERIFY(client.capabilities().contains(QStringLiteral("calculator.cable_draft")));
        QSettings settings{root.filePath(QStringLiteral("study.ini")), QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController theme{*qApp, themeSettings};
        StudioMainWindow window{theme, settings};
        window.bindProjectService(&client);
        window.configureDraftCalculators(*configuration, settings);
        window.resize(1280, 800);
        window.show();
        QVERIFY(window.openDrawingProject(path));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty(), 300000);
        const auto original = window.semanticRevision();
        auto* load = window.commandAction(QStringView{u"calculator.load-draft"});
        QVERIFY(load && load->isEnabled());
        bool explained = false;
        QTimer::singleShot(0, &window, [&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            auto close = qScopeGuard([dialog]() { dialog->reject(); });
            auto* status = dialog->findChild<QLabel*>(QStringLiteral("draft.status"));
            auto* preview = dialog->findChild<QPushButton*>(QStringLiteral("draft.preview"));
            QVERIFY(preview && !preview->isEnabled());
            QVERIFY(status && status->text().contains(QStringLiteral("calculator.load_draft")));
            explained = true;
        });
        load->trigger();
        QVERIFY(explained);
        QCOMPARE(original, window.semanticRevision());
        QVERIFY(client.isReady());
        QVERIFY(!window.isWindowModified());
        QSignalSpy replies{&client, &ServiceClient::responseReceived};
        const auto id = client.sendRequest(generated::Method::CalculatorCableDraft, {});
        QVERIFY(!id.isEmpty());
        const auto available = [&]() {
            for (const auto& reply : replies)
                if (reply.at(0).toString() == id)
                    return reply.at(1).toBool() && reply.at(2)
                                                           .toJsonObject()
                                                           .value(QStringLiteral("fields"))
                                                           .toArray()
                                                           .size() == 13;
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(available(), 90000);
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 30000);
    }
    void operatingPoints() {
        exerciseFeeder(Journey::Full);
    }
    void contactControls() {
        exerciseFeeder(Journey::Switching);
    }
    void contactEditor() {
        QVERIFY(qEnvironmentVariableIsEmpty("AIMORA_STUDY_SOLVER_PATH"));
        exerciseFeeder(Journey::Editor);
    }

  private:
    enum class Journey { Full, Switching, Editor };
    void exerciseFeeder(Journey journey) {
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
        const auto pump = root.filePath(QStringLiteral("training.aimora.yaml"));
        const auto training =
            QDir(serviceProject)
                .absoluteFilePath(QStringLiteral("../../AIMORAResources/AIMORACases/examples/core/"
                                                 "industrial_feeder/pump_station.aimora.yaml"));
        QVERIFY(QFile::copy(training, pump));
        QVERIFY(window.openDrawingProject(pump));
        auto* studyCopy = window.findChild<QPushButton*>(QStringLiteral("aimora.canvas.studyCopy"));
        QVERIFY(studyCopy);
        QTRY_VERIFY_WITH_TIMEOUT(studyCopy->isVisible(), 300000);
        const auto requestCopy = [&](bool accept, const QString& name) {
            QObject context;
            bool seen = false;
            QTimer::singleShot(0, &context, [&]() {
                auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                seen = true;
                if (accept) {
                    dialog->setTextValue(name);
                    dialog->accept();
                } else {
                    dialog->reject();
                }
            });
            QTest::mouseClick(studyCopy, Qt::LeftButton);
            QVERIFY(seen);
        };
        const auto feederName = QStringLiteral("feeder");
        requestCopy(false, feederName);
        QVERIFY(!QFileInfo::exists(path));
        const auto trainingRevision = window.semanticRevision();
        requestCopy(true, QStringLiteral("delayed"));
        QCOMPARE(client.pendingRequestCount(), qsizetype{1});
        window.setWindowModified(true);
        QTRY_COMPARE_WITH_TIMEOUT(client.pendingRequestCount(), qsizetype{0}, 300000);
        QVERIFY(QFileInfo::exists(root.filePath(QStringLiteral("delayed.aimora.yaml"))));
        QVERIFY(replies.last().at(2).toJsonObject().value(QStringLiteral("closed")).toBool());
        QVERIFY(window.isWindowModified());
        QCOMPARE(window.semanticRevision(), trainingRevision);
        QCOMPARE(window.windowFilePath(), QFileInfo(pump).canonicalFilePath());
        QTest::mouseClick(studyCopy, Qt::LeftButton);
        QCOMPARE(client.pendingRequestCount(), qsizetype{0});
        window.setWindowModified(false);
        replies.clear();
        requestCopy(true, feederName);
        QTRY_VERIFY_WITH_TIMEOUT(window.windowFilePath() == QFileInfo(path).canonicalFilePath() &&
                                     !studyCopy->isVisible() && QFileInfo::exists(path),
                                 300000);
        const auto bytes = [](const QString& file) {
            QFile f(file);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
        };
        QVERIFY(!bytes(example).isEmpty());
        QCOMPARE(bytes(example), bytes(path));
        QCOMPARE(bytes(training), bytes(pump));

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
                auto close = qScopeGuard([dialog]() { dialog->reject(); });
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
                    QVERIFY(reason->text().contains(QStringLiteral("Unsupplied loads: L35")));
                    QVERIFY(reason->height() >= reason->heightForWidth(reason->width()));
                    for (const auto& bus :
                         {QStringLiteral("bus.w35"), QStringLiteral("bus.load35")})
                        QVERIFY2(reason->text().contains(bus + QStringLiteral(
                            " · unsupplied_bus")),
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
                    auto* calculate =
                        dialog->findChild<QPushButton*>(QStringLiteral("feeder.calculate"));
                    auto* nominal = dialog->findChild<QLabel*>(QStringLiteral("feeder.nominal"));
                    QVERIFY(calculate && calculate->isVisible() && nominal);
                    QTest::mouseClick(calculate, Qt::LeftButton);
                    QTRY_VERIFY_WITH_TIMEOUT(ok->isEnabled(), 300000);
                    QVERIFY(nominal->text().contains(QStringLiteral("bus.load35")));
                    QVERIFY(nominal->text().contains(QStringLiteral("0.4 kV")));
                    q->selectAll();
                    QTest::keyClicks(q, QStringLiteral("18"));
                    QVERIFY(!ok->isEnabled());
                    QVERIFY(nominal->text().isEmpty());
                    QTest::mouseClick(calculate, Qt::LeftButton);
                    QTRY_VERIFY_WITH_TIMEOUT(ok->isEnabled(), 300000);
                    QVERIFY(nominal->text().contains(QStringLiteral("48.4665 kVA")));
                    QVERIFY(nominal->text().contains(QStringLiteral("inductive")));
                    QVERIFY(nominal->toolTip().contains(QStringLiteral("pf=P/S")));
                }
                submitted = true;
                QTest::mouseClick(ok, Qt::LeftButton);
                QCOMPARE(dialog->result(), int(QDialog::Accepted));
                close.dismiss();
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
                QVERIFY(tabs && tabs->count() == 4);
                auto* series = qobject_cast<QTableWidget*>(tabs->widget(3));
                QVERIFY(series);
                QCOMPARE(series->rowCount(), 6);
                QCOMPARE(series->columnCount(), 10);
                const auto phases = series->findItems(QStringLiteral("W21"), Qt::MatchExactly);
                QCOMPARE(phases.size(), 3);
                for (int k = 0; k < 3; ++k) {
                    const auto row = phases.at(k)->row();
                    QCOMPARE(series->item(row, 1)->text(), QStringLiteral("ABC").mid(k, 1));
                    QVERIFY(series->item(row, 8)->data(Qt::UserRole).toDouble() > 0.0);
                    QVERIFY(series->item(row, 9)->data(Qt::UserRole).toDouble() > 0.0);
                }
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
            plotStudy(window,
                      client,
                      opened().value(QStringLiteral("project_id")).toString(),
                      output,
                      file,
                      false);
        };
        const auto base = QStringLiteral("Base");
        const auto peak = QStringLiteral("Peak");
        const auto showPanel = [&] {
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
        };
        const auto before = window.semanticRevision();
        if (journey != Journey::Editor) {
            solve(base, 0.39259685, 55.70873, QStringLiteral("base"));
            solve(peak, 0.38850879, 83.70728, QStringLiteral("peak"), Activation::KeypadEnter);
        }
        if (QTest::currentTestFailed())
            return;
        if (journey != Journey::Full) {
            showPanel();
            auto* drawing = window.drawingWorkspace();
            auto* surface = drawing->interactionSurface();
            const auto photograph = [&](const QString& state) {
                auto* label =
                    window.findChild<QLabel*>(QStringLiteral("aimora.canvas.contact.state"));
                QVERIFY(label);
                QVERIFY(drawing->replaceSelectionForSemanticIds({QStringLiteral("Q35")}));
                QTRY_VERIFY_WITH_TIMEOUT(
                    label->isVisible() && label->text() == QStringLiteral("Q35 · ") + state,
                        90000);
                QVERIFY(drawing->zoomToExtents());
                QEvent leave{QEvent::Leave};
                QApplication::sendEvent(surface, &leave);
                const auto captureState = [&](bool selected, bool detail = false) {
                    for (auto mode : {aimora::studio::themes::ThemeMode::Light,
                                      aimora::studio::themes::ThemeMode::Dark}) {
                        auto* rendered = drawing->sceneSurface();
                        const auto frame = rendered->statistics().renderedFrames;
                        const bool changing = theme.effectiveMode() != mode;
                        theme.setRequestedMode(mode);
                        if (changing &&
                            rendered->backend() ==
                                aimora::studio::renderer::RendererBackend::AcceleratedRhi)
                            QTRY_VERIFY(rendered->statistics().renderedFrames > frame);
                        qInfo() << "Contact renderer" << int(rendered->backend())
                                << rendered->statistics().renderedFrames;
                        const auto suffix = mode == aimora::studio::themes::ThemeMode::Light
                                                ? QStringLiteral("-light.png")
                                                : QStringLiteral("-dark.png");
                        if (selected) {
                            auto* preview = window.findChild<QLabel*>(
                                QStringLiteral("aimora.inspector.model.symbol"));
                            QVERIFY(preview && preview->isVisible());
                            const auto icon = preview->pixmap().toImage();
                            double ratio = 0;
                            for (int x = 0; x < icon.width(); ++x)
                                for (int y = 0; y < icon.height(); ++y) {
                                    const auto ink = icon.pixelColor(x, y);
                                    if (ink.alpha() > 190)
                                        ratio = std::max(
                                            ratio,
                                            aimora::studio::themes::contrastRatio(
                                                ink, preview->palette().color(QPalette::Window)));
                                }
                            qInfo() << "Q35 model preview contrast" << suffix << ratio;
                            QVERIFY(ratio >= 3.0);
                        }
                        const auto picture = window.grab();
                        if (!output.isEmpty())
                            QVERIFY(picture.save(QDir(output).filePath(
                                state + (detail ? QStringLiteral("-detail") : QString{}) +
                                (selected ? QStringLiteral("-selected")
                                          : QStringLiteral("-plain")) +
                                suffix)));
                        if (!selected) {
                            const auto image = picture.toImage();
                            const auto pos =
                                surface->mapTo(&window,
                                               drawing->precisionViewport()
                                                   .pixelPoint(QPointF(450, 250), surface->size())
                                                   .toPoint());
                            const auto dpr = picture.devicePixelRatio();
                            const auto center = (QPointF(pos) * dpr).toPoint();
                            const int extent = qCeil(2 * dpr);
                            double contrast = 0;
                            for (int x = -extent; x <= extent; ++x)
                                for (int y = -extent; y <= extent; ++y) {
                                    const auto pixel = center + QPoint(x, y);
                                    QVERIFY(image.valid(pixel));
                                    contrast = std::max(contrast,
                                                        aimora::studio::themes::contrastRatio(
                                                            image.pixelColor(pixel),
                                                            drawing->themeTokens().canvas));
                                }
                            qInfo() << "Q35 incoming lead contrast" << suffix << contrast << pos;
                            QVERIFY(contrast >= 3.0);
                        }
                    }
                };
                captureState(true);
                QVERIFY(drawing->zoomToSelection());
                captureState(true, true);
                QVERIFY(drawing->zoomToExtents());
                QVERIFY(drawing->replaceSelectionForSemanticIds({QStringLiteral("L35")}));
                QTRY_VERIFY_WITH_TIMEOUT(
                    !label->isVisible() && window.schemaInspector()->document() &&
                        window.schemaInspector()->document()->identity.assetId ==
                            QStringLiteral("L35"),
                    90000);
                captureState(false);
            };
            photograph(QStringLiteral("CLOSED"));
            if (QTest::currentTestFailed())
                return;
            switchContact(window, client, QStringLiteral("Q35"), false, true);
            if (QTest::currentTestFailed())
                return;
            photograph(QStringLiteral("OPEN"));
            if (QTest::currentTestFailed())
                return;
            choose(base, false, false);
            choose(peak, false, false);
            const auto replay = [&](QStringView key, const QString& state) {
                auto* action = window.commandAction(key);
                QVERIFY(action && action->isEnabled());
                const auto prior = window.semanticRevision();
                action->trigger();
                QTRY_VERIFY_WITH_TIMEOUT(window.semanticRevision() != prior, 180000);
                QVERIFY(!results->isEnabled());
                QVERIFY(drawing->replaceSelectionForSemanticIds({QStringLiteral("Q35")}));
                auto* label =
                    window.findChild<QLabel*>(QStringLiteral("aimora.canvas.contact.state"));
                QTRY_VERIFY_WITH_TIMEOUT(
                    label && label->isVisible() && label->text().endsWith(state), 90000);
            };
            replay(u"edit.undo", QStringLiteral("CLOSED"));
            replay(u"edit.redo", QStringLiteral("OPEN"));
            if (QTest::currentTestFailed())
                return;
            QVERIFY(window.saveDrawingProject());
            QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified(), 180000);
            const auto saved = root.filePath(QStringLiteral("open.aimora.yaml"));
            QVERIFY(QFile::copy(path, saved));
            replies.clear();
            QVERIFY(window.openDrawingProject(saved));
            QTRY_VERIFY_WITH_TIMEOUT(!opened().isEmpty(), 240000);
            QVERIFY(!results->isEnabled());
            choose(base, false, false);
            if (opened().value(QStringLiteral("drawing_view_id")).toString() !=
                QStringLiteral("model.panel"))
                showPanel();
            switchContact(window, client, QStringLiteral("Q35"), true, false);
            if (journey != Journey::Editor) {
                solve(base, 0.39259685, 55.70873, QStringLiteral("restored-base"));
                solve(peak, 0.38850879, 83.70728, QStringLiteral("restored-peak"));
            } else {
                QVERIFY(!results->isEnabled());
                QVERIFY(run->isEnabled());
            }
            service.stop();
            QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
            return;
        }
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
        showPanel();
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
        // A preview on the selected panel load must leave the solved point intact on Cancel.
        QVERIFY(window.drawingWorkspace()->replaceSelectionForSemanticIds({QStringLiteral("L35")}));
        auto* inspector = window.schemaInspector();
        QPushButton* embedded = nullptr;
        const auto ready = [&]() {
            const auto* doc = inspector->document();
            embedded =
                inspector->findChild<QPushButton*>(QStringLiteral("aimora.inspector.calculate"));
            if (doc && doc->identity.assetId == QStringLiteral("L35") && embedded) {
                for (auto* parent = embedded->parentWidget(); parent;
                     parent = parent->parentWidget()) {
                    if (auto* area = qobject_cast<QScrollArea*>(parent)) {
                        area->ensureWidgetVisible(embedded, 0, 20);
                        break;
                    }
                }
            }
            return doc && doc->identity.assetId == QStringLiteral("L35") && embedded &&
                   embedded->isEnabled() && embedded->isVisible() &&
                   embedded->visibleRegion().contains(embedded->rect().center()) &&
                   inspector->childAt(embedded->mapTo(inspector, embedded->rect().center())) ==
                       embedded;
        };
        QTRY_VERIFY_WITH_TIMEOUT(ready(), 90000);
        qInfo() << "L35 calculator hit" << embedded->geometry()
                << embedded->visibleRegion().boundingRect();
        bool previewed = false;
        {
            QObject interaction;
            QTimer::singleShot(0, &interaction, [&]() {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                auto close = qScopeGuard([dialog]() { dialog->reject(); });
                QCOMPARE(dialog->objectName(), QStringLiteral("feeder.scenario"));
                auto* cases = dialog->findChild<QComboBox*>(QStringLiteral("feeder.case"));
                auto* loads = dialog->findChild<QComboBox*>(QStringLiteral("feeder.load"));
                auto* active = dialog->findChild<QLineEdit*>(QStringLiteral("feeder.active"));
                auto* calculate =
                    dialog->findChild<QPushButton*>(QStringLiteral("feeder.calculate"));
                auto* nominal = dialog->findChild<QLabel*>(QStringLiteral("feeder.nominal"));
                QVERIFY(cases && loads && active && calculate && nominal);
                cases->setCurrentText(peak);
                QCOMPARE(loads->count(), 1);
                QCOMPARE(loads->currentText(), QStringLiteral("L35"));
                QCOMPARE(active->text(), QStringLiteral("60"));
                QTest::mouseClick(calculate, Qt::LeftButton);
                QTRY_VERIFY_WITH_TIMEOUT(nominal->text().contains(QStringLiteral("65 kVA")), 90000);
                QVERIFY(nominal->text().contains(QStringLiteral("bus.load35")));
                if (!output.isEmpty())
                    QVERIFY(dialog->grab().save(
                        QDir(output).filePath(QStringLiteral("load-preview.png"))));
                auto* buttons = dialog->findChild<QDialogButtonBox*>();
                QVERIFY(buttons);
                auto* apply = buttons->button(QDialogButtonBox::Ok);
                QVERIFY(apply && apply->isEnabled());
                // Dispatch synchronously, then invalidate before processing socket events.
                QTRY_COMPARE_WITH_TIMEOUT(client.pendingRequestCount(), qsizetype{0}, 90000);
                QSignalSpy late{&client, &ServiceClient::responseReceived};
                calculate->click();
                QCOMPARE(client.pendingRequestCount(), qsizetype{1});
                cases->setCurrentText(base);
                QCOMPARE(active->text(), QStringLiteral("45"));
                QVERIFY(late.isEmpty());
                QTRY_COMPARE_WITH_TIMEOUT(late.size(), qsizetype{1}, 90000);
                QVERIFY(late.first().at(1).toBool());
                const auto old = late.first().at(2).toJsonObject();
                QCOMPARE(old.value(QStringLiteral("asset")).toString(), QStringLiteral("L35"));
                QCOMPARE(old.value(QStringLiteral("scenario")).toString(), peak);
                QCOMPARE(old.value(QStringLiteral("apparent_kva")).toDouble(), 65.0);
                QVERIFY(nominal->text().isEmpty() && nominal->toolTip().isEmpty());
                QVERIFY(!apply->isEnabled());
                late.clear();
                calculate->click();
                QCOMPARE(client.pendingRequestCount(), qsizetype{1});
                active->setText(QStringLiteral("46"));
                QVERIFY(late.isEmpty());
                QTRY_COMPARE_WITH_TIMEOUT(late.size(), qsizetype{1}, 90000);
                QVERIFY(late.first().at(1).toBool());
                const auto prior = late.first().at(2).toJsonObject();
                QCOMPARE(prior.value(QStringLiteral("scenario")).toString(), base);
                QVERIFY(std::abs(prior.value(QStringLiteral("apparent_kva")).toDouble() -
                                 48.46648) < 0.00001);
                QCOMPARE(active->text(), QStringLiteral("46"));
                QVERIFY(nominal->text().isEmpty() && nominal->toolTip().isEmpty());
                QVERIFY(!apply->isEnabled());
                calculate->click();
                QTRY_VERIFY_WITH_TIMEOUT(apply->isEnabled(), 90000);
                QVERIFY(nominal->text().contains(QStringLiteral("49.3964 kVA")));
                previewed = true;
            });
            QTest::mouseClick(embedded, Qt::LeftButton);
        }
        QVERIFY(previewed);
        QCOMPARE(window.semanticRevision(), revision);
        QVERIFY(results->isEnabled());
        QVERIFY(!window.isWindowModified());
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
        const auto q35 = QStringLiteral("Q35");
        switchContact(window, client, q35, false, true);
        if (QTest::currentTestFailed())
            return;
        choose(base, false, false);
        for (auto mode :
             {aimora::studio::themes::ThemeMode::Light, aimora::studio::themes::ThemeMode::Dark}) {
            theme.setRequestedMode(mode);
            const auto captureContact = [&](const QString& state) {
                if (!output.isEmpty()) {
                    const auto suffix = mode == aimora::studio::themes::ThemeMode::Light
                                            ? QStringLiteral("-light.png")
                                            : QStringLiteral("-dark.png");
                    QVERIFY(window.grab().save(QDir(output).filePath(state + suffix)));
                }
            };
            const auto position = [&] {
                return window.findChild<QLabel*>(QStringLiteral("aimora.canvas.contact.state"))
                    ->text();
            };
            QCOMPARE(position(), QStringLiteral("Q35 · OPEN"));
            captureContact(QStringLiteral("Q35-open"));
            switchContact(window, client, q35, true, false);
            if (QTest::currentTestFailed())
                return;
            QCOMPARE(position(), QStringLiteral("Q35 · CLOSED"));
            captureContact(QStringLiteral("Q35-closed"));
            if (mode == aimora::studio::themes::ThemeMode::Light)
                switchContact(window, client, q35, false, true);
            if (QTest::currentTestFailed())
                return;
        }
        solve(base, 0.39179711, 60.18036, QStringLiteral("reclosed"));
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 15000);
    }
};
QTEST_MAIN(FeederIntegrationTests)
#include "feeder_integration_tests.moc"
