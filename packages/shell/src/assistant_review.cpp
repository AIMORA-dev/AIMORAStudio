// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/protocol/service_client.hpp"
#include "aimora/studio/shell/assistant_proposal.hpp"
#include "aimora/studio/shell/studio_shell.hpp"

#include "aimora/studio/renderer/scene_surface.hpp"

#include <QAction>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPixmap>
#include <QPushButton>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>

namespace aimora::studio::shell {
namespace {
QImage annotationImage(const renderer::SceneSurface& surface, const QJsonArray& row) {
    const auto scene = surface.scene();
    const QPointF a{row.at(3).toDouble(), row.at(4).toDouble()};
    const QPointF b{row.at(5).toDouble(), row.at(6).toDouble()};
    commands::PrecisionViewport viewport;
    const QSize size{424, 218};
    if (!scene || !viewport.fitBounds(QRectF{a, b}.normalized().adjusted(-8, -8, 8, 8), size))
        return {};
    const auto& palette = surface.renderPalette();
    QImage image = canvas::PainterSceneRenderer{}.renderReferenceImage(
        *scene, canvas::ViewportState{viewport.center, viewport.zoom}, size, palette);
    if (image.isNull())
        return {};
    QPainter painter{&image};
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen{palette.selection, 3.0, Qt::DashLine});
    const auto start = viewport.pixelPoint(a, size);
    const auto end = viewport.pixelPoint(b, size);
    if (row.at(2).toString() == QStringLiteral("line"))
        painter.drawLine(start, end);
    else
        painter.drawRect(QRectF{start, end}.normalized());
    painter.end();
    return image;
}
} // namespace

