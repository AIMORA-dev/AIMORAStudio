// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/protocol/generated/service_protocol.hpp"
#include "aimora/studio/protocol/service_client.hpp"
#include "aimora/studio/shell/drawing_scene_transport.hpp"
#include "aimora/studio/shell/studio_shell.hpp"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSet>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>
#include <cmath>

namespace aimora::studio::shell {
namespace {
class FeederResultTable final : public QTableWidget {
  public:
    using QTableWidget::QTableWidget;

  protected:
    void keyPressEvent(QKeyEvent* event) override {
        // On macOS Return normally starts cell editing, even for this read-only table.
        if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
            (event->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier) {
            event->accept();
            if (!event->isAutoRepeat() && currentIndex().isValid())
                emit cellActivated(currentRow(), currentColumn());
            return;
        }
        QTableWidget::keyPressEvent(event);
    }
};
} // namespace

// Service supplies the original label alongside each temporary study annotation.
// Restore just those strings so a failed run cannot leave the previous case visible.
static bool restoreLabels(QJsonObject& scene) {
    auto items = scene.value(QStringLiteral("items")).toArray();
    bool changed = false;
    for (qsizetype i = 0; i < items.size(); ++i) {
        auto item = items.at(i).toObject();
        auto original = item.take(QStringLiteral("unstudied_text"));
        if (!original.isString())
            continue;
        item.insert(QStringLiteral("text"), original);
        items[i] = item;
        changed = true;
    }
    if (changed)
        scene.insert(QStringLiteral("items"), items);
    return changed;
}

void StudioMainWindow::clearConductorResults() {
    if (!hasConductorStudy())
        return;
    lastTransientResult_ = {};
    auto payload = activeDrawingScenePayload_;
    bool changed = restoreLabels(payload);
    auto paper = payload.value(QStringLiteral("paper")).toObject();
    auto views = paper.value(QStringLiteral("viewports")).toArray();
    for (qsizetype i = 0; i < views.size(); ++i) {
        auto viewport = views.at(i).toObject();
        auto model = viewport.value(QStringLiteral("model")).toObject();
        if (restoreLabels(model)) {
            viewport.insert(QStringLiteral("model"), model);
            views[i] = viewport;
            changed = true;
        }
    }
    if (!changed)
        return;
    if (!views.isEmpty()) {
        paper.insert(QStringLiteral("viewports"), views);
        payload.insert(QStringLiteral("paper"), paper);
    }
    auto decoded = decodeDrawingScene(payload,
                                      themeController_.tokens().textPrimary,
                                      plotLineweightPreview_,
                                      themeController_.tokens().canvas);
    activeDrawingScenePayload_ = decoded.scene ? payload : QJsonObject{};
    drawingWorkspace_->setPresentationScene(std::move(decoded.scene));
}

bool StudioMainWindow::hasConductorStudy() const {
    return transientSetup_.value(QStringLiteral("conductor_feeder")).isObject();
}

QJsonObject StudioMainWindow::feederScenarios() const {
    return transientSetup_
        .value(hasConductorStudy() ? QStringLiteral("conductor_feeder")
                                   : QStringLiteral("balanced_feeder"))
        .toObject();
}

void StudioMainWindow::switchFeederLink() {
    const auto revision = semanticRevision_;
    const auto project = semanticProjectId_;
    const auto links = transientSetup_.value(QStringLiteral("switchable_links")).toObject();
    QDialog dialog{this};
    dialog.setWindowTitle(tr("Cable Switching State"));
    QFormLayout form{&dialog};
    QComboBox link;
    link.setObjectName(QStringLiteral("feeder.link"));
    for (auto it = links.begin(); it != links.end(); ++it) {
        if (it.key().isEmpty() || !it.value().isBool())
            return;
        link.addItem(it.key(), it.value().toBool());
    }
    form.addRow(tr("Cable"), &link);
    QComboBox state;
    state.setObjectName(QStringLiteral("feeder.state"));
    state.addItem(tr("Open"), false);
    state.addItem(tr("Closed"), true);
    form.addRow(tr("State"), &state);
    QLabel note(tr("Applies to both scenarios. Clears recorded series parameters for this cable "
                   "and current results."));
    note.setWordWrap(true);
    form.addRow(&note);
    QDialogButtonBox buttons{QDialogButtonBox::Ok | QDialogButtonBox::Cancel};
    form.addRow(&buttons);
    connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    const auto refresh = [&] {
        buttons.button(QDialogButtonBox::Ok)
            ->setEnabled(link.currentIndex() >= 0 && state.currentIndex() >= 0 &&
                         state.currentData() != link.currentData());
    };
    const auto select = [&] {
        state.setCurrentIndex(state.findData(link.currentData()));
        refresh();
    };
    connect(&link, &QComboBox::currentIndexChanged, &dialog, select);
    connect(&state, &QComboBox::currentIndexChanged, &dialog, refresh);
    select();
    dialog.resize(400, dialog.sizeHint().height());
    const auto choice = dialog.exec();
    disconnect(&link, nullptr, &dialog, nullptr);
    disconnect(&state, nullptr, &dialog, nullptr);
    if (choice != QDialog::Accepted)
        return;
    if (revision != semanticRevision_ || project != semanticProjectId_ ||
        !pendingTransientStudy_.isEmpty() || !pendingSemanticRequests_.isEmpty()) {
        statusBar()->showMessage(tr("Reopen the switching dialog after the project refreshes."));
        return;
    }
    commands::CanonicalEditRequest request;
    request.commandId = QStringLiteral("study.switch_link");
    request.semanticIds.append(link.currentText());
    request.attributes = QJsonObject{{QStringLiteral("closed"), state.currentData().toBool()}};
    if (!dispatchSemanticEdit(request))
        statusBar()->showMessage(tr("Check cable access and project connection."));
}

void StudioMainWindow::chooseFeederCase(bool edit, QString loadId,
                                       const QString& proposedCase, const QString& proposedP,
                                       const QString& proposedQ) {
    const bool suggestion = !proposedCase.isEmpty();
    const auto originalView = semanticDrawingViewId_;
    const auto* originalClient = projectClient_;
    const auto cases = feederScenarios();
    const bool phase = hasConductorStudy();
    const QString revision = semanticRevision_;
    QDialog dialog{this};
    dialog.setObjectName(QStringLiteral("feeder.scenario"));
    dialog.setWindowTitle(phase  ? (edit ? tr("Edit Leg Demand") : tr("Unbalanced Power Flow"))
                          : edit ? tr("Edit Load Demand")
                                 : tr("Balanced Power Flow"));
    QFormLayout form{&dialog};
    QComboBox scenario;
    scenario.addItems(cases.keys());
    scenario.setCurrentIndex(-1);
    scenario.setPlaceholderText(tr("Choose an operating point"));
    scenario.setObjectName(QStringLiteral("feeder.case"));
    form.addRow(tr("&Scenario"), &scenario);
    QLineEdit active;
    QLineEdit reactive;
    QComboBox loads;
    QComboBox conductors;
    conductors.setObjectName(QStringLiteral("feeder.conductors"));
    QLabel connection;
    connection.setObjectName(QStringLiteral("feeder.connection"));
    connection.setTextFormat(Qt::PlainText);
    if (edit) {
        loads.setObjectName(QStringLiteral("feeder.load"));
        active.setObjectName(QStringLiteral("feeder.active"));
        reactive.setObjectName(QStringLiteral("feeder.reactive"));
        form.addRow(tr("&Load"), &loads);
        if (phase) {
            form.addRow(tr("Saved connection"), &connection);
            form.addRow(tr("Both scenarios"), &conductors);
        }
        form.addRow(phase ? tr("&Active power (W)") : tr("&Active power (kW)"), &active);
        form.addRow(phase ? tr("&Reactive power (var)") : tr("&Reactive power (kvar)"), &reactive);
    }
    QLabel guidance;
    guidance.setObjectName(QStringLiteral("feeder.guidance"));
    guidance.setTextFormat(Qt::PlainText);
    guidance.setWordWrap(true);
    form.addRow(&guidance);
    QDialogButtonBox buttons{QDialogButtonBox::Ok | QDialogButtonBox::Cancel};
    auto* accept = buttons.button(QDialogButtonBox::Ok);
    if (edit && phase) {
        // Reserve the longer action before showing the dialog or changing the pair.
        accept->setText(tr("Reconnect and apply"));
        accept->setMinimumWidth(accept->sizeHint().width());
    }
    accept->setText(edit ? tr("Apply") : tr("Run"));
    accept->setEnabled(false);
    const auto project = semanticProjectId_;
    QPushButton calculate{tr("Calculate at nominal voltage")};
    QLabel nominal;
    QString pending;
    QJsonObject review;
    bool reviewing = false;
    QObject previewContext;
    const bool loadPreview = edit && !phase && projectClient_ &&
                             cases.value(QStringLiteral("Base"))
                                 .toObject()
                                 .value(QStringLiteral("nominal_load_preview"))
                                 .toBool() &&
                             cases.value(QStringLiteral("Peak"))
                                 .toObject()
                                 .value(QStringLiteral("nominal_load_preview"))
                                 .toBool();
    if (suggestion && (!edit || phase || !loadPreview ||
                       !transientSetup_.value(QStringLiteral("can_edit_demand")).toBool() ||
                       !projectClient_->capabilities().contains(
                           QStringLiteral("calculator.branch")))) {
        statusBar()->showMessage(tr("The load preview service is unavailable."));
        return;
    }
    if (loadPreview &&
        projectClient_->capabilities().contains(QStringLiteral("calculator.branch"))) {
        calculate.setObjectName(QStringLiteral("feeder.calculate"));
        calculate.setAutoDefault(false);
        nominal.setObjectName(QStringLiteral("feeder.nominal"));
        nominal.setTextFormat(Qt::PlainText);
        nominal.setWordWrap(true);
        form.addRow(&calculate);
        form.addRow(&nominal);
        const auto invalidate = [&]() {
            pending.clear();
            review = {};
            nominal.clear();
            nominal.setToolTip({});
            if (reviewing)
                accept->setEnabled(false);
        };
        connect(&active, &QLineEdit::textChanged, &previewContext, invalidate);
        connect(&reactive, &QLineEdit::textChanged, &previewContext, invalidate);
        connect(&loads, &QComboBox::currentIndexChanged, &previewContext, invalidate);
        connect(&scenario, &QComboBox::currentIndexChanged, &previewContext, invalidate);
        const auto current = [&, client = projectClient_]() {
            return projectClient_ == client && client->isReady() && project == semanticProjectId_ &&
                   revision == semanticRevision_ && pendingSemanticRequests_.isEmpty();
        };
        connect(&calculate, &QPushButton::clicked, &previewContext, [&, current, invalidate]() {
            if (!pending.isEmpty())
                return;
            reviewing = true;
            invalidate();
            if (!current() || loads.currentIndex() < 0 || scenario.currentIndex() < 0) {
                nominal.setText(tr("Select a load and scenario in the current drawing."));
                return;
            }
            const auto update = [](const QString& field, const QString& unit, const QString& text) {
                return QJsonObject{{QStringLiteral("field"), field},
                                   {QStringLiteral("unit"), unit},
                                   {QStringLiteral("value"), text.trimmed()}};
            };
            const QJsonArray fields{
                update(QStringLiteral("demand.active"), QStringLiteral("kW"), active.text()),
                update(QStringLiteral("demand.reactive"), QStringLiteral("kvar"), reactive.text())};
            pending = projectClient_->sendRequest(
                protocol::generated::Method::CalculatorPreview,
                QJsonObject{{QStringLiteral("project_id"), project},
                            {QStringLiteral("base_revision"), revision},
                            {QStringLiteral("asset"), loads.currentText()},
                            {QStringLiteral("scenario"), scenario.currentText()},
                            {QStringLiteral("updates"), fields}});
            nominal.setText(pending.isEmpty() ? tr("Could not request calculation.")
                                              : tr("Calculating…"));
        });
        connect(
            projectClient_,
            &protocol::ServiceClient::responseReceived,
            &previewContext,
            [&, current](const QString& id,
                         bool ok,
                         const QJsonObject& result,
                         const QString&,
                         const QString& error) {
                if (pending.isEmpty() || id != pending)
                    return;
                pending.clear();
                if (!ok) {
                    nominal.setText(error);
                    return;
                }
                nominal.setText(tr("Calculation incomplete or stale. Reopen this dialog."));
                const auto pf = result.value(QStringLiteral("power_factor"));
                const auto finite = [](const QJsonValue& v) {
                    return v.isDouble() && std::isfinite(v.toDouble());
                };
                if (!current() || result.value(QStringLiteral("revision")).toString() != revision ||
                    result.value(QStringLiteral("scenario")).toString() != scenario.currentText() ||
                    result.value(QStringLiteral("asset")).toString() != loads.currentText() ||
                    result.value(QStringLiteral("bus")).toString().isEmpty() ||
                    (!pf.isNull() && !finite(pf)))
                    return;
                for (const auto& key : {QStringLiteral("apparent_kva"),
                                        QStringLiteral("nominal_kv_ll"),
                                        QStringLiteral("nominal_current_a")})
                    if (!finite(result.value(key)))
                        return;
                const auto baseline = result.value(QStringLiteral("baseline")).toString();
                const auto reviewed = result.value(QStringLiteral("reviewed")).toString();
                if (baseline.size() != 64 || reviewed.size() != 64)
                    return;
                const auto direction =
                    result.value(QStringLiteral("reactive_direction")).toString();
                if (direction != QStringLiteral("inductive") &&
                    direction != QStringLiteral("capacitive") &&
                    direction != QStringLiteral("none"))
                    return;
                QStringList formulas;
                for (const auto& item : result.value(QStringLiteral("formulas")).toArray()) {
                    if (item.toString().isEmpty())
                        return;
                    formulas.append(item.toString());
                }
                if (formulas.size() != (pf.isNull() ? 2 : 3))
                    return;
                review = {{QStringLiteral("baseline"), baseline},
                          {QStringLiteral("reviewed"), reviewed}};
                nominal.setText(
                    tr("%1 · %2 kV line-to-line (nominal)\n%3 kVA · %4 A · PF %5 · %6")
                        .arg(result.value(QStringLiteral("bus")).toString())
                        .arg(result.value(QStringLiteral("nominal_kv_ll")).toDouble(), 0, 'g', 6)
                        .arg(result.value(QStringLiteral("apparent_kva")).toDouble(), 0, 'g', 6)
                        .arg(
                            result.value(QStringLiteral("nominal_current_a")).toDouble(), 0, 'g', 6)
                        .arg(pf.isNull() ? tr("undefined") : QString::number(pf.toDouble(), 'g', 6))
                        .arg(direction == QStringLiteral("none") ? tr("no reactive demand")
                                                                 : direction));
                nominal.setToolTip(formulas.join(QChar::LineFeed));
                accept->setEnabled(true);
                dialog.adjustSize();
            });
    }
    form.addRow(&buttons);
    connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(&conductors, &QComboBox::currentIndexChanged, &dialog, [&]() {
        const auto changing = conductors.currentIndex() > 0;
        accept->setText(changing ? tr("Reconnect and apply") : tr("Apply"));
        guidance.setText(changing ? tr("This rewires the load for both Base and Peak. Only the "
                                       "selected scenario changes demand.")
                                  : tr("Demand applies only to the selected scenario."));
    });
    connect(&loads, &QComboBox::currentIndexChanged, &dialog, [&]() {
        const auto row = loads.currentData().toJsonObject();
        if (phase) {
            conductors.clear();
            conductors.addItem(tr("Keep existing connection"));
            const auto leg = row.value(QStringLiteral("phase")).toString();
            const auto back = row.value(QStringLiteral("return_conductor")).toString();
            const auto bus = row.value(QStringLiteral("bus")).toString();
            if (leg.isEmpty() || back.isEmpty() || bus.isEmpty()) {
                connection.clear();
                active.clear();
                reactive.clear();
                accept->setEnabled(false);
                return;
            }
            connection.setText(tr("%1–%2 at %3").arg(leg, back, bus));
            for (const auto& pair : row.value(QStringLiteral("connections")).toArray()) {
                const auto pairData = pair.toObject();
                const auto first = pairData.value(QStringLiteral("phase")).toString();
                const auto second = pairData.value(QStringLiteral("return_conductor")).toString();
                if (first.isEmpty() || second.isEmpty() || (first == leg && second == back))
                    continue;
                conductors.addItem(tr("%1–%2").arg(first, second), pairData);
            }
            conductors.setEnabled(conductors.count() > 1);
            accept->setEnabled(true);
        }
        active.setText(row.value(QStringLiteral("p_text")).toString());
        reactive.setText(row.value(QStringLiteral("q_text")).toString());
    });
    connect(&scenario, &QComboBox::currentTextChanged, &dialog, [&](const QString& name) {
        const auto point = cases.value(name).toObject();
        loads.clear();
        for (const auto& entry : point.value(QStringLiteral("loads")).toArray()) {
            const auto row = entry.toObject();
            const auto id = row.value(QStringLiteral("id")).toString();
            if (loadId.isEmpty() || loadId == id)
                loads.addItem(id, row);
        }
        const bool valid = point.value(QStringLiteral("valid")).toBool();
        accept->setEnabled(edit ? !reviewing && loads.count() > 0 &&
                                      (!phase || !connection.text().isEmpty())
                                : valid);
        guidance.setText(
            valid && phase
                ? tr("Explicit phase and return conductors. Per-leg demand in W and var.")
            : valid ? tr("Three-phase totals. Positive kvar is inductive.")
                    : point.value(QStringLiteral("reason")).toString());
        form.invalidate();
        dialog.resize(dialog.width(), form.totalHeightForWidth(dialog.width()));
        form.activate();
    });
    if (suggestion) {
        scenario.setCurrentIndex(scenario.findText(proposedCase));
        if (scenario.currentIndex() < 0 || loads.count() != 1 || loads.currentText() != loadId) {
            disconnect(&conductors, nullptr, &dialog, nullptr);
            disconnect(&loads, nullptr, &dialog, nullptr);
            disconnect(&scenario, nullptr, &dialog, nullptr);
            statusBar()->showMessage(tr("The requested load or scenario is unavailable."));
            return;
        }
        scenario.setEnabled(false);
        loads.setEnabled(false);
        const auto beforeP = active.text();
        const auto beforeQ = reactive.text();
        active.setText(proposedP);
        reactive.setText(proposedQ);
        active.setReadOnly(true);
        reactive.setReadOnly(true);
        guidance.setText(tr("Current demand is %1 kW and %2 kvar. Review the proposed "
                            "three-phase totals above. Check typed labels after editing.")
                             .arg(beforeP, beforeQ));
        accept->setEnabled(false);
        accept->setAutoDefault(false);
        calculate.click();
    }
    dialog.resize(390, dialog.sizeHint().height());
    const int choice = dialog.exec();
    disconnect(&conductors, nullptr, &dialog, nullptr);
    disconnect(&loads, nullptr, &dialog, nullptr);
    disconnect(&scenario, nullptr, &dialog, nullptr);
    if (choice != QDialog::Accepted)
        return;
    if (suggestion && (review.isEmpty() || semanticDrawingViewId_ != originalView ||
                       !transientSetup_.value(QStringLiteral("can_edit_demand")).toBool() ||
                       originalClient != projectClient_ || !pendingProjectOpen_.isEmpty() ||
                       !pendingProjectSave_.isEmpty())) {
        statusBar()->showMessage(tr("The drawing changed. Start a fresh review."));
        return;
    }
    if (reviewing && review.isEmpty())
        return;
    if (project != semanticProjectId_ || revision != semanticRevision_ ||
        projectClient_ == nullptr || !projectClient_->isReady() ||
        !pendingTransientStudy_.isEmpty() || !pendingSemanticRequests_.isEmpty()) {
        statusBar()->showMessage(tr("Reopen the study after the drawing has refreshed."));
        return;
    }
    if (edit) {
        commands::CanonicalEditRequest request;
        request.commandId = QStringLiteral("study.edit_demand");
        request.semanticIds.append(loads.currentText());
        request.attributes = QJsonObject{
            {QStringLiteral("scenario"), scenario.currentText()},
            {phase ? QStringLiteral("p_w") : QStringLiteral("p_kw"), active.text().trimmed()},
            {phase ? QStringLiteral("q_var") : QStringLiteral("q_kvar"),
             reactive.text().trimmed()}};
        for (auto it = review.constBegin(); it != review.constEnd(); ++it)
            request.attributes.insert(it.key(), it.value());
        if (phase && conductors.currentIndex() > 0) {
            const auto pairData = conductors.currentData().toJsonObject();
            for (const auto& key : {QStringLiteral("phase"), QStringLiteral("return_conductor")})
                request.attributes.insert(key, pairData.value(key));
        }
        if (!dispatchSemanticEdit(request))
            statusBar()->showMessage(tr("Load edit unavailable. Check project access."));
        return;
    }
    pendingFeederCase_ = scenario.currentText();
    QJsonObject parameters{{QStringLiteral("project_id"), semanticProjectId_},
                           {QStringLiteral("base_revision"), revision},
                           {QStringLiteral("scenario"), scenario.currentText()}};
    if (phase) {
        const auto selected = cases.value(scenario.currentText()).toObject();
        for (const auto& key : {QStringLiteral("study"),
                                QStringLiteral("representation"),
                                QStringLiteral("fidelity")})
            parameters.insert(key, selected.value(key));
        clearConductorResults();
    }
    pendingTransientStudy_ =
        projectClient_->sendRequest(protocol::generated::Method::StudyRun, parameters);
    updateTransientStudy(transientSetup_);
    statusBar()->showMessage(pendingTransientStudy_.isEmpty() ? tr("Study request unavailable.")
                                                              : tr("Running power flow…"));
}

bool StudioMainWindow::showFeederResult(const QJsonObject& result) {
    const bool phase = hasConductorStudy();
    const auto mismatch = phase ? QStringLiteral("mismatch_a") : QStringLiteral("mismatch_pu");
    const auto scenario = result.value(QStringLiteral("scenario")).toString();
    if (result.value(QStringLiteral("status")).toString() != QStringLiteral("converged") ||
        !feederScenarios().contains(scenario) ||
        result.value(QStringLiteral("revision")).toString() != semanticRevision_ ||
        !result.value(mismatch).isDouble() || !std::isfinite(result.value(mismatch).toDouble()))
        return false;
    QDialog dialog{this};
    if (phase) {
        const auto expected = feederScenarios().value(scenario).toObject();
        for (const auto& key : {QStringLiteral("study"),
                                QStringLiteral("representation"),
                                QStringLiteral("fidelity")})
            if (result.value(key).toString().isEmpty() || result.value(key) != expected.value(key))
                return false;
    }
    dialog.setWindowTitle(phase ? tr("Unbalanced Power Flow Results")
                                : tr("Balanced Power Flow Results"));
    dialog.setObjectName(QStringLiteral("feeder.results"));
    QVBoxLayout layout{&dialog};
    auto* heading = new QLabel{&dialog};
    heading->setTextFormat(Qt::PlainText);
    heading->setText((phase ?
        tr("%1 · Revision %2 · Mismatch %3 A\nEarth-referenced RMS voltage. "
                                 "Current and power enter the equipment.")
                            : tr("%1 · Revision %2 · Mismatch %3 pu\nLine voltages RMS. Terminal "
                                 "power is positive into "
                                 "the equipment."))
                         .arg(scenario,
                              semanticRevision_.mid(7, 12),
                              QString::number(result.value(mismatch).toDouble(), 'g', 6)));
    if (phase) {
        const auto active = result.value(QStringLiteral("loss_w"));
        const auto reactive = result.value(QStringLiteral("loss_var"));
        const auto maximum = result.value(QStringLiteral("maximum_percent"));
        const auto limit = result.value(QStringLiteral("limiting")).toObject();
        const auto complete = result.value(QStringLiteral("ratings_complete"));
        if (!active.isDouble() || !reactive.isDouble() || !complete.isBool())
            return false;
        QString summary = tr("No conductor ratings supplied");
        if (maximum.isDouble()) {
            const auto terminal = limit.value(QStringLiteral("id")).toString();
            const auto conductor = limit.value(QStringLiteral("conductor")).toString();
            if (terminal.isEmpty() || conductor.isEmpty())
                return false;
            summary = tr("Highest rated loading %1% at %2 (%3)")
                          .arg(QString::number(maximum.toDouble(), 'f', 2), terminal, conductor);
            if (!complete.toBool())
                summary += tr(" · Some ratings unknown");
        } else if (!maximum.isNull() || complete.toBool()) {
            return false;
        }
        heading->setText(heading->text() + tr("\nLosses %1 W, %2 var   ·   %3")
                                               .arg(QString::number(active.toDouble(), 'g', 6),
                                                    QString::number(reactive.toDouble(), 'g', 6),
                                                    summary));
    }
    layout.addWidget(heading);
    auto* tabs = new QTabWidget{&dialog};
    layout.addWidget(tabs);
    const auto owners = result.value(QStringLiteral("terminal_owners")).toObject();
    QHash<QString, QStringList> busOwners;
    for (const auto& terminal : result.value(QStringLiteral("terminals")).toArray()) {
        const auto record = terminal.toObject();
        const auto owner = owners.value(record.value(QStringLiteral("id")).toString()).toString();
        if (owner.isEmpty())
            return false;
        busOwners[record.value(QStringLiteral("bus")).toString()].append(owner);
    }
    const auto table = [&](const QString& key,
                           const QString& title,
                           const QStringList& keys,
                           const QStringList& headers,
                           int textColumns) {
        const auto rows = result.value(key).toArray();
        if (rows.isEmpty() || rows.size() > 100000 || headers.size() != keys.size())
            return false;
        const bool branches = key == QStringLiteral("branches");
        const auto ratings = result.value(QStringLiteral("ratings")).toObject();
        if (branches && ratings.size() != rows.size())
            return false;
        auto* grid = new FeederResultTable{static_cast<int>(rows.size()),
                                           static_cast<int>(keys.size()) + (branches ? 2 : 0),
                                           tabs};
        grid->setAccessibleName(title);
        grid->setEditTriggers(QAbstractItemView::NoEditTriggers);
        auto labels = headers;
        if (branches)
            labels << tr("Rating") << tr("Status");
        grid->setHorizontalHeaderLabels(labels);
        grid->setSelectionBehavior(QAbstractItemView::SelectRows);
        QSet<QStringList> seen;
        for (int i = 0; i < grid->rowCount(); ++i) {
            const auto record = rows.at(i).toObject();
            const auto id = record.value(keys.first()).toString();
            QStringList identity{id};
            if (key == QStringLiteral("terminals"))
                identity.append(record.value(QStringLiteral("conductor")).toString());
            if (key == QStringLiteral("cable_phasors"))
                identity.append(record.value(QStringLiteral("phase")).toString());
            if (key == QStringLiteral("legs"))
                identity << record.value(QStringLiteral("phase")).toString()
                         << record.value(QStringLiteral("return_conductor")).toString();
            if (seen.contains(identity))
                return false;
            seen.insert(identity);
            if (branches) {
                const auto limits = ratings.value(id).toObject();
                const auto rating = limits.value(QStringLiteral("rating")).toString();
                const auto status = limits.value(QStringLiteral("status")).toString();
                if (rating.isEmpty() || status.isEmpty())
                    return false;
                grid->setItem(i, grid->columnCount() - 2, new QTableWidgetItem{rating});
                grid->setItem(i, grid->columnCount() - 1, new QTableWidgetItem{status});
            }
            for (int j = 0; j < keys.size(); ++j) {
                const auto value = record.value(keys.at(j));
                if (phase && value.isNull() &&
                    (keys.at(j) == QStringLiteral("ampacity_a") ||
                     keys.at(j) == QStringLiteral("loading_percent") ||
                     keys.at(j) == QStringLiteral("nominal_v") ||
                     keys.at(j) == QStringLiteral("drop_percent") ||
                     keys.at(j) == QStringLiteral("positive_real_v") ||
                     keys.at(j) == QStringLiteral("positive_imag_v") ||
                     keys.at(j) == QStringLiteral("negative_real_v") ||
                     keys.at(j) == QStringLiteral("negative_imag_v") ||
                     keys.at(j) == QStringLiteral("vuf_percent"))) {
                    grid->setItem(i, j, new QTableWidgetItem(tr("Unknown")));
                    continue;
                }
                if (j < textColumns ? value.toString().isEmpty()
                                    : !value.isDouble() || !std::isfinite(value.toDouble()))
                    return false;
                auto* item = new QTableWidgetItem;
                grid->setItem(i, j, item);
                if (j < textColumns) {
                    item->setText(value.toString());
                } else {
                    const auto number = value.toDouble();
                    item->setData(Qt::UserRole, number);
                    item->setToolTip(QString::number(number, 'g', 17));
                    item->setText(keys.at(j) == QStringLiteral("loading_percent")
                                      ? QString::number(number, 'f', 2)
                                      : QString::number(number, 'g', 6));
                    item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                }
            }
        }
        connect(grid, &QTableWidget::cellActivated, &dialog, [&, key, grid](int row, int) {
            const auto id = grid->item(row, 0)->text();
            QStringList selection;
            if (key == QStringLiteral("buses") || key == QStringLiteral("unbalance"))
                selection = busOwners.value(id);
            else if (key == QStringLiteral("terminals"))
                selection.append(owners.value(id).toString());
            else
                selection.append(id);
            if (result.value(QStringLiteral("revision")).toString() != semanticRevision_) {
                dialog.reject();
                return;
            }
            if (drawingWorkspace_->replaceSelectionForSemanticIds(selection))
                dialog.accept();
            else
                heading->setText(
                    tr("%1 is outside this view. Open its model sheet to select it.").arg(id));
        });
        grid->resizeColumnsToContents();
        tabs->addTab(grid, title);
        return true;
    };
    if (phase) {
        if (!table(QStringLiteral("terminals"),
                   tr("Conductor terminals"),
                   {QStringLiteral("id"),
                    QStringLiteral("bus"),
                    QStringLiteral("conductor"),
                    QStringLiteral("voltage_real_v"),
                    QStringLiteral("voltage_imag_v"),
                    QStringLiteral("current_real_a"),
                    QStringLiteral("current_imag_a"),
                    QStringLiteral("p_w"),
                    QStringLiteral("q_var"),
                    QStringLiteral("ampacity_a"),
                    QStringLiteral("loading_percent")},
                   {tr("Terminal"),
                    tr("Bus"),
                    tr("Wire"),
                    tr("Re V (V)"),
                    tr("Im V (V)"),
                    tr("Re I (A)"),
                    tr("Im I (A)"),
                    tr("P (W)"),
                    tr("Q (var)"),
                    tr("Rating (A)"),
                    tr("Loading (%)")},
                   3))
            return false;
        if (!table(QStringLiteral("unbalance"),
                   tr("Voltage unbalance"),
                   {QStringLiteral("bus"),
                    QStringLiteral("status"),
                    QStringLiteral("vuf_percent"),
                    QStringLiteral("positive_real_v"),
                    QStringLiteral("positive_imag_v"),
                    QStringLiteral("negative_real_v"),
                    QStringLiteral("negative_imag_v")},
                   {tr("Bus"),
                    tr("Status"),
                    tr("VUF (%)"),
                    tr("Re V1 (V)"),
                    tr("Im V1 (V)"),
                    tr("Re V2 (V)"),
                    tr("Im V2 (V)")},
                   2))
            return false;
        if (result.value(QStringLiteral("fidelity")).toString() !=
                QStringLiteral("terminal_network") &&
            !table(QStringLiteral("legs"),
                   tr("Leg voltage drop"),
                   {QStringLiteral("span"),
                    QStringLiteral("phase"),
                    QStringLiteral("return_conductor"),
                    QStringLiteral("from_v"),
                    QStringLiteral("to_v"),
                    QStringLiteral("drop_real_v"),
                    QStringLiteral("drop_imag_v"),
                    QStringLiteral("magnitude_drop_v"),
                    QStringLiteral("nominal_v"),
                    QStringLiteral("drop_percent")},
                   {tr("Span"),
                    tr("Phase"),
                    tr("Return"),
                    tr("From (V)"),
                    tr("To (V)"),
                    tr("Re ΔV (V)"),
                    tr("Im ΔV (V)"),
                    tr("Magnitude drop (V)"),
                    tr("Base (V)"),
                    tr("Drop (%)")},
                   3))
            return false;
    } else if (!table(QStringLiteral("buses"),
                      tr("Buses"),
                      {QStringLiteral("id"),
                       QStringLiteral("island"),
                       QStringLiteral("voltage_kv"),
                       QStringLiteral("angle_deg")},
                      {tr("Bus"), tr("Island"), tr("Voltage (kV)"), tr("Angle (°)")},
                      2) ||
               !table(QStringLiteral("terminals"),
                      tr("Terminals"),
                      {QStringLiteral("id"),
                       QStringLiteral("bus"),
                       QStringLiteral("current_a"),
                       QStringLiteral("p_kw"),
                       QStringLiteral("q_kvar")},
                      {tr("Terminal"), tr("Bus"), tr("Current (A)"), tr("P (kW)"), tr("Q (kvar)")},
                      2) ||
               !table(QStringLiteral("branches"),
                      tr("Loading and losses"),
                      {QStringLiteral("id"),
                       QStringLiteral("from_port"),
                       QStringLiteral("to_port"),
                       QStringLiteral("loading_percent"),
                       QStringLiteral("p_loss_kw"),
                       QStringLiteral("q_loss_kvar")},
                      {tr("Equipment"),
                       tr("From"),
                       tr("To"),
                       tr("Loading (%)"),
                       tr("Loss (kW)"),
                       tr("Loss (kvar)")},
                      3))
        return false;
    if (!phase) {
        const auto cables = result.value(QStringLiteral("cable_phasors"));
        if (!cables.isArray())
            return false;
        if (!cables.toArray().isEmpty() && !table(QStringLiteral("cable_phasors"),
                                                  tr("Series cable RMS"),
                                                  {QStringLiteral("id"),
                                                   QStringLiteral("phase"),
                                                   QStringLiteral("from"),
                                                   QStringLiteral("to"),
                                                   QStringLiteral("current_real_a"),
                                                   QStringLiteral("current_imag_a"),
                                                   QStringLiteral("drop_real_v"),
                                                   QStringLiteral("drop_imag_v"),
                                                   QStringLiteral("resistance_ohm"),
                                                   QStringLiteral("inductance_h")},
                                                  {tr("Cable"),
                                                   tr("Phase"),
                                                   tr("From"),
                                                   tr("To"),
                                                   tr("Re I from (A)"),
                                                   tr("Im I from (A)"),
                                                   tr("Re ΔV (V)"),
                                                   tr("Im ΔV (V)"),
                                                   tr("R (Ω)"),
                                                   tr("L (H)")},
                                                  4))
            return false;
    }
    // A fresh reply must pass all table checks before replacing the
    // displayed point. Reopening cached results leaves the current view intact.
    if (result.contains(QStringLiteral("drawing_scene"))) {
        if (!applyDrawingScene(result.value(QStringLiteral("drawing_scene")).toObject()))
            return false;
        lastTransientResult_ = result;
        lastTransientResult_.remove(QStringLiteral("drawing_scene"));
        updateTransientStudy(transientSetup_);
    }
    layout.addWidget(new QLabel{
        tr("Press Enter or double-click a row to select related equipment in the current view."),
        &dialog});
    dialog.resize(phase ? QSize{1100, 665} : QSize{840, 490});
    dialog.exec();
    return true;
}
} // namespace aimora::studio::shell
