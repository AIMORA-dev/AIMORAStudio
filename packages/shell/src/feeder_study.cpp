// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/protocol/generated/service_protocol.hpp"
#include "aimora/studio/protocol/service_client.hpp"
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

void StudioMainWindow::chooseFeederCase(bool edit) {
    const auto cases = transientSetup_.value(QStringLiteral("balanced_feeder")).toObject();
    const QString revision = semanticRevision_;
    QDialog dialog{this};
    dialog.setObjectName(QStringLiteral("feeder.scenario"));
    dialog.setWindowTitle(edit ? tr("Edit Load Demand") : tr("Balanced Power Flow"));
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
    if (edit) {
        loads.setObjectName(QStringLiteral("feeder.load"));
        active.setObjectName(QStringLiteral("feeder.active"));
        reactive.setObjectName(QStringLiteral("feeder.reactive"));
        form.addRow(tr("&Load"), &loads);
        form.addRow(tr("&Active power (kW)"), &active);
        form.addRow(tr("&Reactive power (kvar)"), &reactive);
    }
    QLabel guidance;
    guidance.setObjectName(QStringLiteral("feeder.guidance"));
    guidance.setTextFormat(Qt::PlainText);
    guidance.setWordWrap(true);
    form.addRow(&guidance);
    QDialogButtonBox buttons{QDialogButtonBox::Ok | QDialogButtonBox::Cancel};
    auto* accept = buttons.button(QDialogButtonBox::Ok);
    accept->setText(edit ? tr("Apply") : tr("Run"));
    accept->setEnabled(false);
    form.addRow(&buttons);
    connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(&loads, &QComboBox::currentIndexChanged, &dialog, [&]() {
        const auto row = loads.currentData().toJsonObject();
        active.setText(row.value(QStringLiteral("p_text")).toString());
        reactive.setText(row.value(QStringLiteral("q_text")).toString());
    });
    connect(&scenario, &QComboBox::currentTextChanged, &dialog, [&](const QString& name) {
        const auto point = cases.value(name).toObject();
        loads.clear();
        for (const auto& entry : point.value(QStringLiteral("loads")).toArray()) {
            const auto row = entry.toObject();
            loads.addItem(row.value(QStringLiteral("id")).toString(), row);
        }
        const bool valid = point.value(QStringLiteral("valid")).toBool();
        accept->setEnabled(edit ? loads.count() > 0 : valid);
        guidance.setText(valid ? tr("Three-phase totals. Positive kvar is inductive.")
                               : point.value(QStringLiteral("reason")).toString());
        form.invalidate();
        dialog.resize(dialog.width(), form.totalHeightForWidth(dialog.width()));
        form.activate();
    });
    dialog.resize(390, dialog.sizeHint().height());
    const int choice = dialog.exec();
    disconnect(&loads, nullptr, &dialog, nullptr);
    disconnect(&scenario, nullptr, &dialog, nullptr);
    if (choice != QDialog::Accepted)
        return;
    if (revision != semanticRevision_ || projectClient_ == nullptr || !projectClient_->isReady() ||
        !pendingTransientStudy_.isEmpty() || !pendingSemanticRequests_.isEmpty()) {
        statusBar()->showMessage(tr("Reopen the study after the drawing has refreshed."));
        return;
    }
    if (edit) {
        commands::CanonicalEditRequest request;
        request.commandId = QStringLiteral("study.edit_demand");
        request.semanticIds.append(loads.currentText());
        request.attributes = QJsonObject{{QStringLiteral("scenario"), scenario.currentText()},
                                         {QStringLiteral("p_kw"), active.text().trimmed()},
                                         {QStringLiteral("q_kvar"), reactive.text().trimmed()}};
        if (!dispatchSemanticEdit(request))
            statusBar()->showMessage(tr("Load edit unavailable. Check project access."));
        return;
    }
    pendingFeederCase_ = scenario.currentText();
    pendingTransientStudy_ = projectClient_->sendRequest(
        protocol::generated::Method::StudyRun,
        QJsonObject{{QStringLiteral("project_id"), semanticProjectId_},
                    {QStringLiteral("base_revision"), revision},
                    {QStringLiteral("scenario"), scenario.currentText()}});
    updateTransientStudy(transientSetup_);
    statusBar()->showMessage(pendingTransientStudy_.isEmpty() ? tr("Study request unavailable.")
                                                              : tr("Running balanced power flow…"));
}

bool StudioMainWindow::showFeederResult(const QJsonObject& result) {
    const auto scenario = result.value(QStringLiteral("scenario")).toString();
    if (result.value(QStringLiteral("status")).toString() != QStringLiteral("converged") ||
        !transientSetup_.value(QStringLiteral("balanced_feeder")).toObject().contains(scenario) ||
        result.value(QStringLiteral("revision")).toString() != semanticRevision_ ||
        !result.value(QStringLiteral("mismatch_pu")).isDouble())
        return false;
    QDialog dialog{this};
    dialog.setWindowTitle(tr("Balanced Power Flow Results"));
    dialog.setObjectName(QStringLiteral("feeder.results"));
    auto* layout = new QVBoxLayout{&dialog};
    auto* heading = new QLabel{&dialog};
    heading->setTextFormat(Qt::PlainText);
    heading->setText(
        tr("%1 · Revision %2 · Mismatch %3 pu\nLine voltages RMS. Terminal power is positive into "
           "the equipment.")
            .arg(scenario,
                 semanticRevision_.mid(7, 12),
                 QString::number(result.value(QStringLiteral("mismatch_pu")).toDouble(), 'g', 6)));
    layout->addWidget(heading);
    auto* tabs = new QTabWidget{&dialog};
    layout->addWidget(tabs);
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
        auto* grid = new FeederResultTable{
            static_cast<int>(rows.size()), static_cast<int>(keys.size()), tabs};
        grid->setAccessibleName(title);
        grid->setEditTriggers(QAbstractItemView::NoEditTriggers);
        grid->setHorizontalHeaderLabels(headers);
        grid->setSelectionBehavior(QAbstractItemView::SelectRows);
        QSet<QString> seen;
        for (int i = 0; i < grid->rowCount(); ++i) {
            const auto record = rows.at(i).toObject();
            const auto id = record.value(QStringLiteral("id")).toString();
            if (seen.contains(id))
                return false;
            seen.insert(id);
            for (int j = 0; j < grid->columnCount(); ++j) {
                const auto value = record.value(keys.at(j));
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
            if (key == QStringLiteral("buses"))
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
    if (!table(QStringLiteral("buses"),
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
    // A fresh reply must pass all three table checks before replacing the
    // displayed point. Reopening cached results leaves the current view intact.
    if (result.contains(QStringLiteral("drawing_scene"))) {
        if (!applyDrawingScene(result.value(QStringLiteral("drawing_scene")).toObject()))
            return false;
        lastTransientResult_ = result;
        lastTransientResult_.remove(QStringLiteral("drawing_scene"));
        updateTransientStudy(transientSetup_);
    }
    layout->addWidget(new QLabel{
        tr("Press Enter or double-click a row to select related equipment in the current view."),
        &dialog});
    dialog.resize(840, 490);
    dialog.exec();
    return true;
}
} // namespace aimora::studio::shell