void StudioMainWindow::reviewAssistantProposal() {
    const auto revision = semanticRevision_;
    const auto view = semanticDrawingViewId_;
    const auto project = semanticProjectId_;
    auto* client = projectClient_;
    QObject lifetime;
    if (client)
        connect(client, &QObject::destroyed, &lifetime, [&client]() { client = nullptr; });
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
    target.setObjectName(QStringLiteral("review.target"));
    target.addItem(tr("Drawing annotation"));
    const auto cases = feederScenarios();
    if (!hasConductorStudy() &&
        transientSetup_.value(QStringLiteral("can_edit_demand")).toBool() &&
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
    const auto viewport = drawingWorkspace_->precisionViewport();
    const QSizeF size = drawingWorkspace_->sceneSurface()->size();
    const QPointF first = viewport.scenePoint({}, size);
    const QPointF last = viewport.scenePoint({size.width(), size.height()}, size);
    const QJsonArray bounds{first.x(), first.y(), last.x(), last.y()};
    QLineEdit visible;
    visible.setReadOnly(true);
    visible.setText(QString::fromUtf8(QJsonDocument(bounds).toJson(QJsonDocument::Compact)));
    form.addRow(tr("Visible corners"), &visible);
    QLabel guidance;
    guidance.setTextFormat(Qt::PlainText);
    guidance.setWordWrap(true);
    guidance.setText(tr("Share the view, revision, visible corners and selected values with "
                        "a local assistant for five minutes. Nothing is sent over the network."));
    form.addRow(&guidance);
    QPushButton start{tr("Start local review")};
    start.setObjectName(QStringLiteral("review.start"));
    form.addRow(&start);
    QLineEdit folder;
    folder.setObjectName(QStringLiteral("review.folder"));
    folder.setReadOnly(true);
    folder.setPlaceholderText(tr("Copy this folder path to the assistant after starting."));
    form.addRow(tr("Review folder"), &folder);
    QLabel overview;
    overview.setAccessibleName(tr("Current drawing overview with proposed annotation"));
    overview.hide();
    form.addRow(&overview);
    QLabel image;
    image.setAccessibleName(tr("Proposed annotation detail"));
    image.setObjectName(QStringLiteral("review.image"));
    image.hide();
    form.addRow(&image);
    QDialogButtonBox buttons{QDialogButtonBox::Cancel};
    auto* accept = buttons.addButton(tr("Apply annotation"), QDialogButtonBox::AcceptRole);
    accept->setObjectName(QStringLiteral("review.apply"));
    accept->setEnabled(false);
    accept->setAutoDefault(false);
    form.addRow(&buttons);
    connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(accept, &QPushButton::clicked, &dialog, &QDialog::accept);

    QTemporaryDir directory{QDir::temp().filePath(QStringLiteral("aimora-review-XXXXXX"))};
    const auto nonce = QUuid::createUuid().toString(QUuid::Id128);
    QTimer poll;
    QTimer timeout{&dialog};
    timeout.setObjectName(QStringLiteral("review.timeout"));
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, &dialog, [&]() {
        statusBar()->showMessage(tr("Review expired. Start a new proposal."));
        dialog.reject();
    });
    QJsonArray proposal;
    QStringList chosen;
    connect(&start, &QPushButton::clicked, &dialog, [&]() {
        start.setEnabled(false);
        target.setEnabled(false);
        chosen = target.currentData().toStringList();
        const QJsonArray context{proposalVersion(), nonce, revision, view, chosen.value(0),
                                 chosen.value(1), chosen.value(2), chosen.value(3), bounds};
        const auto bytes = QJsonDocument(context).toJson(QJsonDocument::Compact);
        if (!directory.isValid() || !current() || bytes.size() > 4096) {
            statusBar()->showMessage(tr("Cannot start a review for this drawing."));
            dialog.reject();
            return;
        }
        QFile file{directory.filePath(QStringLiteral("context.json"))};
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
            file.write(bytes) != bytes.size() || !file.flush()) {
            statusBar()->showMessage(tr("Cannot write the temporary review context."));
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
            statusBar()->showMessage(tr("The drawing changed. Start a fresh review."));
            dialog.reject();
            return;
        }
        const QFileInfo info{directory.filePath(QStringLiteral("proposal.json"))};
        if (!info.exists())
            return;
        poll.stop();
        timeout.stop();
        QFile input{info.filePath()};
        const bool load = !chosen.isEmpty();
        if (info.isFile() && !info.isSymLink() && info.size() <= 4096 &&
            input.open(QIODevice::ReadOnly))
            proposal = parseProposal(input.read(4097), nonce, load);
        input.close();
        directory.remove();
        folder.clear();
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
            const bool line = proposal.at(2).toString() == QStringLiteral("line");
            auto* command = commandAction(line ? QStringView{u"draw.line"}
                                               : QStringView{u"draw.rectangle"});
            const auto rendered = annotationImage(*drawingWorkspace_->sceneSurface(), proposal);
            if (!command || !command->isEnabled() || rendered.isNull()) {
                proposal = {};
                guidance.setText(tr("Cannot preview this annotation in the current drawing."));
                return;
            }
            auto* surface = drawingWorkspace_->sceneSurface();
            QImage scene = surface->renderReferenceImage(surface->size());
            if (!scene.isNull()) {
                QPainter pen{&scene};
                const auto color = surface->renderPalette().selection;
                pen.setPen(QPen{color, 3.0, Qt::DashLine});
                const auto point = [&](int i) {
                    const QPointF pos{proposal.at(i).toDouble(), proposal.at(i + 1).toDouble()};
                    return drawingWorkspace_->precisionViewport().pixelPoint(pos, scene.size());
                };
                if (line)
                    pen.drawLine(point(3), point(5));
                else
                    pen.drawRect(QRectF{point(3), point(5)}.normalized());
                pen.end();
                overview.setPixmap(QPixmap::fromImage(
                    scene.scaled(424, 148, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
                overview.show();
            }
            image.setPixmap(QPixmap::fromImage(rendered));
            image.show();
            const auto shape = line
                                   ? tr("Line") : tr("Rectangle");
            guidance.setText(tr("%1 from (%2, %3) to (%4, %5) in drawing units. "
                                "Dashed preview. No electrical connection will be created.")
                                 .arg(shape)
                                 .arg(proposal.at(3).toInt()).arg(proposal.at(4).toInt())
                                 .arg(proposal.at(5).toInt()).arg(proposal.at(6).toInt()));
        }
        accept->setEnabled(true);
    });
    const int choice = dialog.exec();
    poll.stop();
    timeout.stop();
    if (choice != QDialog::Accepted || proposal.isEmpty())
        return;
    if (!current()) {
        statusBar()->showMessage(tr("The drawing changed. Start a fresh review."));
        return;
    }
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
