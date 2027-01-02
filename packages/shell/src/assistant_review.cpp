// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/protocol/service_client.hpp"
#include "aimora/studio/shell/assistant_proposal.hpp"
#include "aimora/studio/shell/studio_shell.hpp"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>

namespace aimora::studio::shell {
void StudioMainWindow::reviewAssistantProposal() {
    const auto revision = semanticRevision_;
    const auto view = semanticDrawingViewId_;
    const auto project = semanticProjectId_;
    QPointer<protocol::ServiceClient> client{projectClient_};
    const auto current = [&]() {
        return client && client == projectClient_ && client == semanticEditClient_ &&
               client->isReady() && !project.isEmpty() && !revision.isEmpty() &&
               !view.isEmpty() && project == semanticProjectId_ && revision == semanticRevision_ &&
               view == semanticDrawingViewId_ && pendingProjectOpen_.isEmpty() &&
               pendingProjectSave_.isEmpty() && pendingTransientStudy_.isEmpty() &&
               pendingSemanticRequests_.isEmpty() &&
               client->capabilities().contains(QStringLiteral("semantic.transaction"));
    };
    if (!current()) {
        statusBar()->showMessage(tr("Open an editable drawing and finish any pending operation."));
        return;
    }
    QDialog dialog{this};
    dialog.setWindowTitle(tr("Review AI proposal"));
    dialog.setMinimumWidth(460);
    QFormLayout form{&dialog};
    QComboBox target;
    target.addItem(tr("Drawing annotation"));
    const auto cases = feederScenarios();
    if (!hasConductorStudy() &&
        client->capabilities().contains(QStringLiteral("calculator.branch"))) {
        for (const auto& name : {QStringLiteral("Base"), QStringLiteral("Peak")}) {
            const auto scenario = cases.value(name).toObject();
            if (!scenario.value(QStringLiteral("nominal_load_preview")).toBool())
                continue;
            const auto rows = scenario.value(QStringLiteral("loads")).toArray();
            for (const auto& entry : rows) {
                const auto row = entry.toObject();
                const auto owner = row.value(QStringLiteral("id")).toString();
                const auto p = row.value(QStringLiteral("p_text")).toString();
                const auto q = row.value(QStringLiteral("q_text")).toString();
                if (!owner.isEmpty() && !p.isEmpty() && !q.isEmpty())
                    target.addItem(tr("%1 · %2 · %3 kW, %4 kvar").arg(owner, name, p, q),
                                   QStringList{owner, name, p, q});
            }
        }
    }
    form.addRow(tr("Review"), &target);
    QLineEdit identity;
    identity.setReadOnly(true);
    identity.setText(view + QStringLiteral(" / ") + revision);
    form.addRow(tr("View / revision"), &identity);
    QLabel guidance;
    guidance.setTextFormat(Qt::PlainText);
    guidance.setWordWrap(true);
    guidance.setText(tr("Share only the view, revision and selected values shown above with "
                        "a local assistant for five minutes. Nothing is sent over the network."));
    form.addRow(&guidance);
    QPushButton start{tr("Start local review")};
    form.addRow(&start);
    QLineEdit folder;
    folder.setReadOnly(true);
    folder.setPlaceholderText(tr("Copy this folder path to the assistant after starting."));
    form.addRow(tr("Review folder"), &folder);
    QDialogButtonBox buttons{QDialogButtonBox::Cancel};
    auto* accept = buttons.addButton(tr("Apply annotation"), QDialogButtonBox::AcceptRole);
    accept->setEnabled(false);
    accept->setAutoDefault(false);
    form.addRow(&buttons);
    connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(accept, &QPushButton::clicked, &dialog, &QDialog::accept);

    QTemporaryDir directory{QDir::temp().filePath(QStringLiteral("aimora-review-XXXXXX"))};
    const auto nonce = QUuid::createUuid().toString(QUuid::Id128);
    QTimer poll;
    QTimer timeout;
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, &dialog, &QDialog::reject);
    QJsonArray proposal;
    QStringList chosen;
    connect(&start, &QPushButton::clicked, &dialog, [&]() {
        start.setEnabled(false);
        target.setEnabled(false);
        chosen = target.currentData().toStringList();
        const QJsonArray context{proposalVersion(), nonce, revision, view, chosen.value(0),
                                 chosen.value(1), chosen.value(2), chosen.value(3)};
        const auto bytes = QJsonDocument(context).toJson(QJsonDocument::Compact);
        if (!directory.isValid() || !current() || bytes.size() > 4096) {
            dialog.reject();
            return;
        }
        QFile file{directory.filePath(QStringLiteral("context.json"))};
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
            file.write(bytes) != bytes.size() || !file.flush()) {
            dialog.reject();
            return;
        }
        file.close();
        folder.setText(directory.path());
        folder.selectAll();
        guidance.setText(tr("Waiting for one proposal. Copy the folder path to your assistant. "
                            "Cancel to remove the temporary files."));
        timeout.start(300000);
        poll.start(400);
    });
    connect(&poll, &QTimer::timeout, &dialog, [&]() {
        if (!current()) {
            dialog.reject();
            return;
        }
        const QFileInfo info{directory.filePath(QStringLiteral("proposal.json"))};
        if (!info.exists())
            return;
        poll.stop();
        QFile input{info.filePath()};
        const bool load = !chosen.isEmpty();
        if (info.isFile() && !info.isSymLink() && info.size() <= 4096 &&
            input.open(QIODevice::ReadOnly))
            proposal = parseProposal(input.read(4097), nonce, load);
        if (proposal.isEmpty()) {
            guidance.setText(tr("Invalid or expired proposal. Cancel and start a new review."));
            return;
        }
        if (load) {
            guidance.setText(tr("Proposed demand for %1 in %2 is %3 kW and %4 kvar. "
                                "Check the nominal calculation in the next dialog before applying.")
                                 .arg(chosen[0], chosen[1], proposal.at(3).toString(),
                                      proposal.at(4).toString()));
            accept->setText(tr("Review demand…"));
        } else {
            const auto shape = proposal.at(2).toString() == QStringLiteral("line")
                                   ? tr("Line") : tr("Rectangle");
            guidance.setText(tr("%1 from (%2, %3) to (%4, %5) in drawing units. "
                                "No electrical connection will be created.")
                                 .arg(shape)
                                 .arg(proposal.at(3).toInt()).arg(proposal.at(4).toInt())
                                 .arg(proposal.at(5).toInt()).arg(proposal.at(6).toInt()));
        }
        accept->setEnabled(true);
    });
    const int choice = dialog.exec();
    poll.stop();
    timeout.stop();
    if (choice != QDialog::Accepted || proposal.isEmpty() || !current())
        return;
    if (!chosen.isEmpty()) {
        chooseFeederCase(true, chosen[0], chosen[1], proposal.at(3).toString(),
                         proposal.at(4).toString());
        return;
    }
    commands::CanonicalEditRequest request;
    request.commandId = proposal.at(2).toString() == QStringLiteral("line")
                            ? QStringLiteral("draw.line") : QStringLiteral("draw.rectangle");
    request.points = {{proposal.at(3).toDouble(), proposal.at(4).toDouble()},
                      {proposal.at(5).toDouble(), proposal.at(6).toDouble()}};
    if (!dispatchSemanticEdit(request))
        statusBar()->showMessage(tr("Annotation unavailable. Verify the active drawing."));
}
} // namespace aimora::studio::shell
