// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/inspector/schema_inspector_widget.hpp"
#include "aimora/studio/protocol/generated/service_protocol.hpp"
#include "aimora/studio/protocol/service_client.hpp"
#include "aimora/studio/shell/local_service_configuration.hpp"
#include "aimora/studio/shell/studio_shell.hpp"

#include <QAction>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QFormLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <cmath>

namespace aimora::studio::shell {
void StudioMainWindow::showSeriesCalculator() {
    if (!projectClient_ || !projectClient_->isReady())
        return;
    if (schemaInspector_->hasLocalEdits()) {
        showDrawingRejection(
            tr("Apply or revert the pending Inspector changes before calculating."));
        return;
    }
    const auto revision = semanticRevision_;
    const auto project = semanticProjectId_;
    const auto identity = drawingInspectionIdentity(drawingWorkspace_->selection().selectedIds());
    QDialog dialog{this};
    dialog.setObjectName(QStringLiteral("calculator.cable.dialog"));
    dialog.setWindowTitle(tr("Series Calculator"));
    QFormLayout form{&dialog};
    QLineEdit asset;
    asset.setObjectName(QStringLiteral("calculator.asset"));
    if (identity)
        asset.setText(identity->assetId);
    form.addRow(tr("Equipment &ID"), &asset);
    QComboBox scenario;
    scenario.setObjectName(QStringLiteral("calculator.scenario"));
    scenario.addItems(transientSetup_.value(QStringLiteral("balanced_feeder")).toObject().keys());
    scenario.setCurrentIndex(-1);
    scenario.setPlaceholderText(tr("Select an operating point"));
    form.addRow(tr("&Scenario"), &scenario);
    QLineEdit length;
    length.setObjectName(QStringLiteral("calculator.length"));
    length.setPlaceholderText(tr("Cable only. Leave empty to view the saved inputs"));
    form.addRow(tr("&Length (m)"), &length);
    QTableWidget values{0, 4};
    values.setAccessibleName(tr("Series parameters"));
    values.setEditTriggers(QAbstractItemView::NoEditTriggers);
    values.setHorizontalHeaderLabels({tr("Quantity"), tr("Current"), tr("Preview"), tr("Formula")});
    form.addRow(&values);
    QTableWidget sources{0, 6};
    sources.setObjectName(QStringLiteral("calculator.sources"));
    sources.setAccessibleName(tr("Saved calculation inputs and provenance"));
    sources.setEditTriggers(QAbstractItemView::NoEditTriggers);
    sources.setHorizontalHeaderLabels(
        {tr("Saved input"), tr("Value"), tr("Unit"), tr("Access"), tr("Source"), tr("SHA-256")});
    sources.setMinimumHeight(190);
    form.addRow(&sources);
    QLabel message;
    message.setObjectName(QStringLiteral("calculator.message"));
    message.setTextFormat(Qt::PlainText);
    message.setWordWrap(true);
    form.addRow(&message);
    QDialogButtonBox buttons{QDialogButtonBox::Apply | QDialogButtonBox::Cancel};
    auto* preview = buttons.addButton(tr("&Preview"), QDialogButtonBox::ActionRole);
    preview->setObjectName(QStringLiteral("calculator.preview"));
    auto* apply = buttons.button(QDialogButtonBox::Apply);
    apply->setEnabled(false);
    form.addRow(&buttons);
    QString pending;
    QJsonObject reviewed;
    auto clear = [&]() {
        apply->setEnabled(false);
        values.setRowCount(0);
        sources.setRowCount(0);
        length.setEnabled(true);
        apply->setText(tr("Apply"));
        message.clear();
        reviewed = {};
        pending.clear();
    };
    connect(&asset, &QLineEdit::textChanged, &dialog, clear);
    connect(&length, &QLineEdit::textChanged, &dialog, clear);
    connect(&scenario, &QComboBox::currentIndexChanged, &dialog, clear);
    connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    const auto current = [&]() {
        return projectClient_ && projectClient_->isReady() && revision == semanticRevision_ &&
               project == semanticProjectId_ && pendingSemanticRequests_.isEmpty();
    };
    connect(preview, &QPushButton::clicked, &dialog, [&]() {
        if (!pending.isEmpty())
            return;
        clear();
        if (!current()) {
            message.setText(tr("The drawing changed. Reopen the calculator."));
            return;
        }
        if (asset.text().trimmed().isEmpty() || scenario.currentIndex() < 0) {
            message.setText(tr("Choose a scenario and enter a cable or transformer ID."));
            return;
        }
        QJsonArray changes;
        if (!length.text().trimmed().isEmpty())
            changes.append(
                QJsonObject{{QStringLiteral("field"), QStringLiteral("electrical.length")},
                            {QStringLiteral("unit"), QStringLiteral("m")},
                            {QStringLiteral("value"), length.text().trimmed()}});
        pending = projectClient_->sendRequest(
            protocol::generated::Method::CalculatorPreview,
            QJsonObject{{QStringLiteral("project_id"), project},
                        {QStringLiteral("base_revision"), revision},
                        {QStringLiteral("asset"), asset.text().trimmed()},
                        {QStringLiteral("scenario"), scenario.currentText()},
                        {QStringLiteral("updates"), changes}});
        message.setText(pending.isEmpty() ? tr("Could not request preview.") :
            tr("Calculating…"));
    });
    connect(
        projectClient_,
        &protocol::ServiceClient::responseReceived,
        &dialog,
        [&](const QString& id,
            bool ok,
            const QJsonObject& result,
            const QString&,
            const QString& error) {
            if (pending.isEmpty() || id != pending)
                return;
            pending.clear();
            if (!ok) {
                message.setText(error);
                return;
            }
            message.setText(tr("Incomplete or stale calculation. Refresh the drawing."));
            const auto before = result.value(QStringLiteral("current")).toArray();
            const auto after = result.value(QStringLiteral("candidate")).toArray();
            if (!current() || before.size() != after.size() || before.isEmpty() ||
                before.size() > 16 ||
                result.value(QStringLiteral("revision")).toString() != revision ||
                result.value(QStringLiteral("asset")).toString() != asset.text().trimmed() ||
                result.value(QStringLiteral("scenario")).toString() != scenario.currentText() ||
                result.value(QStringLiteral("baseline")).toString().size() != 64 ||
                result.value(QStringLiteral("reviewed")).toString().size() != 64)
                return;
            const auto inputs = result.value(QStringLiteral("inputs")).toArray();
            if (inputs.isEmpty() || inputs.size() > 256)
                return;
            const QStringList columns{QStringLiteral("path"),
                                      QStringLiteral("value"),
                                      QStringLiteral("unit"),
                                      QStringLiteral("access"),
                                      QStringLiteral("source"),
                                      QStringLiteral("digest")};
            for (const auto& input : inputs) {
                const auto row = input.toObject();
                if (row.value(columns.front()).toString().isEmpty() ||
                    row.value(columns.back()).toString().size() != 64)
                    return;
                for (const auto& key : columns) {
                    if (!row.value(key).isString())
                        return;
                }
            }
            const auto display = [](const QJsonObject& row) {
                const auto real = row.value(QStringLiteral("real"));
                const auto imag = row.value(QStringLiteral("imag"));
                if (!real.isDouble() || !imag.isDouble() || !std::isfinite(real.toDouble()) ||
                    !std::isfinite(imag.toDouble()))
                    return QString{};
                auto text = QString::number(real.toDouble(), 'g', 9);
                if (imag.toDouble() != 0)
                    text += QStringLiteral(" + j") + QString::number(imag.toDouble(), 'g', 9);
                return text;
            };
            for (int i = 0; i < before.size(); ++i) {
                const auto a = before.at(i).toObject();
                const auto b = after.at(i).toObject();
                const auto name = a.value(QStringLiteral("name")).toString();
                const auto unit = a.value(QStringLiteral("unit")).toString();
                const auto formula = b.value(QStringLiteral("formula")).toString();
                if (name.isEmpty() || unit.isEmpty() || formula.isEmpty() || display(a).isEmpty() ||
                    display(b).isEmpty() || name != b.value(QStringLiteral("name")).toString() ||
                    unit != b.value(QStringLiteral("unit")).toString()) {
                    values.setRowCount(0);
                    return;
                }
                values.insertRow(i);
                values.setItem(
                    i,
                    0,
                    new QTableWidgetItem{name + QStringLiteral(" (") + unit + QStringLiteral(")")});
                values.setItem(i, 1, new QTableWidgetItem{display(a)});
                values.setItem(i, 2, new QTableWidgetItem{display(b)});
                values.setItem(i, 3, new QTableWidgetItem{formula});
            }
            for (int i = 0; i < inputs.size(); ++i) {
                sources.insertRow(i);
                for (int j = 0; j < columns.size(); ++j) {
                    const auto value = inputs.at(i).toObject().value(columns.at(j)).toString();
                    auto* cell = new QTableWidgetItem{value};
                    sources.setItem(i, j, cell);
                }
            }
            sources.resizeColumnsToContents();
            sources.setColumnWidth(0, 285);
            sources.setColumnWidth(1, 145);
            sources.setColumnWidth(5, 130);
            values.resizeColumnsToContents();
            const bool locked = result.value(QStringLiteral("locked")).toBool(true);
            const bool saved = result.value(QStringLiteral("saved")).toBool(true);
            if (result.value(QStringLiteral("record_only")).toBool()) {
                if (!length.text().trimmed().isEmpty() || !locked || before != after)
                    return;
                const auto primary = result.value(QStringLiteral("nominal_primary_a"));
                const auto secondary = result.value(QStringLiteral("nominal_secondary_a"));
                if (!primary.isDouble() || !secondary.isDouble() ||
                    !std::isfinite(primary.toDouble()) || !std::isfinite(secondary.toDouble())) {
                    clear();
                    message.setText(tr("Missing nominal winding currents. Refresh the drawing."));
                    return;
                }
                length.setEnabled(false);
                message.setText(tr(
                    "Protected nominal test · %1 · %2\nCalculated nominal current · "
                                   "Primary %3 A · Secondary %4 A")
                                    .arg(result.value(QStringLiteral("source")).toString(),
                                         saved ? tr("Recorded") : tr("Review before recording"),
                                         QString::number(primary.toDouble(), 'f', 2),
                                         QString::number(secondary.toDouble(), 'f', 2)));
                reviewed = result;
                apply->setText(tr("Record parameters"));
                apply->setEnabled(!saved && result.value(QStringLiteral("writable")).toBool());
                return;
            }
            message.setText(tr("Saved length %1 m · %2 · %3 · %4")
                                .arg(result.value(QStringLiteral("length_m")).toString(),
                                     result.value(QStringLiteral("source")).toString(),
                                     result.value(QStringLiteral("method")).toString(),
                                     locked ? tr("Locked") : tr("Series only")));
            if (result.value(QStringLiteral("temperature_c")).isNull())
                message.setText(message.text() + tr(" · Fixed resistance, temperature unknown"));
            if (saved)
                message.setText(message.text() + tr(" · Recorded"));
            reviewed = result;
            if (!saved && !locked && before == after && length.text().trimmed().isEmpty()) {
                apply->setText(tr("Record parameters"));
                apply->setEnabled(result.value(QStringLiteral("writable")).toBool());
                return;
            }
            apply->setEnabled(!locked && result.value(QStringLiteral("writable")).toBool() &&
                              before != after && !length.text().trimmed().isEmpty());
        });
    connect(apply, &QPushButton::clicked, &dialog, [&]() {
        if (!current() || reviewed.isEmpty()) {
            clear();
            message.setText(tr("The drawing changed. Reopen the calculator."));
            return;
        }
        commands::CanonicalEditRequest request;
        const bool recordOnly = reviewed.value(QStringLiteral("record_only")).toBool();
        request.commandId = recordOnly ? QStringLiteral("calculator.record_series")
                                       : QStringLiteral("calculator.apply_length");
        request.semanticIds.append(asset.text().trimmed());
        request.attributes =
            QJsonObject{{QStringLiteral("scenario"), scenario.currentText()},
                        {QStringLiteral("baseline"), reviewed.value(QStringLiteral("baseline"))},
                        {QStringLiteral("reviewed"), reviewed.value(QStringLiteral("reviewed"))}};
        if (!recordOnly)
            request.attributes.insert(QStringLiteral("length_m"),
                                      length.text().trimmed().isEmpty()
                                          ? reviewed.value(QStringLiteral("length_m")).toString()
                                          : length.text().trimmed());
        if (dispatchSemanticEdit(request))
            dialog.accept();
        else
            message.setText(tr("Check that the project is writable."));
    });
    dialog.resize(925, 635);
    dialog.exec();
    disconnect(&asset, nullptr, &dialog, nullptr);
    disconnect(&length, nullptr, &dialog, nullptr);
    disconnect(&scenario, nullptr, &dialog, nullptr);
}
} // namespace aimora::studio::shell

namespace aimora::studio::shell {
namespace {
void equipmentDraft(QWidget& parent,
                    protocol::generated::Method operation,
                    protocol::ServiceClient* connected,
                    protocol::ServiceLaunchConfiguration launch) {
    using protocol::ServiceClient;
    using protocol::ServiceProcess;
    using protocol::generated::Method;
    QTemporaryDir root;
    std::unique_ptr<ServiceProcess> local;
    ServiceClient* service = nullptr;
    QDialog dialog{&parent};
    const bool load = operation == Method::CalculatorLoadDraft;
    dialog.setWindowTitle(load ? QObject::tr("Standalone Load Calculator")
                               : QObject::tr("Standalone Cable Calculator"));
    dialog.setObjectName(load ? QStringLiteral("load.draft") : QStringLiteral("cable.draft"));
    QVBoxLayout layout{&dialog};
    QLabel explanation{
        load ? QObject::tr("Balanced three-phase demand at nominal voltage. Positive kvar is "
                           "inductive, negative is capacitive. "
                           "This preview does not run a study or edit a project.")
             : QObject::tr(
                 "Positive-sequence series model · supplied resistance · no temperature "
                           "correction or shunt.\nUse “unknown” for a fixed R1 with "
                               "unspecified "
                           "temperature. This preview does not edit a project.")};
    explanation.setWordWrap(true);
    layout.addWidget(&explanation);
    QTableWidget inputs{0, 3};
    inputs.setObjectName(QStringLiteral("draft.inputs"));
    inputs.setAccessibleName(load ? QObject::tr("Load inputs")
                                  : QObject::tr("Cable and system inputs"));
    inputs.setHorizontalHeaderLabels(
        {QObject::tr("Input"), QObject::tr("Value"), QObject::tr("Unit")});
    inputs.setEditTriggers(QAbstractItemView::NoEditTriggers);
    inputs.horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    layout.addWidget(&inputs, load ? 1 : 3);
    QTableWidget outputs{0, 6};
    outputs.setObjectName(QStringLiteral("draft.outputs"));
    outputs.setAccessibleName(load ? QObject::tr("Nominal load quantities")
                                   : QObject::tr("Series equivalent"));
    outputs.setEditTriggers(QAbstractItemView::NoEditTriggers);
    outputs.setHorizontalHeaderLabels({QObject::tr("Quantity"),
                                       load ? QObject::tr("Value") : QObject::tr("Real"),
                                       QObject::tr("Imaginary"),
                                       QObject::tr("Unit"),
                                       QObject::tr("Formula"),
                                       QObject::tr("Depends on")});
    outputs.setColumnHidden(2, load);
    layout.addWidget(&outputs, 1);
    QLabel status{QObject::tr("Connecting to the local Service…")};
    status.setObjectName(QStringLiteral("draft.status"));
    status.setWordWrap(true);
    status.setTextFormat(Qt::PlainText);
    status.setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout.addWidget(&status);
    QDialogButtonBox buttons{QDialogButtonBox::Close};
    auto* preview = buttons.addButton(QObject::tr("Preview"), QDialogButtonBox::ActionRole);
    preview->setObjectName(QStringLiteral("draft.preview"));
    preview->setEnabled(false);
    layout.addWidget(&buttons);
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QString pending;
    bool changed = false;
    const auto invalidate = [&] {
        changed = true;
        outputs.setRowCount(0);
        status.setToolTip({});
        status.setText(QObject::tr("Preview to calculate the current inputs."));
    };
    const auto request = [&](const QJsonObject& args) {
        if (!service || !service->isReady() || !pending.isEmpty())
            return;
        changed = false;
        pending = service->sendRequest(operation, args);
        preview->setEnabled(pending.isEmpty() && inputs.rowCount() > 0);
        status.setText(pending.isEmpty() ? QObject::tr("Unable to request a preview.")
                                         : QObject::tr("Calculating…"));
    };
    QObject::connect(preview, &QPushButton::clicked, &dialog, [&] {
        invalidate();
        QJsonArray rows;
        for (int i = 0; i < inputs.rowCount(); ++i) {
            auto* widget = inputs.cellWidget(i, 1);
            auto* text = qobject_cast<QLineEdit*>(widget);
            auto* choice = qobject_cast<QComboBox*>(widget);
            if (!text && !choice)
                return;
            rows.append(QJsonObject{
                {QStringLiteral("key"), widget->objectName()},
                {QStringLiteral("value"), text ? text->text().trimmed() : choice->currentText()},
                {QStringLiteral("unit"), inputs.item(i, 2)->text()}});
        }
        request({{QStringLiteral("inputs"), rows}});
    });
    const auto receive = [&](const QString& id,
                             bool ok,
                             const QJsonObject& result,
                             const QString&,
                             const QString& error) {
        if (pending.isEmpty() || id != pending)
            return;
        pending.clear();
        preview->setEnabled(inputs.rowCount() > 0);
        if (changed)
            return;
        status.setText(ok ? QObject::tr("Invalid calculator response.") : error);
        if (!ok)
            return;
        if (inputs.rowCount() == 0) {
            const auto schema = result.value(QStringLiteral("fields")).toArray();
            if (schema.isEmpty() || schema.size() > 32)
                return;
            QSet<QString> keys;
            for (const auto& item : schema) {
                auto row = item.toObject();
                auto key = row.value(QStringLiteral("key")).toString();
                auto label = row.value(QStringLiteral("label")).toString();
                const auto choices = row.value(QStringLiteral("choices")).toArray();
                if (key.isEmpty() || label.isEmpty() || keys.contains(key) || choices.size() > 16 ||
                    !row.value(QStringLiteral("unit")).isString())
                    return;
                keys.insert(key);
                const int i = inputs.rowCount();
                inputs.insertRow(i);
                inputs.setItem(i, 0, new QTableWidgetItem{label});
                inputs.setItem(
                    i, 2, new QTableWidgetItem{row.value(QStringLiteral("unit")).toString()});
                if (choices.isEmpty()) {
                    auto* editor = new QLineEdit(&inputs);
                    editor->setMaxLength(64);
                    editor->setObjectName(key);
                    editor->setAccessibleName(label);
                    inputs.setCellWidget(i, 1, editor);
                    QObject::connect(editor, &QLineEdit::textChanged, &dialog, invalidate);
                } else {
                    auto* combo = new QComboBox(&inputs);
                    combo->setObjectName(key);
                    combo->setAccessibleName(label);
                    for (const auto& v : choices) {
                        if (v.toString().isEmpty())
                            return;
                        combo->addItem(v.toString());
                    }
                    combo->setCurrentIndex(-1);
                    inputs.setCellWidget(i, 1, combo);
                    QObject::connect(combo, &QComboBox::currentIndexChanged, &dialog, invalidate);
                }
            }
            inputs.resizeColumnToContents(0);
            inputs.resizeColumnToContents(2);
            inputs.resizeRowsToContents();
            preview->setEnabled(true);
            status.setText(load ? QObject::tr("Enter all four load inputs.")
                                : QObject::tr("Enter each input and choose the cable state."));
            return;
        }
        const auto values = result.value(QStringLiteral("outputs")).toArray();
        const auto signature = result.value(QStringLiteral("signature")).toString();
        const auto method = result.value(QStringLiteral("method")).toString();
        const auto source = result.value(QStringLiteral("source")).toString();
        const auto direction = result.value(QStringLiteral("reactive_direction")).toString();
        if (load &&
            (source != QStringLiteral("manual.load") ||
             (direction != QStringLiteral("inductive") &&
              direction != QStringLiteral("capacitive") && direction != QStringLiteral("none"))))
            return;
        const auto defined = result.value(QStringLiteral("power_factor_defined"));
        if (load && !defined.isBool())
            return;
        const bool undefinedFactor = load && !defined.toBool();
        if (values.size() != (undefinedFactor ? 2 : 3) ||
            (undefinedFactor && direction != QStringLiteral("none")) || signature.size() != 64 ||
            method.isEmpty() || source.isEmpty())
            return;
        QList<QStringList> rows;
        for (const auto& item : values) {
            auto row = item.toObject();
            QStringList cells;
            if (load) {
                const QStringList expected{QStringLiteral("Apparent power"),
                                           QStringLiteral("Line current"),
                                           QStringLiteral("Power factor")};
                const QStringList units{
                    QStringLiteral("kVA"), QStringLiteral("A"), QStringLiteral("ratio")};
                if (row.value(QStringLiteral("name")).toString() != expected.at(rows.size()) ||
                    row.value(QStringLiteral("unit")).toString() != units.at(rows.size()) ||
                    (undefinedFactor && row.value(QStringLiteral("real")).toDouble(-1) != 0.0))
                    return;
            }
            for (auto key : {"name", "real", "imag", "unit", "formula"}) {
                if (load && QLatin1StringView{key} == QLatin1StringView{"imag"}) {
                    cells << QString{};
                    continue;
                }
                const auto value = row.value(QLatin1StringView{key});
                if (cells.size() == 1 || cells.size() == 2) {
                    if (!value.isDouble() || !std::isfinite(value.toDouble()))
                        return;
                    cells << QString::number(value.toDouble(), 'g', 10);
                } else {
                    if (value.toString().isEmpty())
                        return;
                    cells << value.toString();
                }
            }
            QStringList deps;
            for (const auto& dep : row.value(QStringLiteral("dependencies")).toArray()) {
                if (dep.toString().isEmpty())
                    return;
                deps << dep.toString();
            }
            if (deps.isEmpty())
                return;
            cells << deps.join(QStringLiteral(", "));
            rows.append(cells);
        }
        for (const auto& cells : rows) {
            const int i = outputs.rowCount();
            outputs.insertRow(i);
            for (int j = 0; j < outputs.columnCount(); ++j) {
                auto* cell = new QTableWidgetItem{cells.at(j)};
                cell->setToolTip(cells.at(j));
                outputs.setItem(i, j, cell);
            }
        }
        outputs.resizeColumnsToContents();
        if (load)
            outputs.horizontalHeader()->setStretchLastSection(true);
        else
            outputs.setColumnWidth(5, 270);
        outputs.resizeRowsToContents();
        QString summary;
        if (load) {
            summary = undefinedFactor ? QObject::tr("Power factor undefined at zero demand")
                      : direction == QStringLiteral("none")      ? QObject::tr("No reactive demand")
                      : direction == QStringLiteral("inductive") ? QObject::tr("Inductive")
                                                                 : QObject::tr("Capacitive");
            summary += QStringLiteral("\n");
        }
        status.setToolTip(signature);
        status.setText(summary + source + QStringLiteral(" · ") + method + QStringLiteral(" · ") +
                       (load ? QObject::tr("Calculation %1").arg(signature.left(12)) : signature));
    };
    const auto start = [&](ServiceClient* client) {
        // The modal dialog can outlive the connection. Clear the observer before
        // any queued preview can use a disconnected client.
        service = client;
        if (client) {
            QObject::connect(client, &QObject::destroyed, &dialog, [client, &service]() {
                if (service == client) {
                    service = nullptr;
                }
            });
        }
        if (!service ||
            !service->capabilities().contains(protocol::generated::methodName(operation))) {
            status.setText(
                load
                    ? QObject::tr("This Service lacks the load calculator. Connect to a Service "
                                  "offering calculator.load_draft. Your drawing remains available.")
                    : QObject::tr("The connected Service does not offer this calculator."));
            return;
        }
        QObject::connect(client, &ServiceClient::responseReceived, &dialog, receive);
        QObject::connect(client, &ServiceClient::stateChanged, &dialog, [&](ServiceClient::State) {
            if (service && service->isReady())
                return;
            pending.clear();
            invalidate();
            preview->setEnabled(false);
            status.setText(QObject::tr("Service disconnected. Reopen this calculator."));
        });
        request({});
    };
    if (connected)
        start(connected);
    else if (root.isValid()) {
        launch.allowedRoots = {root.path()};
        launch.maximumAutomaticRestarts = 0;
        local = std::make_unique<ServiceProcess>(launch);
        QObject::connect(local.get(), &ServiceProcess::ready, &dialog, start);
        QObject::connect(local.get(),
                         &ServiceProcess::failed,
                         &dialog,
                         [&](const QString&, const QString& error) { status.setText(error); });
        local->start();
    } else
        status.setText(QObject::tr("Unable to create a temporary Service directory."));
    dialog.resize(load ? 700 : 870, load ? 416 : 760);
    dialog.exec();
    if (service) {
        QObject::disconnect(service, nullptr, &dialog, nullptr);
        service = nullptr;
    }
    if (local && local->state() != ServiceProcess::State::Stopped &&
        local->state() != ServiceProcess::State::Failed) {
        QObject::disconnect(local.get(), nullptr, &dialog, nullptr);
        QEventLoop shutdown;
        QObject::connect(local.get(), &ServiceProcess::stopped, &shutdown, &QEventLoop::quit);
        QObject::connect(local.get(), &ServiceProcess::failed, &shutdown, &QEventLoop::quit);
        local->stop();
        if (local->state() == ServiceProcess::State::Stopping)
            shutdown.exec(QEventLoop::ExcludeUserInputEvents);
    }
}
} // namespace
void StudioMainWindow::configureDraftCalculators(
    const protocol::ServiceLaunchConfiguration& configuration, QSettings& settings) {
    using protocol::generated::Method;
    const auto setup = [&](QStringView key, Method method) {
        auto* action = commandAction(key);
        action->setEnabled(true);
        connect(action, &QAction::triggered, this, [this, configuration, &settings, method] {
            auto launch = configuration;
            if (!projectClient_ && launch.program.isEmpty()) {
                const auto configured = configureLocalDrawingService(*this, settings);
                if (!configured)
                    return;
                launch = *configured;
            }
            equipmentDraft(*this, method, projectClient_, launch);
        });
    };
    setup(QStringView{u"calculator.draft"}, Method::CalculatorCableDraft);
    setup(QStringView{u"calculator.load-draft"}, Method::CalculatorLoadDraft);
}
} // namespace aimora::studio::shell
