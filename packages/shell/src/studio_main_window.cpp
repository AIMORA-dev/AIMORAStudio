// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/core/application_info.hpp"
#include "aimora/studio/protocol/generated/service_protocol.hpp"
#include "aimora/studio/protocol/service_client.hpp"
#include "aimora/studio/shell/command_line_history.hpp"
#include "aimora/studio/shell/drafting_text_prompt.hpp"
#include "aimora/studio/shell/drawing_appearance_dialog.hpp"
#include "aimora/studio/shell/drawing_layer_dialog.hpp"
#include "aimora/studio/shell/drawing_scene_transport.hpp"
#include "aimora/studio/shell/equipment_browser.hpp"
#include "aimora/studio/shell/studio_shell.hpp"
#include "sheet_dialogs.hpp"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFormLayout>
#include <QGridLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QUuid>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace aimora::studio::shell {
namespace {

constexpr int defaultWindowWidth = 1440;
constexpr int defaultWindowHeight = 900;
constexpr int minimumWindowWidth = 800;
constexpr int minimumWindowHeight = 600;

class TransientPlot final : public QWidget {
  public:
    TransientPlot(QString name, QJsonArray time, QJsonArray values, QWidget* parent)
        : QWidget{parent}, name_{std::move(name)}, time_(std::move(time)),
            values_(std::move(values)) {
        setAccessibleName(name_);
        setAccessibleDescription(tr(
            "Waveform versus time. Exact samples are available in the Samples tab."));
        setMinimumHeight(155);
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        const QRectF plot = rect().adjusted(68, 23, -27, -31);
        if (plot.isEmpty()) {
            return;
        }
        const qreal first = time_.first().toDouble();
        const qreal last = time_.last().toDouble();
        if (last <= first) {
            return;
        }
        qreal low = 0.0;
        qreal high = 0.0;
        for (const QJsonValue value : values_) {
            low = std::min(low, value.toDouble());
            high = std::max(high, value.toDouble());
        }
        if (low == high) {
            high = low + 1.0;
        }
        QPainter painter{this};
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(palette().color(QPalette::Text));
        painter.drawText(QRectF{plot.left(), 0, plot.width(), 20}, Qt::AlignLeft, name_);
        painter.drawRect(plot);
        painter.drawText(QRectF{0, plot.top() - 8, 63, 18}, Qt::AlignRight,
                         QString::number(high, 'g', 4));
        painter.drawText(QRectF{0, plot.bottom() - 8, 63, 18}, Qt::AlignRight,
                         QString::number(low, 'g', 4));
        painter.drawText(QRectF{plot.left(), plot.bottom() + 3, plot.width(), 22}, Qt::AlignLeft,
                         tr("%1 ms").arg(QString::number(first * 1000.0, 'g', 6)));
        painter.drawText(QRectF{plot.left(), plot.bottom() + 3, plot.width(), 22}, Qt::AlignRight,
                         tr("%1 ms").arg(QString::number(last * 1000.0, 'g', 6)));
        QPainterPath waveform;
        for (qsizetype index = 0; index < time_.size(); ++index) {
            const QPointF point{
                plot.left() + plot.width() * (time_.at(index).toDouble() - first) / (last - first),
                plot.bottom() - plot.height() * (values_.at(index).toDouble() - low) / (high - low),
            };
            if (index == 0) {
                waveform.moveTo(point);
            } else {
                waveform.lineTo(point);
            }
        }
        painter.setPen(QPen{palette().color(QPalette::Highlight), 1.8});
        painter.drawPath(waveform);
    }

  private:
    QString name_;
    QJsonArray time_;
    QJsonArray values_;
};

[[nodiscard]] QString normalizedMenuTitle(QString title) {
    title.remove(QLatin1Char('&'));
    return title;
}

} // namespace

StudioMainWindow::StudioMainWindow(themes::ThemeController& themeController,
                                   QSettings& settings,
                                   QWidget* parent)
    : QMainWindow{parent}, themeController_{themeController}, workspaceSettings_{settings} {
    configureWindow();
    createMenus();
    createPanels();
    auto* contacts =
        schemaInspector_->createContactBar(drawingWorkspace_->interactionSurface(), true);
    contacts->move(8, 44);
    connect(schemaInspector_,
            &inspector::SchemaInspectorWidget::contactAvailabilityChanged,
            drawingWorkspace_,
            [this](const QString& owner, const QString& state, bool) {
                drawingWorkspace_->setContactOwner(state.isEmpty() ? QString{} : owner);
            });
    connect(schemaInspector_,
            &inspector::SchemaInspectorWidget::contactRequested,
            this,
            [this](bool close) {
                const auto* doc = schemaInspector_->document();
                const auto selected =
                    drawingInspectionIdentity(drawingWorkspace_->selection().selectedIds());
                if (!doc || !selected || selected->assetId != doc->identity.assetId ||
                    selected->projectionId != doc->identity.projectionId ||
                    selected->viewId != doc->identity.viewId ||
                    selected->projectId != doc->identity.projectId ||
                    doc->identity.projectId != semanticProjectId_ ||
                    !pendingProjectOpen_.isEmpty() || !pendingProjectSave_.isEmpty() ||
                    !pendingSemanticRequests_.isEmpty() || !pendingTransientStudy_.isEmpty()) {
                    statusBar()->showMessage(
                        tr("Finish the current operation and reselect the switch."));
                    return;
                }
                schemaInspector_->operateContact(close);
            });
    auto* training = new QPushButton(tr("Training drawing · Create a study-ready feeder…"),
                                     drawingWorkspace_->interactionSurface());
    training->setObjectName(QStringLiteral("aimora.canvas.studyCopy"));
    training->move(8, 84);
    training->adjustSize();
    training->hide();
    connect(training, &QPushButton::clicked, this, [this] {
        const auto ready = [this] {
            return !isWindowModified() && !schemaInspector_->hasOutstandingWork() &&
                   projectClient_ && projectClient_->pendingRequestCount() == 0 &&
                   projectClient_->isReady() && pendingProjectOpen_.isEmpty() &&
                   pendingProjectSave_.isEmpty() && pendingSemanticRequests_.isEmpty() &&
                   pendingTransientStudy_.isEmpty() && !windowFilePath().isEmpty();
        };
        if (!ready()) {
            statusBar()->showMessage(
                tr("Save your drawing and finish pending edits before opening another project."));
            return;
        }
        const auto revision = semanticRevision_;
        const auto original = windowFilePath();
        bool accepted = false;
        const auto name =
            QInputDialog::getText(
                this,
                tr("Create Balanced Feeder"),
                tr("The supplied Pump Station drawing is for training and shows Q35 as an unwired "
                   "spare.\n"
                   "Create a separate 400 V feeder with connected Q35 and L35 in this folder.\n"
                   "New filename without the .aimora.yaml extension"),
                QLineEdit::Normal,
                QStringLiteral("Balanced Feeder"),
                &accepted)
                .trimmed();
        if (!accepted || !ready() || revision != semanticRevision_ || original != windowFilePath())
            return;
        if (name.isEmpty() || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\'))) {
            statusBar()->showMessage(tr("Enter a filename without a directory."));
            return;
        }
        const auto path = QFileInfo(original).dir().filePath(name + QStringLiteral(".aimora.yaml"));
        pendingProjectOpen_ = projectClient_->sendRequest(
            protocol::generated::Method::ProjectCreate,
            {{QStringLiteral("path"), path},
             {QStringLiteral("name"), name},
             {QStringLiteral("mode"), QStringLiteral("industrial_feeder")}});
        if (!pendingProjectOpen_.isEmpty()) {
            pendingProjectPath_ = path;
            copySourceRevision_ = revision;
            copySourceProject_ = semanticProjectId_;
        } else
            statusBar()->showMessage(tr("Could not request the feeder copy."));
    });
    static_cast<void>(
        drawingWorkspace_->setCustomCommandAliases(workspaceSettings_.customCommandAliases()));
    refreshDrawingAliasLabels();
    drawingWorkspace_->setCommandInputHandler([this](const QString& text) {
        if (StudioDockWidget* commandDock = panel(QStringView{u"panel.command-line"});
            commandDock != nullptr) {
            commandDock->show();
            commandDock->raise();
        }
        commandLine_->setText(text);
        commandLine_->setFocus(Qt::ShortcutFocusReason);
    });
    drawingWorkspace_->setDrawingPromptHandler([this](const QString& prompt) {
        statusBar()->showMessage(prompt);
        schemaInspector_->setTransformBlocker(drawingWorkspace_->equipmentTransformBlocker());
    });
    drawingWorkspace_->setEditRejectionHandler(
        [this](const QString& explanation) { showDrawingRejection(explanation); });
    QAction* cancelAction = registerAction(QStringLiteral("edit.cancel"),
                                           tr("Cancel Command"),
                                           QStringLiteral("Edit"),
                                           QKeySequence{Qt::Key_Escape});
    connect(cancelAction, &QAction::triggered, this, [this]() {
        static_cast<void>(drawingWorkspace_->executeCommandText(QStringView{u"cancel"}));
        commandLine_->clear();
        drawingWorkspace_->interactionSurface()->setFocus(Qt::ShortcutFocusReason);
    });
    drawingWorkspace_->setQuickInsertHandler([this](const QPoint& point, const QString& seed) {
        const auto aliases =
            seed.isEmpty() ? QStringList{} : drawingWorkspace_->commandAliases().keys();
        catalogLibrary_->showQuickInsert(point, seed, aliases);
    });
    connect(catalogLibrary_,
            &catalog::CatalogLibraryWidget::quickPreviewChanged,
            drawingWorkspace_,
            &DrawingWorkspace::previewQuickInsert);
    connect(catalogLibrary_,
            &catalog::CatalogLibraryWidget::quickInsertClosed,
            drawingWorkspace_,
            &DrawingWorkspace::closeQuickInsert);
    connect(catalogLibrary_,
            &catalog::CatalogLibraryWidget::quickPlacementRequested,
            drawingWorkspace_,
            &DrawingWorkspace::placeQuickEquipment);
    connect(catalogLibrary_,
            &catalog::CatalogLibraryWidget::canvasCommandRequested,
            this,
            [this](const QString& text) {
                commandLine_->setText(text);
                QMetaObject::invokeMethod(commandLine_, "returnPressed");
            });
    connect(schemaInspector_,
            &inspector::SchemaInspectorWidget::calculationRequested,
            this,
            [this](const QString& path) {
                const auto* doc = schemaInspector_->document();
                const auto identity =
                    drawingInspectionIdentity(drawingWorkspace_->selection().selectedIds());
                auto* calculator = commandAction(QStringView{u"calculator.cable"});
                if (!calculator || !calculator->isEnabled() || !doc || !identity ||
                    identity->assetId != doc->identity.assetId ||
                    identity->projectId != doc->identity.projectId ||
                    identity->projectionId != doc->identity.projectionId ||
                    identity->viewId != doc->identity.viewId) {
                    showDrawingRejection(tr("Select the equipment again in a connected feeder."));
                    return;
                }
                if (path == QStringLiteral("calculator.load")) {
                    if (schemaInspector_->hasLocalEdits() || !pendingSemanticRequests_.isEmpty() ||
                        !transientSetup_.value(QStringLiteral("can_edit_demand")).toBool()) {
                        showDrawingRejection(
                            tr("Finish pending equipment edits before calculating."));
                        return;
                    }
                    chooseFeederCase(true, identity->assetId);
                } else {
                    calculator->trigger();
                }
            });
    connect(schemaInspector_,
            &inspector::SchemaInspectorWidget::equipmentTransformRequested,
            this,
            [this](bool scale) {
                const auto* doc = schemaInspector_->document();
                const auto identity =
                    drawingInspectionIdentity(drawingWorkspace_->selection().selectedIds());
                if (!doc || !identity || identity->assetId != doc->identity.assetId ||
                    identity->projectionId != doc->identity.projectionId ||
                    identity->viewId != doc->identity.viewId ||
                    identity->projectId != doc->identity.projectId) {
                    showDrawingRejection(
                        tr("Select the equipment again to refresh the Inspector."));
                    return;
                }
                drawingWorkspace_->editEquipmentTransform(scale);
            });
    connect(
        schemaInspector_,
        &inspector::SchemaInspectorWidget::pendingModelChanged,
        this,
        [this](const QString& projection, const QJsonObject& option) {
            if (activeDrawingScenePayload_.isEmpty())
                return;
            // Only the presentation changes. Committed pins and routes stay authoritative.
            auto payload = activeDrawingScenePayload_;
            QVector<QPointF> pendingPins;
            if (!option.isEmpty()) {
                auto instances = payload.value(QStringLiteral("symbol_instances")).toArray();
                auto geometries = payload.value(QStringLiteral("symbol_geometries")).toArray();
                const auto key = option.value(QStringLiteral("geometry_id")).toString();
                if (key.isEmpty() || projection.isEmpty())
                    return;
                bool matched = false;
                for (qsizetype i = 0; i < instances.size(); ++i) {
                    auto item = instances.at(i).toObject();
                    if (item.value(QStringLiteral("projection_id")).toString() != projection)
                        continue;
                    const auto matrix =
                        option.value(QStringLiteral("projection_transform")).toArray();
                    if (matrix.size() != 6 ||
                        !std::all_of(matrix.cbegin(), matrix.cend(), [](const auto& value) {
                            return value.isDouble();
                        }))
                        return;
                    const QTransform transform(matrix.at(0).toDouble(),
                                               matrix.at(1).toDouble(),
                                               matrix.at(2).toDouble(),
                                               matrix.at(3).toDouble(),
                                               matrix.at(4).toDouble(),
                                               matrix.at(5).toDouble());
                    for (const auto point :
                         option.value(QStringLiteral("terminal_points")).toArray()) {
                        const auto xy = point.toArray();
                        if (xy.size() != 2 || !xy.at(0).isDouble() || !xy.at(1).isDouble())
                            return;
                        pendingPins.append(
                            transform.map(QPointF(xy.at(0).toDouble(), xy.at(1).toDouble())));
                    }
                    item.insert(QStringLiteral("transform"), matrix);
                    item.insert(QStringLiteral("geometry_id"), key);
                    instances.replace(i, item);
                    matched = true;
                    break;
                }
                if (!matched)
                    return;
                if (std::none_of(geometries.cbegin(), geometries.cend(), [&](const auto& geometry) {
                        return geometry.toObject()
                                   .value(QStringLiteral("geometry_id"))
                                   .toString() == key;
                    })) {
                    geometries.append(QJsonObject{
                        {QStringLiteral("geometry_id"), key},
                        {QStringLiteral("symbol_id"), option.value(QStringLiteral("symbol_id"))},
                        {QStringLiteral("content_sha256"),
                         option.value(QStringLiteral("content_sha256"))},
                        {QStringLiteral("primitives"), option.value(QStringLiteral("geometry"))}});
                }
                payload.insert(QStringLiteral("symbol_instances"), instances);
                payload.insert(QStringLiteral("symbol_geometries"), geometries);
            }
            auto decoded = decodeDrawingScene(payload,
                                              themeController_.tokens().textPrimary,
                                              plotLineweightPreview_,
                                              themeController_.tokens().canvas);
            if (decoded.scene) {
                drawingWorkspace_->setPresentationScene(std::move(decoded.scene));
                drawingWorkspace_->setPendingEquipmentPins(std::move(pendingPins));
            }
        });
    schemaInspector_->setModelIconProvider(
        [this](const QJsonObject& model) { return catalogLibrary_->modelPreview(model); });
    drawingWorkspace_->setModelDropHandler(
        [this](const QString& id) { return catalogLibrary_->previewDroppedModel(id); });
    drawingWorkspace_->setPlacementEndHandler([this] { schemaInspector_->clearPlacementModels(); });
    connect(schemaInspector_,
            &inspector::SchemaInspectorWidget::placementModelChanged,
            this,
            [this](const QJsonObject& model, const QJsonObject& inputs) {
                drawingWorkspace_->updatePlacementModel(
                    model, inputs, catalogLibrary_->modelPreview(model));
            });
    connect(catalogLibrary_,
            &catalog::CatalogLibraryWidget::placementRequested,
            this,
            [this](const QString& catalogId, const bool assembly) {
                if (!drawingWorkspace_->startEquipmentPlacement(
                        catalogId, assembly, catalogLibrary_->placementIcon(catalogId)))
                    return;
                const auto models = catalogLibrary_->placementModels(catalogId);
                if (!models.isEmpty()) {
                    schemaInspector_->showPlacementModels(models,
                                                          catalogLibrary_->placementQuery());
                    if (auto* inspectorDock = panel(QStringView{u"panel.inspector"})) {
                        inspectorDock->show();
                        inspectorDock->raise();
                    }
                }
            });
    connect(schemaInspector_,
            &inspector::SchemaInspectorWidget::canonicalProjectEdited,
            this,
            [this](const QString& projectId,
                   const QString& revision,
                   bool modified,
                   bool canUndo,
                   bool canRedo,
                   const QJsonObject& result) {
                if (semanticProjectId_ != projectId) {
                    return;
                }
                semanticRevision_ = revision;
                if (result.contains(QStringLiteral("equipment"))) {
                    updateProjectBrowser(result.value(QStringLiteral("equipment")).toArray());
                }
                updateTransientStudy(result);
                if (result.contains(QStringLiteral("drawing_scene"))) {
                    const auto selection =
                        drawingInspectionIdentity(drawingWorkspace_->selection().selectedIds());
                    if (!applyDrawingScene(
                            result.value(QStringLiteral("drawing_scene")).toObject()))
                        activeDrawingScenePayload_ = {};
                    if (selection.has_value()) {
                        static_cast<void>(drawingWorkspace_->replaceSelectionForSemanticIds(
                            {selection->assetId}));
                    }
                }
                setWindowModified(modified);
                if (auto* undo = commandAction(QStringView{u"edit.undo"}); undo != nullptr) {
                    undo->setEnabled(canUndo);
                }
                if (auto* redo = commandAction(QStringView{u"edit.redo"}); redo != nullptr) {
                    redo->setEnabled(canRedo);
                }
            });
    drawingWorkspace_->setInspectionSelectionHandler(
        [this](const QVector<canvas::SceneItemId>& selectedIds, bool quickEdit) {
            const auto updateBrowserSelection = [this](const QString& projection) {
                const QSignalBlocker blocker{projectBrowser_};
                projectBrowser_->setCurrentItem(nullptr);
                for (int row = 0; row < projectBrowser_->topLevelItemCount(); ++row) {
                    QTreeWidgetItem* item = projectBrowser_->topLevelItem(row);
                    if (!projection.isEmpty() && item->data(0,
                        Qt::UserRole).toString() == projection) {
                        projectBrowser_->setCurrentItem(item);
                        break;
                    }
                }
            };
            if (selectedIds.isEmpty()) {
                updateBrowserSelection({});
                schemaInspector_->clearInspection();
                return;
            }
            if (quickEdit && selectedIds.size() == 1) {
                const auto scene = drawingWorkspace_->sceneSurface()->scene();
                if (scene != nullptr) {
                    for (const auto& text : scene->texts()) {
                        if (text.id == selectedIds.first()) {
                            if (drawingWorkspace_->executeCommandText(u"ed")) {
                                static_cast<void>(
                                    drawingWorkspace_->executeCommandText(QStringView{}));
                            }
                            return;
                        }
                    }
                }
            }
            const auto identity = inspectionIdentityResolver_
                                      ? inspectionIdentityResolver_(selectedIds)
                                      : drawingInspectionIdentity(selectedIds);
            if (!identity.has_value()) {
                updateBrowserSelection({});
                schemaInspector_->clearInspection();
                return;
            }
            updateBrowserSelection(identity->assetId);
            schemaInspector_->setTransformBlocker(drawingWorkspace_->equipmentTransformBlocker());
            const auto* row = projectBrowser_->currentItem();
            schemaInspector_->inspect(*identity, row ? row->text(0) : QString{});
            if (StudioDockWidget* inspectorDock = panel(QStringView{u"panel.inspector"});
                inspectorDock != nullptr) {
                inspectorDock->show();
                inspectorDock->raise();
                if (quickEdit) {
                    schemaInspector_->setFocus(Qt::ShortcutFocusReason);
                }
            }
        });

    connect(&themeController_,
            &themes::ThemeController::themeChanged,
            this,
            [this](themes::ThemeMode, themes::ThemeMode) {
                updateTheme();
                schemaInspector_->refreshModelIcons();
                updateThemeActions();
            });
    updateTheme();
    updateThemeActions();

    restoreStatus_ = workspaceSettings_.restore(*this);
    if (restoreStatus_ == WorkspaceRestoreStatus::Restored) {
        restorePanelPins();
    } else {
        applyDefaultWorkspace();
    }
}

DrawingWorkspace* StudioMainWindow::drawingWorkspace() const noexcept {
    return drawingWorkspace_;
}

catalog::CatalogLibraryWidget* StudioMainWindow::catalogLibrary() const noexcept {
    return catalogLibrary_;
}

inspector::SchemaInspectorWidget* StudioMainWindow::schemaInspector() const noexcept {
    return schemaInspector_;
}

void StudioMainWindow::bindInspectionService(protocol::ServiceClient* client) {
    schemaInspector_->bindServiceClient(client);
}

void StudioMainWindow::setProjectFileActionHandler(std::function<void(bool create)> handler) {
    projectFileActionHandler_ = std::move(handler);
    if (projectClient_ == nullptr) {
        const bool canStartService = static_cast<bool>(projectFileActionHandler_);
        commandAction(QStringView{u"file.new"})->setEnabled(canStartService);
        commandAction(QStringView{u"file.open"})->setEnabled(canStartService);
    }
}

void StudioMainWindow::bindProjectService(protocol::ServiceClient* client) {
    for (const auto& entry :
         {qMakePair(QStringLiteral("file.new"), QStringLiteral("project.create")),
          qMakePair(QStringLiteral("file.open"), QStringLiteral("project.reference"))}) {
        if (QAction* action = commandAction(QStringView{entry.first}); action != nullptr) {
            if (projectClient_ != nullptr) {
                disconnect(projectClient_, nullptr, action, nullptr);
            }
            const bool available = client == nullptr
                                       ? static_cast<bool>(projectFileActionHandler_)
                                       : client->isReady() &&
                                             client->capabilities().contains(entry.second);
            action->setEnabled(available);
            if (client != nullptr) {
                connect(client,
                        &protocol::ServiceClient::stateChanged,
                        action,
                        [this, client, action, capability = entry.second](
                            protocol::ServiceClient::State) {
                            action->setEnabled(projectClient_ == client && client->isReady() &&
                                               client->capabilities().contains(capability));
                        });
            }
        }
    }
    disconnect(projectResponseConnection_);
    disconnect(projectStateConnection_);
    disconnect(projectDestroyedConnection_);
    if (client == nullptr) {
        projectClient_ = nullptr;
    } else {
        projectClient_ = client;
    }
    pendingProjectOpen_.clear();
    pendingProjectPath_.clear();
    copySourceProject_.clear();
    copySourceRevision_.clear();
    pendingProjectSave_.clear();
    closeAfterProjectSave_ = false;
    pendingTransientStudy_.clear();
    catalogLibrary_->setPlacementContext({});
    drawingWorkspace_->setEquipmentContext({});
    transientSetup_ = {};
    drawingWorkspace_->findChild<QPushButton*>(QStringLiteral("aimora.canvas.studyCopy"))->hide();
    lastTransientResult_ = {};
    updateTransientStudy({});
    commandAction(QStringView{u"results.last-transient"})->setEnabled(false);
    updateProjectBrowser({});
    if (QAction* save = commandAction(QStringView{u"file.save"}); save != nullptr) {
        save->setEnabled(false);
    }
    if (client == nullptr) {
        bindSemanticEditService(nullptr, {}, {});
        return;
    }
    projectStateConnection_ =
        connect(client,
                &protocol::ServiceClient::stateChanged,
                this,
                [this](protocol::ServiceClient::State state) {
                    if (state == protocol::ServiceClient::State::Failed ||
                        state == protocol::ServiceClient::State::Disconnected ||
                        state == protocol::ServiceClient::State::Closing) {
                        handleProjectServiceUnavailable();
                    }
                });
    projectDestroyedConnection_ =
        connect(client, &QObject::destroyed, this, [this]() { handleProjectServiceUnavailable(); });
    projectResponseConnection_ = connect(
        client,
        &protocol::ServiceClient::responseReceived,
        this,
        [this, client](const QString& requestId,
                       bool ok,
                       const QJsonObject& result,
                       const QString&,
                       const QString& errorMessage) {
            if (!pendingTransientStudy_.isEmpty() && requestId == pendingTransientStudy_) {
                pendingTransientStudy_.clear();
                updateTransientStudy(transientSetup_);
                statusBar()->clearMessage();
                if (!ok) {
                    QMessageBox::warning(this, tr("Study"), errorMessage);
                } else if (result.value(QStringLiteral("revision")).toString() ==
                    semanticRevision_) {
                    if (!feederScenarios().isEmpty()) {
                        if (result.value(QStringLiteral("scenario")).toString() !=
                            pendingFeederCase_ ||
                            !result.value(QStringLiteral("drawing_scene")).isObject() ||
                            !showFeederResult(result)) {
                            statusBar()->showMessage(tr(
                                "Check the feeder result and refresh the drawing."));
                        }
                        return;
                    }
                    lastTransientResult_ = result;
                    lastTransientResult_.remove(QStringLiteral("drawing_scene"));
                    commandAction(QStringView{u"results.last-transient"})->setEnabled(true);
                    showTransientStudy(lastTransientResult_);
                } else {
                    statusBar()->showMessage(tr("The circuit changed. Run the study again."));
                }
                return;
            }
            if (!pendingProjectSave_.isEmpty() && requestId == pendingProjectSave_) {
                pendingProjectSave_.clear();
                const bool closeAfterSave = std::exchange(closeAfterProjectSave_, false);
                if (ok && result.value(QStringLiteral("saved")).toBool() &&
                    result.value(QStringLiteral("revision")).toString() == semanticRevision_) {
                    setWindowModified(false);
                    if (closeAfterSave) {
                        close();
                    }
                } else {
                    QMessageBox::warning(
                        this,
                        tr("Save Project"),
                        errorMessage.isEmpty()
                            ? tr("The service did not confirm saving the current revision.")
                            : errorMessage);
                }
                return;
            }
            if (requestId != pendingProjectOpen_ || pendingProjectOpen_.isEmpty()) {
                return;
            }
            pendingProjectOpen_.clear();
            const QString openedPath = std::exchange(pendingProjectPath_, {});
            const auto prior = std::exchange(copySourceRevision_, {});
            const auto source = std::exchange(copySourceProject_, {});
            if (ok && !prior.isEmpty() &&
                (source != semanticProjectId_ || prior != semanticRevision_ || isWindowModified() ||
                 schemaInspector_->hasOutstandingWork() || !pendingSemanticRequests_.isEmpty() ||
                 !pendingProjectSave_.isEmpty() || !pendingTransientStudy_.isEmpty() ||
                 client->pendingRequestCount() != 0)) {
                const auto unused = result.value(QStringLiteral("project_id")).toString();
                if (unused.isEmpty() || unused == semanticProjectId_ || unused == source ||
                    client
                        ->sendRequest(protocol::generated::Method::ProjectClose,
                                      {{QStringLiteral("project_id"), unused}})
                        .isEmpty()) {
                    statusBar()->showMessage(
                        tr("Created %1. Could not release the unused session.").arg(openedPath));
                    return;
                }
                statusBar()->showMessage(
                    tr("Created %1. Finish your current edits before opening it.").arg(openedPath));
                return;
            }
            if (!ok) {
                QMessageBox::warning(this, tr("Open Project"), errorMessage);
                return;
            }
            const QString projectId = result.value(QStringLiteral("project_id")).toString();
            const QString revision = result.value(QStringLiteral("revision")).toString();
            if (projectId.isEmpty() || revision.isEmpty() ||
                result.value(QStringLiteral("drawing_view_id")).toString().isEmpty()) {
                QMessageBox::warning(this,
                                     tr("Open Project"),
                                     tr("The service returned an incomplete drawing session."));
                return;
            }
            if (!applyDrawingScene(result.value(QStringLiteral("drawing_scene")).toObject())) {
                return;
            }
            bindInspectionService(client);
            if (result.value(QStringLiteral("equipment_catalog")).isObject()) {
                static_cast<void>(catalogLibrary_->setDocument(
                    result.value(QStringLiteral("equipment_catalog")).toObject()));
            }
            catalogLibrary_->setPlacementContext(result.value(QStringLiteral("equipment_library"))
                .toObject());
            drawingWorkspace_->setEquipmentContext(
                result.value(QStringLiteral("equipment_library")).toObject());
            bindSemanticEditService(client, projectId, revision);
            pendingTransientStudy_.clear();
            lastTransientResult_ = {};
            commandAction(QStringView{u"results.last-transient"})->setEnabled(false);
            transientSetup_ = {};
            updateTransientStudy(result);
            updateProjectBrowser(result.value(QStringLiteral("equipment")).toArray());
            const auto views = result.value(QStringLiteral("drawing_views")).toArray();
            const bool multiModel =
                std::count_if(views.cbegin(), views.cend(), [](const QJsonValue& view) {
                    return view.toObject().value(QStringLiteral("space")) ==
                           QStringLiteral("model");
                }) > 1;
            if (hasConductorStudy() ||
                transientSetup_.value(QStringLiteral("transient_settings")).isObject() ||
                (multiModel && !result.value(QStringLiteral("equipment")).toArray().isEmpty())) {
                panel(u"panel.project-browser")->show();
                static_cast<void>(drawingWorkspace_->zoomToExtents());
            }
            semanticDrawingViewId_ = result.value(QStringLiteral("drawing_view_id")).toString();
            drawingSheetSizes_ = result.value(QStringLiteral("drawing_sheet_sizes")).toArray();
            updateDrawingViews(result.value(QStringLiteral("drawing_views")).toArray(),
                               result.value(QStringLiteral("can_edit_sheets")).toBool());
            schemaInspector_->clearInspection();
            drawingLayers_ = result.value(QStringLiteral("drawing_layers")).toArray();
            setProperty("aimoraDrawingBlocks",
                        result.value(QStringLiteral("drawing_blocks")).toArray().toVariantList());
            setProperty("aimoraDrawingLinks",
                        result.value(QStringLiteral("drawing_links")).toArray().toVariantList());
            setProperty("aimoraDrawingGroups",
                        result.value(QStringLiteral("drawing_groups")).toArray().toVariantList());
            setProperty(
                "aimoraDrawingSelectionSets",
                result.value(QStringLiteral("drawing_selection_sets")).toArray().toVariantList());
            commandAction(QStringView{u"layer.current"})->setEnabled(!drawingLayers_.isEmpty());
            const QJsonArray operations = result.value(QStringLiteral("edit_operations")).toArray();
            commandAction(QStringView{u"electrical.bayCable"})
                ->setEnabled(operations.contains(QStringLiteral("busbar.add_cable")));
            commandAction(QStringView{u"electrical.bayLoad"})
                ->setEnabled(operations.contains(QStringLiteral("busbar.add_load")));
            commandAction(QStringView{u"electrical.board"})
                ->setEnabled(operations.contains(QStringLiteral("busbar.convert")) &&
                             operations.contains(QStringLiteral("busbar.add_taps")));
            commandAction(QStringView{u"electrical.connect"})
                ->setEnabled(operations.contains(QStringLiteral("conductor.connect")));
            for (const QString& id : {QStringLiteral("edit.undo"), QStringLiteral("edit.redo")}) {
                if (QAction* action = commandAction(QStringView{id}); action != nullptr) {
                    const QString availability = id == QStringLiteral("edit.undo")
                                                     ? QStringLiteral("can_undo")
                                                     : QStringLiteral("can_redo");
                    action->setEnabled(operations.contains(id) &&
                                       result.value(availability).toBool());
                }
            }
            for (const QString& id : {QStringLiteral("draw.line"),
                                      QStringLiteral("draw.polyline"),
                                      QStringLiteral("clipboard.copy"),
                                      QStringLiteral("clipboard.cut"),
                                      QStringLiteral("clipboard.paste"),
                                      QStringLiteral("block.create"),
                                      QStringLiteral("block.insert"),
                                      QStringLiteral("block.explode"),
                                      QStringLiteral("block.rename"),
                                      QStringLiteral("block.delete"),
                                      QStringLiteral("block.rebase"),
                                      QStringLiteral("block.add"),
                                      QStringLiteral("measure.distance"),
                                      QStringLiteral("measure.area"),
                                      QStringLiteral("draw.rectangle"),
                                      QStringLiteral("draw.text"),
                                      QStringLiteral("draw.circle"),
                                      QStringLiteral("draw.arc"),
                                      QStringLiteral("draw.ellipse"),
                                      QStringLiteral("draw.dimension"),
                                      QStringLiteral("draw.radius_dimension"),
                                      QStringLiteral("draw.diameter_dimension"),
                                      QStringLiteral("draw.angle_dimension"),
                                      QStringLiteral("draw.hatch"),
                                      QStringLiteral("draw.table"),
                                      QStringLiteral("draw.leader"),
                                      QStringLiteral("modify.mirror_horizontal"),
                                      QStringLiteral("modify.mirror_vertical"),
                                      QStringLiteral("modify.rotate"),
                                      QStringLiteral("modify.rotate_quarter"),
                                      QStringLiteral("modify.text"),
                                      QStringLiteral("modify.explode_paths"),
                                      QStringLiteral("modify.join_lines"),
                                      QStringLiteral("layer.create"),
                                      QStringLiteral("layer.update"),
                                      QStringLiteral("layer.delete"),
                                      QStringLiteral("modify.layer"),
                                      QStringLiteral("modify.appearance"),
                                      QStringLiteral("modify.link"),
                                      QStringLiteral("modify.unlink"),
                                      QStringLiteral("modify.break_at_point"),
                                      QStringLiteral("modify.trim"),
                                      QStringLiteral("modify.extend"),
                                      QStringLiteral("modify.offset_through"),
                                      QStringLiteral("modify.reverse_path"),
                                      QStringLiteral("modify.align_anchor_x"),
                                      QStringLiteral("modify.align_anchor_y"),
                                      QStringLiteral("modify.distribute_anchor_x"),
                                      QStringLiteral("modify.distribute_anchor_y"),
                                      QStringLiteral("modify.copy"),
                                      QStringLiteral("modify.scale"),
                                      QStringLiteral("modify.move"),
                                      QStringLiteral("modify.erase")}) {
                if (QAction* action = commandAction(QStringView{id}); action != nullptr) {
                    action->setEnabled(operations.contains(id));
                }
            }
            setWindowModified(result.value(QStringLiteral("modified")).toBool());
            if (QAction* save = commandAction(QStringView{u"file.save"}); save != nullptr) {
                save->setEnabled(result.value(QStringLiteral("can_save")).toBool() &&
                                 client->capabilities().contains(QStringLiteral("project.save")));
            }
            const QFileInfo openedFile{openedPath};
            const QString canonicalPath = openedFile.canonicalFilePath();
            setWindowFilePath(canonicalPath.isEmpty() ? openedFile.absoluteFilePath()
                                                      : canonicalPath);
            setWindowTitle(tr("%1[*] - %2")
                               .arg(result.value(QStringLiteral("display_name")).toString(),
                                    core::ApplicationInfo::productName()));
        });
}

void StudioMainWindow::updateProjectBrowser(const QJsonArray& rows) {
    populateEquipmentBrowser(*projectBrowser_, rows);
}

void StudioMainWindow::updateTransientStudy(const QJsonObject& result) {
    if (result.contains(QStringLiteral("can_run_transient"))) {
        auto* training =
            drawingWorkspace_->findChild<QPushButton*>(QStringLiteral("aimora.canvas.studyCopy"));
        training->setVisible(result.value(QStringLiteral("training_drawing")).toString() ==
                             QStringLiteral("pump_station"));
        transientSetup_ = QJsonObject{
            {QStringLiteral("can_edit_demand"), result.value(QStringLiteral("can_edit_demand"))},
            {QStringLiteral("conductor_feeder"), result.value(QStringLiteral("conductor_feeder"))},
            {QStringLiteral("switchable_links"), result.value(QStringLiteral("switchable_links"))},
            {QStringLiteral("balanced_feeder"), result.value(QStringLiteral("balanced_feeder"))},
            {QStringLiteral("can_run_transient"),
                result.value(QStringLiteral("can_run_transient"))},
            {QStringLiteral("transient_readiness"),
                result.value(QStringLiteral("transient_readiness"))},
            {QStringLiteral("transient_settings"),
                result.value(QStringLiteral("transient_settings"))},
        };
    }
    const bool ready = transientSetup_.value(QStringLiteral("can_run_transient")).toBool();
    QAction* run = commandAction(QStringView{u"study.run-transient"});
    QAction* setup = commandAction(QStringView{u"study.transient-setup"});
    QAction* results = commandAction(QStringView{u"results.last-transient"});
    const bool feeder = !feederScenarios().isEmpty();
    commandAction(QStringView{u"calculator.cable"})
        ->setEnabled(feeder && !hasConductorStudy() && pendingTransientStudy_.isEmpty() &&
            projectClient_ &&
                     projectClient_->isReady() &&
                     projectClient_->capabilities().contains(QStringLiteral("calculator.branch")));
    auto* switching = commandAction(QStringView{u"study.switch-link"});
    switching->setEnabled(
        feeder && !hasConductorStudy() &&
            !transientSetup_.value(QStringLiteral("switchable_links")).toObject().isEmpty() &&
        transientSetup_.value(QStringLiteral("can_edit_demand")).toBool() &&
        pendingTransientStudy_.isEmpty() && projectClient_ && projectClient_->isReady());
    run->setText(hasConductorStudy() ? tr("Run Unbalanced Power Flow…") : feeder ?
        tr("Run Balanced Power Flow…") : tr("Run Transient Study"));
    setup->setText(feeder ? tr("Edit Load Demand…") : tr("Series RLC Transient Setup"));
    if (feeder) {
        const bool available = pendingTransientStudy_.isEmpty() && projectClient_ != nullptr &&
                               projectClient_->isReady();
        const bool writable = transientSetup_.value(QStringLiteral("can_edit_demand")).toBool();
        setup->setEnabled(available && writable && semanticEditClient_ != nullptr);
        run->setEnabled(available);
        run->setToolTip(!pendingTransientStudy_.isEmpty() ? tr("Running balanced power flow…")
            : writable ?
                tr("Choose Base or Peak to check supply and run. Use Setup to edit load demand.")
                       : tr("Choose Base or Peak to run. Open a writable copy to edit demand."));
        if (hasConductorStudy()) {
            setup->setText(tr("Edit Leg Demand…"));
            run->setToolTip(tr("Choose Base or Peak to solve the individual conductors."));
        }
        if (lastTransientResult_.value(QStringLiteral("revision")).toString() != semanticRevision_)
            lastTransientResult_ = {};
        results->setEnabled(!lastTransientResult_.isEmpty() && available);
        results->setText(tr("Last Power Flow Result"));
        results->setIconText(tr("Results"));
        return;
    }
    run->setEnabled(ready && pendingTransientStudy_.isEmpty() && projectClient_ != nullptr &&
        projectClient_->capabilities().contains(QStringLiteral("study.transient")));
    const auto reason = transientSetup_.value(QStringLiteral("transient_readiness")).toString();
    run->setToolTip(!pendingTransientStudy_.isEmpty() ? tr("Running transient study…")
                    : !reason.isEmpty()               ? reason
                    : run->isEnabled()                ? tr("Ready to run.")
                                                      : tr("Transient study unavailable."));
    setup->setEnabled(
        transientSetup_.value(QStringLiteral("transient_settings")).isObject());
    const QString revision = lastTransientResult_.value(QStringLiteral("revision")).toString();
    results->setIconText(!revision.isEmpty() && revision != semanticRevision_ ? tr("Stale results")
                                                                              : tr("Results"));
    results->setText(!revision.isEmpty() && revision != semanticRevision_
        ? tr("Last Transient Result (Stale)") : tr("Last Transient Result"));
}

void StudioMainWindow::showTransientSetup() {
    if (!feederScenarios().isEmpty()) {
        chooseFeederCase(true);
        return;
    }
    const QJsonObject settings =
        transientSetup_.value(QStringLiteral("transient_settings")).toObject();
    const double timestep = settings.value(QStringLiteral("timestep_s")).toString().toDouble();
    const double duration = settings.value(QStringLiteral("duration_s")).toString().toDouble();
    const QString reason = transientSetup_.value(QStringLiteral("transient_readiness")).toString();
    QMessageBox::information(this, tr("Series RLC Transient Setup"),
        tr("Initial state: zero\nTime step: %1 µs\nDuration: %2 ms\n\n%3")
            .arg(QString::number(timestep * 1.0e6), QString::number(duration * 1.0e3),
                 reason.isEmpty() ? tr("Ready to run.") : reason));
}

void StudioMainWindow::runTransientStudy() {
    if (projectClient_ == nullptr || !projectClient_->isReady() || semanticProjectId_.isEmpty() ||
        semanticRevision_.isEmpty() || !pendingTransientStudy_.isEmpty()) {
        return;
    }
    if (!feederScenarios().isEmpty()) {
        chooseFeederCase(false);
        return;
    }
    pendingTransientStudy_ = projectClient_->sendRequest(
        protocol::generated::Method::StudyRun,
        QJsonObject{{QStringLiteral("project_id"), semanticProjectId_},
                    {QStringLiteral("base_revision"), semanticRevision_}});
    if (!pendingTransientStudy_.isEmpty()) {
        updateTransientStudy(transientSetup_);
        statusBar()->showMessage(tr("Running transient study…"));
    }
}

void StudioMainWindow::showTransientStudy(const QJsonObject& result) {
    if (!feederScenarios().isEmpty()) {
        if (!showFeederResult(result)) {
            lastTransientResult_ = {};
            updateTransientStudy(transientSetup_);
            statusBar()->showMessage(tr("The feeder result is incomplete or stale. Run it again."));
        }
        return;
    }
    const QJsonArray time = result.value(QStringLiteral("time_s")).toArray();
    const QJsonObject voltage = result.value(QStringLiteral("voltage")).toObject();
    const QJsonObject current = result.value(QStringLiteral("current")).toObject();
    const QJsonArray volts = voltage.value(QStringLiteral("values")).toArray();
    const QJsonArray amps = current.value(QStringLiteral("values")).toArray();
    if (time.size() < 2 || time.size() > 2001 || volts.size() != time.size() ||
        amps.size() != time.size() ||
        voltage.value(QStringLiteral("unit")).toString() != QStringLiteral("V") ||
        current.value(QStringLiteral("unit")).toString() != QStringLiteral("A")) {
        QMessageBox::warning(this, tr("Transient Study"),
            tr("The service returned invalid waveforms."));
        return;
    }
    QDialog dialog{this};
    dialog.setWindowTitle(tr("Transient Study Results"));
    auto* layout = new QVBoxLayout{&dialog};
    auto* summary = new QLabel{&dialog};
    summary->setTextFormat(Qt::PlainText);
    layout->addWidget(summary);
    auto* samples = new QTableWidget{static_cast<int>(time.size()), 3, &dialog};
    samples->setAccessibleName(tr("Transient waveform samples"));
    samples->setEditTriggers(QAbstractItemView::NoEditTriggers);
    samples->setHorizontalHeaderLabels(
        {tr("Time (s)"), tr("Capacitor voltage (V)"), tr("Series branch current (A)")});
    double voltagePeak = 0.0;
    double currentPeak = 0.0;
    for (qsizetype sample = 0; sample < time.size(); ++sample) {
        const auto row = static_cast<int>(sample);
        const QJsonValue stamp = time.at(sample);
        const QJsonValue v = volts.at(sample);
        const QJsonValue i = amps.at(sample);
        if (!stamp.isDouble() || !v.isDouble() || !i.isDouble()) {
            QMessageBox::warning(this, tr("Transient Study"),
                tr("The service returned invalid samples."));
            return;
        }
        voltagePeak = std::max(voltagePeak, std::abs(v.toDouble()));
        currentPeak = std::max(currentPeak, std::abs(i.toDouble()));
        samples->setItem(row, 0, new QTableWidgetItem{QString::number(stamp.toDouble(), 'g', 8)});
        samples->setItem(row, 1, new QTableWidgetItem{QString::number(v.toDouble(), 'g', 8)});
        samples->setItem(row, 2, new QTableWidgetItem{QString::number(i.toDouble(), 'g', 8)});
    }
    const QString revision = result.value(QStringLiteral("revision")).toString();
    const QString state = revision == semanticRevision_ ? tr("Current result") : tr("Stale result");
    summary->setText(tr(
        "Capacitor voltage peak: %1 V\nSeries branch current peak: %2 A\n%3 · Revision %4")
                         .arg(QString::number(voltagePeak, 'g', 8), QString::number(currentPeak,
                             'g', 8),
                              state, revision.mid(7, 12)));
    samples->resizeColumnsToContents();
    auto* tabs = new QTabWidget{&dialog};
    auto* waveforms = new QWidget{tabs};
    auto* plots = new QVBoxLayout{waveforms};
    plots->addWidget(new TransientPlot{tr("Capacitor voltage (V)"), time, volts, waveforms});
    plots->addWidget(new TransientPlot{tr("Series branch current (A)"), time, amps, waveforms});
    tabs->addTab(waveforms, tr("Waveforms"));
    tabs->addTab(samples, tr("Samples"));
    layout->addWidget(tabs);
    auto* buttons = new QDialogButtonBox{QDialogButtonBox::Close, &dialog};
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(640, 460);
    dialog.exec();
}

void StudioMainWindow::handleProjectServiceUnavailable() {
    clearConductorResults();
    if (!pendingTransientStudy_.isEmpty()) {
        statusBar()->showMessage(tr("Connection lost before the study returned results."));
    }
    const bool saveInterrupted = !pendingProjectSave_.isEmpty();
    const bool interrupted = saveInterrupted || !pendingSemanticRequests_.isEmpty();
    if (interrupted) {
        setWindowModified(true);
    }
    bindInspectionService(nullptr);
    bindProjectService(nullptr);
    if (interrupted && commandLine_ != nullptr) {
        const QString explanation =
            saveInterrupted
                ? tr("Studio could not confirm the save. The current drawing is still open.")
                : tr("Service connection lost. The pending operation's outcome is unknown; "
                     "the last displayed scene is retained.");
        commandLine_->setProperty("aimoraInputRejected", true);
        commandLine_->setPlaceholderText(explanation);
        commandLine_->setAccessibleDescription(explanation);
        for (StudioDockWidget* dock : panels()) {
            if (dock->isAncestorOf(commandLine_)) {
                dock->show();
            }
        }
    }
    const QString projectPath = windowFilePath();
    if (saveInterrupted && !projectPath.isEmpty()) {
        auto* recovery = new QMessageBox(QMessageBox::Warning,
                                         tr("Save Could Not Be Confirmed"),
                                         tr("Studio could not confirm the save."),
                                         QMessageBox::Close,
                                         this);
        recovery->setAttribute(Qt::WA_DeleteOnClose);
        recovery->setTextFormat(Qt::PlainText);
        recovery->setInformativeText(
            tr("Keep this window open. To check the saved drawing, open this file by its "
               "existing path in a separate Studio window:\n%1")
                .arg(projectPath));
        auto* copyPath = recovery->addButton(tr("Copy File Path"), QMessageBox::ActionRole);
        connect(copyPath, &QPushButton::clicked, recovery, [projectPath]() {
            QApplication::clipboard()->setText(projectPath);
        });
        recovery->setDefaultButton(QMessageBox::Close);
        recovery->open();
    }
}

bool StudioMainWindow::openDrawingProject(const QString& path) {
    if (isWindowModified()) {
        QMessageBox::warning(this,
                             tr("Unsaved Drawing"),
                             tr("Save the current drawing before opening another project."));
        return false;
    }
    if (projectClient_ == nullptr || !projectClient_->isReady() || !pendingProjectOpen_.isEmpty() ||
        !pendingProjectSave_.isEmpty() || !pendingSemanticRequests_.isEmpty() ||
        path.trimmed().isEmpty()) {
        return false;
    }
    pendingProjectOpen_ = projectClient_->sendRequest(
        protocol::generated::Method::ProjectOpen,
        {{QStringLiteral("path"), path}, {QStringLiteral("mode"), QStringLiteral("drafting")}});
    if (pendingProjectOpen_.isEmpty()) {
        return false;
    }
    pendingProjectPath_ = path;
    return true;
}

bool StudioMainWindow::saveDrawingProject() {
    if (projectClient_ == nullptr || !projectClient_->isReady() || semanticProjectId_.isEmpty() ||
        semanticRevision_.isEmpty() || !pendingProjectSave_.isEmpty() ||
        !pendingProjectOpen_.isEmpty() || !pendingSemanticRequests_.isEmpty() ||
        !projectClient_->capabilities().contains(QStringLiteral("project.save"))) {
        return false;
    }
    pendingProjectSave_ =
        projectClient_->sendRequest(protocol::generated::Method::ProjectSave,
                                    {{QStringLiteral("project_id"), semanticProjectId_},
                                     {QStringLiteral("base_revision"), semanticRevision_}});
    return !pendingProjectSave_.isEmpty();
}

bool StudioMainWindow::createDrawingProject(const QString& path, const QString& name) {
    if (isWindowModified()) {
        QMessageBox::warning(this,
                             tr("Unsaved Drawing"),
                             tr("Save the current drawing before creating another project."));
        return false;
    }
    if (projectClient_ == nullptr || !projectClient_->isReady() ||
        !projectClient_->capabilities().contains(QStringLiteral("project.create")) ||
        !pendingProjectOpen_.isEmpty() || !pendingProjectSave_.isEmpty() ||
        !pendingSemanticRequests_.isEmpty() || path.trimmed().isEmpty() ||
        name.trimmed().isEmpty()) {
        return false;
    }
    QJsonObject parameters{{QStringLiteral("path"), path}, {QStringLiteral("name"), name}};
    if (projectClient_->capabilities().contains(QStringLiteral("study.transient"))) {
        parameters.insert(QStringLiteral("mode"), QStringLiteral("circuit"));
    }
    pendingProjectOpen_ = projectClient_->sendRequest(protocol::generated::Method::ProjectCreate,
        parameters);
    if (pendingProjectOpen_.isEmpty()) {
        return false;
    }
    pendingProjectPath_ = path;
    return true;
}

void StudioMainWindow::bindSemanticEditService(protocol::ServiceClient* client,
                                               QString projectId,
                                               QString baseRevision) {
    disconnect(semanticResponseConnection_);
    disconnect(semanticClientDestroyedConnection_);
    semanticEditClient_ = client;
    drawingWorkspace_->setCanonicalEditConfirmationRequired(client != nullptr);
    semanticProjectId_ = std::move(projectId);
    semanticRevision_ = std::move(baseRevision);
    pendingSemanticRequests_.clear();
    drawingSheetSizes_ = {};
    updateDrawingViews({}, false);
    drawingLayers_ = {};
    currentDrawingLayerId_.clear();
    commandAction(QStringView{u"layer.current"})->setEnabled(false);
    commandAction(QStringView{u"electrical.board"})->setEnabled(false);
    commandAction(QStringView{u"electrical.bayCable"})->setEnabled(false);
    commandAction(QStringView{u"electrical.bayLoad"})->setEnabled(false);
    commandAction(QStringView{u"electrical.connect"})->setEnabled(false);
    for (const QString& id : {QStringLiteral("draw.line"),
                              QStringLiteral("draw.polyline"),
                              QStringLiteral("draw.rectangle"),
                              QStringLiteral("draw.text"),
                              QStringLiteral("draw.circle"),
                              QStringLiteral("draw.arc"),
                              QStringLiteral("draw.ellipse"),
                              QStringLiteral("draw.dimension"),
                              QStringLiteral("draw.radius_dimension"),
                              QStringLiteral("draw.diameter_dimension"),
                              QStringLiteral("draw.angle_dimension"),
                              QStringLiteral("draw.hatch"),
                              QStringLiteral("draw.table"),
                              QStringLiteral("draw.leader"),
                              QStringLiteral("modify.mirror_horizontal"),
                              QStringLiteral("modify.mirror_vertical"),
                              QStringLiteral("modify.rotate"),
                              QStringLiteral("modify.rotate_quarter"),
                              QStringLiteral("modify.text"),
                              QStringLiteral("modify.explode_paths"),
                              QStringLiteral("modify.join_lines"),
                              QStringLiteral("layer.create"),
                              QStringLiteral("layer.update"),
                              QStringLiteral("layer.delete"),
                              QStringLiteral("modify.layer"),
                              QStringLiteral("modify.appearance"),
                              QStringLiteral("modify.link"),
                              QStringLiteral("modify.unlink"),
                              QStringLiteral("modify.break_at_point"),
                              QStringLiteral("modify.trim"),
                              QStringLiteral("modify.extend"),
                              QStringLiteral("modify.offset_through"),
                              QStringLiteral("modify.reverse_path"),
                              QStringLiteral("modify.align_anchor_x"),
                              QStringLiteral("modify.align_anchor_y"),
                              QStringLiteral("modify.distribute_anchor_x"),
                              QStringLiteral("modify.distribute_anchor_y"),
                              QStringLiteral("edit.undo"),
                              QStringLiteral("edit.redo"),
                              QStringLiteral("modify.copy"),
                              QStringLiteral("modify.scale"),
                              QStringLiteral("modify.move"),
                              QStringLiteral("modify.erase")}) {
        if (QAction* action = commandAction(QStringView{id}); action != nullptr) {
            action->setEnabled(false);
        }
    }
    drawingWorkspace_->setCanonicalEditHandler(
        [this](const commands::CanonicalEditRequest& request) {
            return dispatchSemanticEdit(request);
        });
    if (client == nullptr) {
        return;
    }
    semanticClientDestroyedConnection_ = connect(client, &QObject::destroyed, this, [this]() {
        semanticEditClient_ = nullptr;
        semanticProjectId_.clear();
        semanticRevision_.clear();
        pendingSemanticRequests_.clear();
        drawingWorkspace_->setCanonicalEditHandler({});
    });
    semanticResponseConnection_ = connect(
        client,
        &protocol::ServiceClient::responseReceived,
        this,
        [this](const QString& requestId,
               const bool ok,
               const QJsonObject& result,
               const QString&,
               const QString& errorMessage) {
            if (!pendingSemanticRequests_.remove(requestId)) {
                return;
            }
            const bool accepted = ok && result.value(QStringLiteral("status")).toString() ==
                                            QStringLiteral("accepted");
            drawingWorkspace_->resolveCanonicalEdit(accepted);
            if (accepted) {
                if (result.contains(QStringLiteral("drawing_blocks"))) {
                    setProperty(
                        "aimoraDrawingBlocks",
                        result.value(QStringLiteral("drawing_blocks")).toArray().toVariantList());
                }
                if (result.contains(QStringLiteral("drawing_links"))) {
                    setProperty(
                        "aimoraDrawingLinks",
                        result.value(QStringLiteral("drawing_links")).toArray().toVariantList());
                }
                if (result.contains(QStringLiteral("drawing_groups"))) {
                    setProperty(
                        "aimoraDrawingGroups",
                        result.value(QStringLiteral("drawing_groups")).toArray().toVariantList());
                }
                if (result.contains(QStringLiteral("drawing_selection_sets"))) {
                    setProperty("aimoraDrawingSelectionSets",
                                result.value(QStringLiteral("drawing_selection_sets"))
                                    .toArray()
                                    .toVariantList());
                }
                if (result.contains(QStringLiteral("clipboard_json"))) {
                    const QJsonValue payload = result.value(QStringLiteral("clipboard_json"));
                    const QByteArray bytes = payload.toString().toUtf8();
                    if (payload.isString() && !bytes.isEmpty() && bytes.size() <= 1'048'576) {
                        auto mime = std::make_unique<QMimeData>();
                        mime->setData(QStringLiteral("application/vnd.aimora.drafting+json"),
                                      bytes);
                        QApplication::clipboard()->setMimeData(mime.release());
                    } else {
                        QMessageBox::warning(
                            this,
                            tr("Drawing Clipboard"),
                            tr("The returned clipboard data is invalid. The system clipboard was "
                               "not changed. Undo restores a cut."));
                    }
                }
                for (const QString& id :
                     {QStringLiteral("edit.undo"), QStringLiteral("edit.redo")}) {
                    if (QAction* action = commandAction(QStringView{id}); action != nullptr) {
                        action->setEnabled(result
                                               .value(id == QStringLiteral("edit.undo")
                                                          ? QStringLiteral("can_undo")
                                                          : QStringLiteral("can_redo"))
                                               .toBool());
                    }
                }
                if (commandLine_ != nullptr) {
                    commandLine_->setProperty("aimoraInputRejected", false);
                    commandLine_->setPlaceholderText(tr("Command or coordinates"));
                    commandLine_->setAccessibleDescription(
                        tr("Enter a drafting command or coordinate input."));
                }
                const QString revision = result.value(QStringLiteral("revision")).toString();
                if (!revision.isEmpty()) {
                    semanticRevision_ = revision;
                    updateTransientStudy(result);
                    setWindowModified(result.value(QStringLiteral("modified")).toBool(true));
                    if (result.contains(QStringLiteral("drawing_layers"))) {
                        drawingLayers_ = result.value(QStringLiteral("drawing_layers")).toArray();
                    }
                }
                if (result.contains(QStringLiteral("equipment"))) {
                    updateProjectBrowser(result.value(QStringLiteral("equipment")).toArray());
                }
                if (result.contains(QStringLiteral("drawing_scene"))) {
                    if (!applyDrawingScene(
                            result.value(QStringLiteral("drawing_scene")).toObject()))
                        activeDrawingScenePayload_ = {};
                }
                const auto equipmentId =
                    result.value(QStringLiteral("selected_equipment_id")).toString();
                if (!equipmentId.isEmpty() && !activeDrawingScenePayload_.isEmpty())
                    static_cast<void>(
                        drawingWorkspace_->replaceSelectionForSemanticIds({equipmentId}));
                if (result.contains(QStringLiteral("drawing_views"))) {
                    const QString activeView =
                        result.value(QStringLiteral("drawing_view_id")).toString();
                    if (!activeView.isEmpty() && activeView != semanticDrawingViewId_) {
                        semanticDrawingViewId_ = activeView;
                        static_cast<void>(drawingWorkspace_->zoomToExtents());
                        static_cast<void>(drawingWorkspace_->executeCommandText(
                            QStringView{u"cancel"}));
                        schemaInspector_->clearInspection();
                    }
                    updateDrawingViews(result.value(QStringLiteral("drawing_views")).toArray(),
                                       result.value(QStringLiteral("can_edit_sheets")).toBool());
                }
                if (result.contains(QStringLiteral("equipment_library"))) {
                    catalogLibrary_->setPlacementContext(result.value(QStringLiteral(
                        "equipment_library")).toObject());
                    drawingWorkspace_->setEquipmentContext(
                        result.value(QStringLiteral("equipment_library")).toObject());
                    const auto boardOperations =
                        result.value(QStringLiteral("edit_operations")).toArray();
                    commandAction(QStringView{u"electrical.bayCable"})
                        ->setEnabled(boardOperations.contains(QStringLiteral("busbar.add_cable")));
                    commandAction(QStringView{u"electrical.bayLoad"})
                        ->setEnabled(boardOperations.contains(QStringLiteral("busbar.add_load")));
                    commandAction(QStringView{u"electrical.board"})
                        ->setEnabled(boardOperations.contains(QStringLiteral("busbar.convert")) &&
                                     boardOperations.contains(QStringLiteral("busbar.add_taps")));
                    commandAction(QStringView{u"electrical.connect"})
                        ->setEnabled(result.value(QStringLiteral("edit_operations"))
                                         .toArray()
                                         .contains(QStringLiteral("conductor.connect")));
                }
                if (result.value(QStringLiteral("measurement_text")).isString()) {
                    const QString measurement =
                        result.value(QStringLiteral("measurement_text")).toString();
                    if (measurement.size() <= 16384) {
                        QMessageBox::information(this, tr("Drawing Measurement"), measurement);
                    }
                }
            } else {
                showDrawingRejection(errorMessage.isEmpty()
                                         ? tr("The edit was rejected. "
                                              "Correct the input or press Esc to cancel.")
                                         : errorMessage);
            }
        });
}

void StudioMainWindow::updateDrawingViews(const QJsonArray& views, const bool canEditSheets) {
    drawingViewsMenu_->clear();
    drawingViewsMenu_->setEnabled(canEditSheets || views.size() > 1);
    QJsonArray paperViews;
    QStringList sheetIds;
    qsizetype activeSheet = -1;
    for (const auto& value : views) {
        const QJsonObject view = value.toObject();
        const QString id = view.value(QStringLiteral("id")).toString();
        QAction* action =
            drawingViewsMenu_->addAction(view.value(QStringLiteral("name")).toString());
        action->setCheckable(true);
        const bool current = id == semanticDrawingViewId_;
        const QString sheet = view.value(QStringLiteral("sheet_id")).toString();
        if (!sheet.isEmpty()) {
            if (current) {
                activeSheet = sheetIds.size();
            }
            sheetIds.append(sheet);
            paperViews.append(view);
        }
        action->setChecked(current);
        action->setEnabled(!current);
        connect(action, &QAction::triggered, this, [this, action, id]() {
            action->setChecked(false);
            commands::CanonicalEditRequest request;
            request.commandId = QStringLiteral("view.switch");
            request.attributes.insert(QStringLiteral("view_id"), id);
            static_cast<void>(dispatchSemanticEdit(request));
        });
    }
    auto* plot = commandAction(QStringView{u"output.sheets"});
    commandAction(QStringView{u"file.export-dxf"})->setEnabled(activeSheet < 0 && !views.isEmpty());
    plot->setData(paperViews);
    plot->setEnabled(!paperViews.isEmpty());
    if (!canEditSheets) {
        return;
    }
    drawingViewsMenu_->addSeparator();
    QAction* create = drawingViewsMenu_->addAction(tr("New Sheet..."));
    connect(create, &QAction::triggered, this, &StudioMainWindow::createDrawingSheet);
    if (activeSheet >= 0) {
        auto* indexAction = drawingViewsMenu_->addAction(tr("Schedule, Legend and Notes..."));
        connect(indexAction, &QAction::triggered, this, [this]() {
            const auto index = editSheetIndex(
                this, activeDrawingScenePayload_.value(QStringLiteral("paper")).toObject());
            if (!index)
                return;
            commands::CanonicalEditRequest request;
            request.commandId = QStringLiteral("sheet.index");
            request.attributes = *index;
            static_cast<void>(dispatchSemanticEdit(request));
        });
        auto* titleAction = drawingViewsMenu_->addAction(tr("Title Block and Revisions..."));
        connect(titleAction, &QAction::triggered, this, [this]() {
            const auto block = activeDrawingScenePayload_.value(QStringLiteral("paper"))
                                   .toObject()
                                   .value(QStringLiteral("title"))
                                   .toObject();
            const auto saved = block.value(QStringLiteral("revisions")).toArray();
            QDialog dialog{this};
            dialog.setWindowTitle(tr("Title Block and Revisions"));
            auto* layout = new QVBoxLayout{&dialog};
            layout->addWidget(new QLabel{
                tr("Project, sheet name and page number update automatically."), &dialog});
            auto* enabled = new QCheckBox{tr("Show title block"), &dialog};
            enabled->setChecked(true);
            layout->addWidget(enabled);
            auto* upper = new QCheckBox{tr("Place at top right"), &dialog};
            upper->setChecked(block.value(QStringLiteral("top")).toBool());
            connect(enabled, &QCheckBox::toggled, upper, &QWidget::setEnabled);
            layout->addWidget(upper);
            if (property("aimoraTitleOverlap").toBool()) {
                layout->addWidget(new QLabel{
                    tr("Drawing geometry may overlap the title block. Check its position."),
                    &dialog});
            }
            auto* grid = new QGridLayout;
            layout->addLayout(grid);
            const QStringList names{
                tr("Revision"), tr("Description"), tr("Drawn by"), tr("Approved by")};
            const QList<int> limits{12, 48, 24, 24};
            for (int col = 0; col < names.size(); ++col) {
                grid->addWidget(new QLabel{names.at(col), &dialog}, 0, col);
            }
            grid->setColumnStretch(1, 2);
            QList<QList<QLineEdit*>> fields;
            for (int row = 0; row < 6; ++row) {
                const auto values = row < saved.size() ? saved.at(row).toArray() : QJsonArray{};
                QList<QLineEdit*> editors;
                for (int col = 0; col < names.size(); ++col) {
                    auto* field = new QLineEdit{&dialog};
                    field->setAccessibleName(tr("%1 row %2").arg(names.at(col)).arg(row + 1));
                    field->setMaxLength(limits.at(col));
                    if (col < values.size())
                        field->setText(values.at(col).toString());
                    if (col == 3)
                        field->setPlaceholderText(tr("Pending"));
                    connect(enabled, &QCheckBox::toggled, field, &QWidget::setEnabled);
                    grid->addWidget(field, row + 1, col);
                    editors.append(field);
                }
                fields.append(editors);
            }
            auto* message = new QLabel{
                tr("Leave approval blank for pending review. Empty rows are omitted."), &dialog};
            layout->addWidget(message);
            auto* buttons =
                new QDialogButtonBox{QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog};
            layout->addWidget(buttons);
            QJsonArray revisions;
            connect(buttons, &QDialogButtonBox::accepted, &dialog, [&]() {
                revisions = {};
                QStringList codes;
                if (enabled->isChecked()) {
                    for (const auto& editors : fields) {
                        QStringList values;
                        for (const auto* field : editors)
                            values.append(field->text().trimmed());
                        if (values.join(QString{}).isEmpty())
                            continue;
                        if (values.at(0).isEmpty() || values.at(1).isEmpty() ||
                            values.at(2).isEmpty() ||
                            codes.contains(values.first(), Qt::CaseInsensitive)) {
                            message->setText(
                                tr("Each entry needs a unique revision, description and author."));
                            editors.first()->setFocus();
                            return;
                        }
                        codes.append(values.first());
                        revisions.append(QJsonArray::fromStringList(values));
                    }
                    if (revisions.isEmpty()) {
                        message->setText(
                            tr("Enter at least one revision or clear Show title block."));
                        fields.first().first()->setFocus();
                        return;
                    }
                }
                dialog.accept();
            });
            connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
            if (dialog.exec() != QDialog::Accepted)
                return;
            commands::CanonicalEditRequest request;
            request.commandId = QStringLiteral("sheet.title");
            request.attributes = {{QStringLiteral("revisions"), revisions},
                                  {QStringLiteral("top"), upper->isChecked()}};
            static_cast<void>(dispatchSemanticEdit(request));
        });
        auto* frameAction = drawingViewsMenu_->addAction(tr("Frame and Zones..."));
        connect(frameAction, &QAction::triggered, this, [this]() {
            const auto saved = activeDrawingScenePayload_.value(QStringLiteral("paper"))
                                   .toObject()
                                   .value(QStringLiteral("frame"))
                                   .toObject();
            QDialog dialog{this};
            dialog.setWindowTitle(tr("Frame and Zones"));
            auto* layout = new QFormLayout{&dialog};
            auto* enabled = new QCheckBox{tr("Show frame and coordinate zones"), &dialog};
            enabled->setChecked(true);
            layout->addRow(enabled);
            auto* margin = new QLineEdit{
                saved.value(QStringLiteral("margin")).toString(QStringLiteral("10")), &dialog};
            margin->setMaxLength(64);
            layout->addRow(tr("Border margin (mm)"), margin);
            const auto divisions =
                [&](const QString& name, const QString& key, int maximum, int initial) {
                    auto* count = new QSpinBox{&dialog};
                    count->setRange(1, maximum);
                    count->setValue(saved.value(key).toInt(initial));
                    layout->addRow(name, count);
                    connect(enabled, &QCheckBox::toggled, count, &QWidget::setEnabled);
                    return count;
                };
            auto* columns = divisions(tr("Numbered columns"), QStringLiteral("columns"), 99, 8);
            auto* rows = divisions(tr("Lettered rows"), QStringLiteral("rows"), 26, 4);
            connect(enabled, &QCheckBox::toggled, margin, &QWidget::setEnabled);
            auto* buttons =
                new QDialogButtonBox{QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog};
            layout->addRow(buttons);
            connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
            if (dialog.exec() != QDialog::Accepted) {
                return;
            }
            commands::CanonicalEditRequest request;
            request.commandId = QStringLiteral("sheet.frame");
            request.attributes = {{QStringLiteral("enabled"), enabled->isChecked()},
                                  {QStringLiteral("margin"), margin->text().trimmed()},
                                  {QStringLiteral("columns"), QString::number(columns->value())},
                                  {QStringLiteral("rows"), QString::number(rows->value())}};
            static_cast<void>(dispatchSemanticEdit(request));
        });
    }
    if (activeSheet >= 0 && activeDrawingScenePayload_.value(QStringLiteral("paper"))
                                .toObject()
                                .value(QStringLiteral("viewports"))
                                .toArray()
                                .isEmpty()) {
        auto* addViewport = drawingViewsMenu_->addAction(tr("Add Model Viewport..."));
        connect(addViewport, &QAction::triggered, this, [this, views]() {
            QDialog dialog{this};
            dialog.setWindowTitle(tr("Add Model Viewport"));
            auto* layout = new QFormLayout{&dialog};
            auto* models = new QComboBox{&dialog};
            for (const auto& value : views) {
                const auto row = value.toObject();
                if (row.value(QStringLiteral("space")).toString() == QStringLiteral("model")) {
                    models->addItem(row.value(QStringLiteral("name")).toString(),
                                    row.value(QStringLiteral("id")).toString());
                }
            }
            layout->addRow(tr("Model view"), models);
            const auto field = [&](const QString& label, const QString& initial) {
                auto* edit = new QLineEdit{initial, &dialog};
                edit->setMaxLength(64);
                layout->addRow(label, edit);
                return edit;
            };
            auto* margin = field(tr("Frame margin (mm)"), QStringLiteral("10"));
            auto* scale = field(tr("Paper mm per model unit"), QStringLiteral("1"));
            auto* rotation = field(tr("Rotation (degrees)"), QStringLiteral("0"));
            auto* x = field(tr("Origin X from center (mm)"), QStringLiteral("0"));
            auto* y = field(tr("Origin Y from center (mm)"), QStringLiteral("0"));
            auto* layers = new QListWidget{&dialog};
            for (const auto& value : drawingLayers_) {
                const auto layer = value.toObject();
                auto* row =
                    new QListWidgetItem{layer.value(QStringLiteral("name")).toString(), layers};
                row->setData(Qt::UserRole, layer.value(QStringLiteral("id")).toString());
                row->setCheckState(layer.value(QStringLiteral("visible")).toBool() ? Qt::Checked
                                                                                   : Qt::Unchecked);
            }
            layout->addRow(tr("Included layers"), layers);
            auto* buttons =
                new QDialogButtonBox{QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog};
            layout->addRow(buttons);
            connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
            if (dialog.exec() != QDialog::Accepted) {
                return;
            }
            commands::CanonicalEditRequest request;
            request.commandId = QStringLiteral("viewport.create");
            for (int i = 0; i < layers->count(); ++i) {
                if (layers->item(i)->checkState() == Qt::Checked) {
                    request.semanticIds.append(layers->item(i)->data(Qt::UserRole).toString());
                }
            }
            if (request.semanticIds.isEmpty()) {
                showDrawingRejection(tr("Choose at least one viewport layer."));
                return;
            }
            request.attributes = {{QStringLiteral("model"), models->currentData().toString()},
                                  {QStringLiteral("margin"), margin->text().trimmed()},
                                  {QStringLiteral("scale"), scale->text().trimmed()},
                                  {QStringLiteral("rotation"), rotation->text().trimmed()},
                                  {QStringLiteral("offset_x"), x->text().trimmed()},
                                  {QStringLiteral("offset_y"), y->text().trimmed()}};
            static_cast<void>(dispatchSemanticEdit(request));
        });
    }
    for (const qsizetype offset : {-1, 1}) {
        QAction* move = drawingViewsMenu_->addAction(
            offset < 0 ? tr("Move Sheet Earlier") : tr("Move Sheet Later"));
        const qsizetype destination = activeSheet + offset;
        const bool available = activeSheet >= 0 && destination >= 0 &&
            destination < sheetIds.size();
        move->setEnabled(available);
        if (available) {
            QStringList order = sheetIds;
            order.swapItemsAt(activeSheet, destination);
            connect(move, &QAction::triggered, this, [this, order]() {
                commands::CanonicalEditRequest request;
                request.commandId = QStringLiteral("sheet.reorder");
                request.semanticIds = order;
                static_cast<void>(dispatchSemanticEdit(request));
            });
        }
    }
}

void StudioMainWindow::extendBay(bool load) {
    const auto selected = drawingWorkspace_->selection().selectedIds();
    const auto revision = semanticRevision();
    QString source;
    QString projection;
    for (const auto& value :
         activeDrawingScenePayload_.value(QStringLiteral("symbol_instances")).toArray()) {
        const auto item = value.toObject();
        if (selected.size() == 1 &&
            item.value(QStringLiteral("item_id")).toString().toULongLong() == selected.first()) {
            source = item.value(load ? QStringLiteral("bay_load_source")
                                     : QStringLiteral("bay_cable_source"))
                         .toString();
            projection = item.value(QStringLiteral("projection_id")).toString();
        }
    }
    if (source.isEmpty() || projection.isEmpty()) {
        statusBar()->showMessage(
            load ? tr("Select one free-ended cable fed by an open board breaker.")
                 : tr("Select one open board breaker with an unused outgoing terminal."));
        return;
    }
    QDialog dialog{this};
    dialog.setWindowTitle(load ? tr("Add Load to Bay Cable") : tr("Add Cable to Open Breaker"));
    QFormLayout form{&dialog};
    form.addRow(tr("From"), new QLabel{source, &dialog});
    QLineEdit input;
    input.setObjectName(load ? QStringLiteral("aimora.bay.destination")
                             : QStringLiteral("aimora.bay.metres"));
    form.addRow(load ? tr("Destination name") : tr("Installed length (m)"), &input);
    form.addRow(new QLabel{load ? tr("Drawing only. Ratings unknown. The breaker stays open.")
                                : tr("The far terminal stays open. Drawing only."),
                           &dialog});
    QDialogButtonBox buttons{QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog};
    auto* add = buttons.button(QDialogButtonBox::Ok);
    add->setText(load ? tr("Connect Load") : tr("Connect Cable"));
    add->setEnabled(false);
    connect(&input, &QLineEdit::textChanged, &dialog, [add](const QString& text) {
        add->setEnabled(!text.trimmed().isEmpty());
    });
    connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form.addRow(&buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;
    if (revision != semanticRevision() ||
        drawingWorkspace_->selection().selectedIds() != selected) {
        statusBar()->showMessage(tr("The drawing changed. Select the breaker again."));
        return;
    }
    commands::CanonicalEditRequest request;
    request.commandId =
        load ? QStringLiteral("busbar.add_load") : QStringLiteral("busbar.add_cable");
    request.semanticIds.append(projection);
    request.attributes.insert(QStringLiteral("confirmed"), true);
    if (!load)
        request.attributes.insert(QStringLiteral("unit"), QStringLiteral("m"));
    request.attributes.insert(load ? QStringLiteral("destination") : QStringLiteral("length"),
                              input.text().trimmed());
    if (!dispatchSemanticEdit(request))
        statusBar()->showMessage(tr("Finish the pending edit before extending the bay."));
}

void StudioMainWindow::editBoardSection() {
    const auto selected = drawingWorkspace_->selection().selectedIds();
    const auto items = activeDrawingScenePayload_.value(QStringLiteral("items")).toArray();
    QJsonObject line;
    for (const auto& value : items) {
        const auto item = value.toObject();
        if (selected.size() == 1 &&
            item.value(QStringLiteral("item_id")).toString().toULongLong() == selected.first() &&
            item.value(QStringLiteral("kind")).toString() == QStringLiteral("line")) {
            line = item;
            break;
        }
    }
    const auto points = line.value(QStringLiteral("points")).toArray();
    if (points.size() != 2 || points.first().toArray().at(1) != points.last().toArray().at(1)) {
        statusBar()->showMessage(
            tr("Select one horizontal board line, then choose Convert Board or Edit Taps."));
        return;
    }
    const auto revision = semanticRevision_;
    const auto view = semanticDrawingViewId_;
    const auto project = semanticProjectId_;
    const auto first = points.first().toArray();
    const double x1 = first.at(0).toDouble();
    const double x2 = points.last().toArray().at(0).toDouble();
    const double left = std::min(x1, x2);
    const double right = std::max(x1, x2);
    const QString node = line.value(QStringLiteral("bus_section_node")).toString();
    const bool convert = node.isEmpty();
    QDialog dialog{this};
    dialog.setObjectName(QStringLiteral("aimora.board"));
    dialog.setWindowTitle(convert ? tr("Convert Board Line") : tr("Edit Board Taps"));
    QFormLayout form{&dialog};
    form.addRow(tr("Board"),
                new QLabel{line.value(QStringLiteral("owner_id")).toString(), &dialog});
    form.addRow(tr("Drawing X range"), new QLabel{tr("%1 to %2").arg(left).arg(right), &dialog});
    QComboBox leads;
    QComboBox tapAction;
    QLineEdit destination;
    QCheckBox confirmRemoval{tr("Remove this unused tap and keep the board bounds")};
    QCheckBox confirmBay{tr("Connect incoming only. Leave outgoing open. Drawing only.")};
    const auto startingBay = [&]() { return tapAction.currentData(Qt::UserRole + 2).toBool(); };
    const auto removing = [&]() { return tapAction.currentData(Qt::UserRole + 1).toBool(); };
    QLineEdit start;
    QSpinBox count;
    QLineEdit spacing;
    QCheckBox extendBoard{tr("Extend board to include new taps")};
    QCheckBox replaceUnused{tr("Replace unused taps and keep connected ways")};
    commands::CanonicalEditRequest request;
    request.semanticIds.append(line.value(QStringLiteral("owner_id")).toString());
    if (convert) {
        request.commandId = QStringLiteral("busbar.convert");
        for (const auto& value : items) {
            const auto item = value.toObject();
            const auto circuit = item.value(QStringLiteral("electrical_node")).toString();
            const auto path = item.value(QStringLiteral("points")).toArray();
            if (circuit.isEmpty() || path.isEmpty())
                continue;
            const auto end = path.last().toArray();
            if (end.at(1) != first.at(1) || end.at(0).toDouble() < left ||
                end.at(0).toDouble() > right)
                continue;
            const auto owner = item.value(QStringLiteral("owner_id")).toString();
            leads.addItem(tr("%1 · %2").arg(owner, circuit), owner);
        }
        if (leads.count() == 0) {
            statusBar()->showMessage(
                tr("No visible lead ends on this line. Crossings cannot establish a board."));
            return;
        }
        leads.setObjectName(QStringLiteral("aimora.board.lead"));
        leads.setPlaceholderText(tr("Choose an existing lead"));
        leads.setCurrentIndex(-1);
        form.addRow(tr("Lead and node"), &leads);
        form.addRow(new QLabel{tr("Register taps at the chosen node’s lead ends on this line.\n"
                                  "Existing wiring and labels stay in place."),
                               &dialog});
    } else {
        request.commandId = QStringLiteral("busbar.add_taps");
        form.addRow(tr("Node"), new QLabel{node, &dialog});
        tapAction.setObjectName(QStringLiteral("aimora.board.action"));
        tapAction.addItem(tr("Add taps"));
        for (const auto& entry :
             activeDrawingScenePayload_.value(QStringLiteral("symbol_instances")).toArray()) {
            const auto instance = entry.toObject();
            if (instance.value(QStringLiteral("bus_section")).toString() !=
                request.semanticIds.first())
                continue;
            const auto id = instance.value(QStringLiteral("projection_id")).toString();
            const auto x = instance.value(QStringLiteral("movable_tap_x")).toString();
            if (id.isEmpty() || x.isEmpty())
                continue;
            tapAction.addItem(tr("Move unused tap at X = %1").arg(x), id);
            if (instance.value(QStringLiteral("can_remove_tap")).toBool()) {
                tapAction.addItem(tr("Remove unused tap at X = %1").arg(x), id);
                tapAction.setItemData(tapAction.count() - 1, true, Qt::UserRole + 1);
            }
            if (instance.value(QStringLiteral("can_start_bay")).toBool()) {
                tapAction.addItem(tr("Add open breaker below tap at X = %1").arg(x), id);
                tapAction.setItemData(tapAction.count() - 1, true, Qt::UserRole + 2);
            }
        }
        if (tapAction.count() > 1)
            form.addRow(tr("Action"), &tapAction);
        const int firstAddRow = form.rowCount();
        start.setObjectName(QStringLiteral("aimora.board.x"));
        count.setObjectName(QStringLiteral("aimora.board.count"));
        spacing.setObjectName(QStringLiteral("aimora.board.spacing"));
        count.setRange(1, 64);
        spacing.setEnabled(false);
        form.addRow(tr("First X"), &start);
        form.addRow(tr("New taps"), &count);
        form.addRow(tr("Spacing to right"), &spacing);
        if (line.value(QStringLiteral("can_extend_board")).toBool()) {
            extendBoard.setObjectName(QStringLiteral("aimora.board.extend"));
            form.addRow(&extendBoard);
            form.addRow(new QLabel{
                tr("Extension stops at the outer taps. Crossings stay separate."), &dialog});
        }
        form.addRow(&replaceUnused);
        form.addRow(new QLabel{tr("Use Wire to connect equipment to the new taps."), &dialog});
        if (tapAction.count() > 1) {
            const int firstMoveRow = form.rowCount();
            destination.setObjectName(QStringLiteral("aimora.board.destination"));
            destination.setMaxLength(64);
            form.addRow(tr("New X"), &destination);
            form.addRow(new QLabel{tr("Choose a clear position within this board."), &dialog});
            const int confirmRow = form.rowCount();
            confirmRemoval.setObjectName(QStringLiteral("aimora.board.confirmRemoval"));
            form.addRow(&confirmRemoval);
            confirmBay.setObjectName(QStringLiteral("aimora.board.confirmBay"));
            form.addRow(&confirmBay);
            const auto showFields = [&, firstAddRow, firstMoveRow, confirmRow](int index) {
                const bool remove = removing();
                for (int row = firstAddRow; row < confirmRow; ++row)
                    form.setRowVisible(row,
                                       row < firstMoveRow ? index == 0
                                                          : index > 0 && !remove && !startingBay());
                form.setRowVisible(confirmRow, remove);
                form.setRowVisible(confirmRow + 1, startingBay());
                confirmBay.setChecked(false);
                confirmRemoval.setChecked(false);
                destination.clear();
            };
            connect(&tapAction, &QComboBox::currentIndexChanged, &dialog, showFields);
            showFields(0);
        }
    }
    QDialogButtonBox buttons{QDialogButtonBox::Ok | QDialogButtonBox::Cancel};
    auto* accept = buttons.button(QDialogButtonBox::Ok);
    accept->setText(convert ? tr("Convert") : tr("Add Taps"));
    const auto updateInput = [&]() {
        if (startingBay()) {
            accept->setText(tr("Add Open Breaker"));
            accept->setEnabled(confirmBay.isChecked());
            return;
        }
        if (removing()) {
            accept->setText(tr("Remove Tap"));
            accept->setEnabled(confirmRemoval.isChecked());
            return;
        }
        if (tapAction.currentIndex() > 0) {
            accept->setText(tr("Move Tap"));
            accept->setEnabled(!destination.text().trimmed().isEmpty());
            return;
        }
        if (!convert)
            accept->setText(tr("Add Taps"));
        spacing.setEnabled(count.value() > 1);
        accept->setEnabled(convert
                               ? leads.currentIndex() >= 0
                               : !start.text().trimmed().isEmpty() &&
                                     (count.value() == 1 || !spacing.text().trimmed().isEmpty()));
    };
    connect(&tapAction, &QComboBox::currentIndexChanged, &dialog, updateInput);
    connect(&confirmBay, &QCheckBox::toggled, &dialog, updateInput);
    connect(&confirmRemoval, &QCheckBox::toggled, &dialog, updateInput);
    connect(&destination, &QLineEdit::textChanged, &dialog, updateInput);
    connect(&leads, &QComboBox::currentIndexChanged, &dialog, updateInput);
    connect(&count, &QSpinBox::valueChanged, &dialog, updateInput);
    connect(&start, &QLineEdit::textChanged, &dialog, updateInput);
    connect(&spacing, &QLineEdit::textChanged, &dialog, updateInput);
    updateInput();
    connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form.addRow(&buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;
    if (convert) {
        request.semanticIds.append(leads.currentData().toString());
    } else if (startingBay()) {
        if (!confirmBay.isChecked())
            return;
        request.commandId = QStringLiteral("busbar.start_bay");
        request.semanticIds.append(tapAction.currentData().toString());
        request.attributes.insert(QStringLiteral("confirmed"), true);
    } else if (removing()) {
        if (!confirmRemoval.isChecked())
            return;
        request.commandId = QStringLiteral("busbar.remove_tap");
        request.semanticIds.append(tapAction.currentData().toString());
        request.attributes.insert(QStringLiteral("confirmed"), true);
    } else if (tapAction.currentIndex() > 0) {
        request.commandId = QStringLiteral("busbar.move_tap");
        request.semanticIds.append(tapAction.currentData().toString());
        request.attributes.insert(QStringLiteral("x"), destination.text().trimmed());
    } else {
        if (extendBoard.isChecked())
            request.attributes.insert(QStringLiteral("extend_board"), true);
        request.attributes.insert(QStringLiteral("replace_unused"), replaceUnused.isChecked());
        request.attributes.insert(QStringLiteral("first_x"), start.text().trimmed());
        request.attributes.insert(QStringLiteral("count"), count.value());
        request.attributes.insert(QStringLiteral("spacing"),
                                  count.value() == 1 ? QStringLiteral("0")
                                                     : spacing.text().trimmed());
    }
    if (revision != semanticRevision_ || view != semanticDrawingViewId_ ||
        project != semanticProjectId_ || selected != drawingWorkspace_->selection().selectedIds() ||
        !dispatchSemanticEdit(request)) {
        statusBar()->showMessage(
            tr("Board edit unavailable. Reselect the board after the current edit finishes."));
    }
}

void StudioMainWindow::createDrawingSheet() {
    QDialog dialog{this};
    dialog.setWindowTitle(tr("New Drawing Sheet"));
    auto* layout = new QFormLayout{&dialog};
    auto* name = new QLineEdit{&dialog};
    auto* width = new QLineEdit{QStringLiteral("420"), &dialog};
    auto* height = new QLineEdit{QStringLiteral("297"), &dialog};
    width->setMaxLength(64);
    height->setMaxLength(64);
    layout->addRow(tr("Sheet name"), name);
    if (!drawingSheetSizes_.isEmpty()) {
        auto* size = new QComboBox{&dialog};
        auto* orientation = new QComboBox{&dialog};
        size->addItem(tr("Custom"));
        for (const auto& value : drawingSheetSizes_) {
            size->addItem(value.toObject().value(QStringLiteral("name")).toString());
        }
        orientation->addItem(tr("Portrait"));
        orientation->addItem(tr("Landscape"));
        orientation->setEnabled(false);
        const auto updateDimensions = [this, size, orientation, width, height]() {
            const int preset = size->currentIndex() - 1;
            const bool standard = preset >= 0;
            orientation->setEnabled(standard);
            width->setReadOnly(standard);
            height->setReadOnly(standard);
            if (standard) {
                const auto dimensions = drawingSheetSizes_.at(preset).toObject();
                const bool landscape = orientation->currentIndex() == 1;
                width->setText(
                    dimensions.value(landscape ? QStringLiteral("height") : QStringLiteral("width"))
                        .toString());
                height->setText(
                    dimensions.value(landscape ? QStringLiteral("width") : QStringLiteral("height"))
                        .toString());
            }
        };
        connect(size, &QComboBox::currentIndexChanged, &dialog, updateDimensions);
        connect(orientation, &QComboBox::currentIndexChanged, &dialog, updateDimensions);
        layout->addRow(tr("Sheet size"), size);
        layout->addRow(tr("Orientation"), orientation);
    }
    layout->addRow(tr("Width (mm)"), width);
    layout->addRow(tr("Height (mm)"), height);
    auto* buttons = new QDialogButtonBox{QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog};
    layout->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    name->setFocus();
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    commands::CanonicalEditRequest request;
    request.commandId = QStringLiteral("sheet.create");
    request.attributes = {{QStringLiteral("name"), name->text().trimmed()},
                          {QStringLiteral("width"), width->text().trimmed()},
                          {QStringLiteral("height"), height->text().trimmed()}};
    static_cast<void>(dispatchSemanticEdit(request));
}

void StudioMainWindow::showDrawingRejection(const QString& explanation) {
    if (commandLine_ == nullptr) {
        return;
    }
    commandLine_->setProperty("aimoraInputRejected", true);
    commandLine_->setPlaceholderText(explanation);
    commandLine_->setAccessibleDescription(explanation);
    if (auto* dock = panel(QStringView{u"panel.command-line"}); dock != nullptr) {
        dock->show();
    }
    commandLine_->setFocus(Qt::OtherFocusReason);
}

QString StudioMainWindow::semanticRevision() const {
    return semanticRevision_;
}

bool StudioMainWindow::applyDrawingScene(const QJsonObject& payload) {
    auto decoded = decodeDrawingScene(payload,
                                      themeController_.tokens().textPrimary,
                                      plotLineweightPreview_,
                                      themeController_.tokens().canvas);
    if (!decoded.scene) {
        QMessageBox::warning(this, tr("Drawing Display"), decoded.error);
        return false;
    }
    activeDrawingScenePayload_ = payload;
    drawingWorkspace_->setScene(std::move(decoded.scene));
    drawingWorkspace_->setRouteNodes(std::move(decoded.routeNodes));
    drawingWorkspace_->setElectricalPortSnaps(std::move(decoded.electricalPorts));
    drawingWorkspace_->setSemanticItemIds(std::move(decoded.ownerIds));
    drawingWorkspace_->setSemanticMemberIds(std::move(decoded.memberIds));
    drawingWorkspace_->setEditableTextIds(std::move(decoded.editableTextIds));
    const QString previousDisplayWarning = property("aimoraDrawingDisplayWarning").toString();
    QStringList unsupportedOwners;
    for (const auto& owner : decoded.unsupportedOwnerIds) {
        unsupportedOwners.append(owner);
    }
    setProperty("aimoraUnsupportedDrawingOwners", unsupportedOwners);
    if (!unsupportedOwners.isEmpty()) {
        statusBar()->showMessage(tr("Limited drawing display: %1 unsupported objects (%2). "
                                    "Canonical objects are preserved.")
                                     .arg(unsupportedOwners.size())
                                     .arg(unsupportedOwners.mid(0, 8).join(QStringLiteral(", "))));
    }
    setProperty("aimoraTitleOverlap", decoded.possibleTitleOverlap);
    if (decoded.possibleTitleOverlap) {
        const auto warning =
            tr("Possible title block overlap. Check Title Block and Revisions in Drawing Views.");
        statusBar()->showMessage(unsupportedOwners.isEmpty() ? warning
                                                             : statusBar()->currentMessage() +
                                                                   QStringLiteral(" ") + warning);
    }
    if (!decoded.indexWarning.isEmpty()) {
        const auto previous = !unsupportedOwners.isEmpty() || decoded.possibleTitleOverlap
                                  ? statusBar()->currentMessage() + QStringLiteral(" ")
                                  : QString{};
        statusBar()->showMessage(previous + decoded.indexWarning);
    }
    const bool displayWarning = !unsupportedOwners.isEmpty() || decoded.possibleTitleOverlap ||
                                !decoded.indexWarning.isEmpty();
    setProperty("aimoraCrossedLabel", decoded.crossedLabel);
    if (!decoded.crossedLabel.isEmpty()) {
        const auto previous =
            displayWarning ? statusBar()->currentMessage() + QStringLiteral(" ") : QString{};
        statusBar()->showMessage(
            previous + tr(
                "A wire may cross “%1”. Move the equipment or label to clear the wire.")
                           .arg(decoded.crossedLabel));
    }
    if (displayWarning || !decoded.crossedLabel.isEmpty()) {
        setProperty("aimoraDrawingDisplayWarning", statusBar()->currentMessage());
    } else {
        setProperty("aimoraDrawingDisplayWarning", QString{});
        if (!previousDisplayWarning.isEmpty() &&
            statusBar()->currentMessage() == previousDisplayWarning) {
            statusBar()->clearMessage();
        }
    }
    return true;
}

std::optional<inspector::InspectionIdentity>
StudioMainWindow::drawingInspectionIdentity(const QVector<canvas::SceneItemId>& selectedIds) const {
    if (selectedIds.size() != 1 || semanticProjectId_.isEmpty() ||
        semanticDrawingViewId_.isEmpty()) {
        return std::nullopt;
    }
    const auto items = activeDrawingScenePayload_.value(QStringLiteral("items")).toArray();
    for (const auto& value : items) {
        const auto item = value.toObject();
        if (item.value(QStringLiteral("item_id")).toString().toULongLong() != selectedIds.first()) {
            continue;
        }
        const auto node = item.value(QStringLiteral("electrical_node")).toString();
        if (!node.isEmpty()) {
            return inspector::InspectionIdentity{semanticProjectId_,
                                                 node,
                                                 {node},
                                                 item.value(QStringLiteral("owner_id")).toString(),
                                                 semanticDrawingViewId_,
                                                 {},
                                                 {}};
        }
    }
    const auto instances =
        activeDrawingScenePayload_.value(QStringLiteral("symbol_instances")).toArray();
    for (const auto& value : instances) {
        const auto instance = value.toObject();
        if (instance.value(QStringLiteral("item_id")).toString().toULongLong() !=
            selectedIds.first()) {
            continue;
        }
        const auto asset = instance.value(QStringLiteral("owner_id")).toString();
        const auto projection = instance.value(QStringLiteral("projection_id")).toString();
        if (asset.isEmpty() || projection.isEmpty()) {
            return std::nullopt;
        }
        return inspector::InspectionIdentity{
            semanticProjectId_, asset, {asset}, projection, semanticDrawingViewId_, {}, {}};
    }
    return std::nullopt;
}

void StudioMainWindow::setPlotLineweightPreview(const bool enabled) {
    if (plotLineweightPreview_ == enabled) {
        return;
    }
    plotLineweightPreview_ = enabled;
    if (activeDrawingScenePayload_.isEmpty()) {
        return;
    }
    auto decoded = decodeDrawingScene(activeDrawingScenePayload_,
                                      themeController_.tokens().textPrimary,
                                      plotLineweightPreview_,
                                      themeController_.tokens().canvas);
    if (!decoded.scene) {
        plotLineweightPreview_ = !enabled;
        if (auto* previewAction = findChild<QAction*>(QStringLiteral("view.plot-lineweights"));
            previewAction != nullptr) {
            const bool signalsWereBlocked = previewAction->blockSignals(true);
            previewAction->setChecked(plotLineweightPreview_);
            previewAction->blockSignals(signalsWereBlocked);
        }
        return;
    }
    drawingWorkspace_->setPresentationScene(std::move(decoded.scene));
}

bool StudioMainWindow::dispatchSemanticEdit(const commands::CanonicalEditRequest& request) {
    if (request.commandId == QStringLiteral("selection_set.apply")) {
        QStringList names;
        const auto sets =
            QJsonArray::fromVariantList(property("aimoraDrawingSelectionSets").toList());
        for (const auto& value : sets) {
            names.append(value.toObject().value(QStringLiteral("name")).toString());
        }
        if (names.isEmpty() || drawingWorkspace_ == nullptr) {
            QMessageBox::information(
                this, tr("Apply Selection Set"), tr("This view has no saved selection sets."));
            return false;
        }
        bool accepted = false;
        const QString name = QInputDialog::getItem(
            this, tr("Apply Selection Set"), tr("Selection set:"), names, 0, false, &accepted);
        if (!accepted) {
            return false;
        }
        for (const auto& value : sets) {
            const QJsonObject row = value.toObject();
            if (row.value(QStringLiteral("name")).toString() != name) {
                continue;
            }
            QStringList memberIds;
            for (const auto& member : row.value(QStringLiteral("member_ids")).toArray()) {
                memberIds.append(member.toString());
            }
            return drawingWorkspace_->replaceSelectionForSemanticIds(memberIds);
        }
        return false;
    }
    if (!pendingProjectOpen_.isEmpty() || !pendingProjectSave_.isEmpty() ||
        !pendingSemanticRequests_.isEmpty() || semanticEditClient_ == nullptr ||
        !semanticEditClient_->isReady() ||
        !semanticEditClient_->capabilities().contains(QStringLiteral("semantic.transaction")) ||
        semanticProjectId_.trimmed().isEmpty() || semanticRevision_.trimmed().isEmpty() ||
        (request.semanticIds.isEmpty() && request.commandId != QStringLiteral("layout.initial") &&
         request.commandId != QStringLiteral("layout.full") &&
         request.commandId != QStringLiteral("view.switch") &&
         request.commandId != QStringLiteral("sheet.create") &&
         request.commandId != QStringLiteral("sheet.frame") &&
         request.commandId != QStringLiteral("sheet.title") &&
         request.commandId != QStringLiteral("sheet.index") &&
         request.commandId != QStringLiteral("draw.line") &&
         request.commandId != QStringLiteral("draw.polyline") &&
         request.commandId != QStringLiteral("draw.rectangle") &&
         request.commandId != QStringLiteral("draw.circle") &&
         request.commandId != QStringLiteral("draw.arc") &&
         request.commandId != QStringLiteral("draw.ellipse") &&
         request.commandId != QStringLiteral("draw.dimension") &&
         request.commandId != QStringLiteral("draw.radius_dimension") &&
         request.commandId != QStringLiteral("draw.diameter_dimension") &&
         request.commandId != QStringLiteral("draw.angle_dimension") &&
         request.commandId != QStringLiteral("draw.hatch") &&
         request.commandId != QStringLiteral("draw.table") &&
         request.commandId != QStringLiteral("draw.leader") &&
         request.commandId != QStringLiteral("edit.undo") &&
         request.commandId != QStringLiteral("edit.redo") &&
         request.commandId != QStringLiteral("layer.create") &&
         request.commandId != QStringLiteral("layer.update") &&
         request.commandId != QStringLiteral("layer.delete") &&
         request.commandId != QStringLiteral("clipboard.paste") &&
         request.commandId != QStringLiteral("block.insert") &&
         request.commandId != QStringLiteral("block.rename") &&
         request.commandId != QStringLiteral("block.delete") &&
         request.commandId != QStringLiteral("block.rebase") &&
         request.commandId != QStringLiteral("block.remove") &&
         request.commandId != QStringLiteral("group.ungroup") &&
         request.commandId != QStringLiteral("group.rename") &&
         request.commandId != QStringLiteral("selection_set.delete") &&
         request.commandId != QStringLiteral("selection_set.rename") &&
         request.commandId != QStringLiteral("selection_set.apply") &&
         request.commandId != QStringLiteral("measure.distance") &&
         request.commandId != QStringLiteral("measure.area") &&
         request.commandId != QStringLiteral("draw.text"))) {
        return false;
    }
    QString operation = request.commandId;
    if (operation == QStringLiteral("electrical.connect")) {
        operation = QStringLiteral("conductor.connect");
    }
    static const QSet<QString> supportedOperations{
        QStringLiteral("study.switch_link"),
        QStringLiteral("calculator.apply_length"),
        QStringLiteral("calculator.record_series"),
        QStringLiteral("study.edit_demand"),
        QStringLiteral("measure.distance"),
        QStringLiteral("measure.area"),
        QStringLiteral("block.create"),
        QStringLiteral("block.insert"),
        QStringLiteral("block.explode"),
        QStringLiteral("block.rename"),
        QStringLiteral("block.delete"),
        QStringLiteral("block.rebase"),
        QStringLiteral("block.add"),
        QStringLiteral("block.remove"),
        QStringLiteral("group.create"),
        QStringLiteral("group.rename"),
        QStringLiteral("group.ungroup"),
        QStringLiteral("selection_set.create"),
        QStringLiteral("selection_set.delete"),
        QStringLiteral("selection_set.rename"),
        QStringLiteral("clipboard.copy"),
        QStringLiteral("clipboard.cut"),
        QStringLiteral("clipboard.paste"),
        QStringLiteral("equipment.place"),
        QStringLiteral("conductor.connect"),
        QStringLiteral("busbar.convert"),
        QStringLiteral("busbar.add_taps"),
        QStringLiteral("busbar.move_tap"),
        QStringLiteral("busbar.remove_tap"),
        QStringLiteral("busbar.start_bay"),
        QStringLiteral("busbar.add_cable"),
        QStringLiteral("busbar.add_load"),
        QStringLiteral("junction.update"),
        QStringLiteral("projection.edit"),
        QStringLiteral("route.edit"),
        QStringLiteral("projection.remove"),
        QStringLiteral("asset.delete"),
        QStringLiteral("cross_reference.update"),
        QStringLiteral("cross_reference.detach"),
        QStringLiteral("layout.initial"),
        QStringLiteral("layout.full"),
        QStringLiteral("layout.local"),
        QStringLiteral("layout.incremental"),
        QStringLiteral("view.switch"),
        QStringLiteral("sheet.create"),
        QStringLiteral("sheet.reorder"),
        QStringLiteral("sheet.frame"),
        QStringLiteral("sheet.title"),
        QStringLiteral("sheet.index"),
        QStringLiteral("viewport.create"),
        QStringLiteral("draw.line"),
        QStringLiteral("draw.polyline"),
        QStringLiteral("draw.rectangle"),
        QStringLiteral("draw.text"),
        QStringLiteral("draw.circle"),
        QStringLiteral("draw.arc"),
        QStringLiteral("draw.ellipse"),
        QStringLiteral("draw.dimension"),
        QStringLiteral("draw.radius_dimension"),
        QStringLiteral("draw.diameter_dimension"),
        QStringLiteral("draw.angle_dimension"),
        QStringLiteral("draw.hatch"),
        QStringLiteral("draw.table"),
        QStringLiteral("draw.leader"),
        QStringLiteral("modify.mirror_horizontal"),
        QStringLiteral("modify.mirror_vertical"),
        QStringLiteral("modify.rotate"),
        QStringLiteral("modify.rotate_quarter"),
        QStringLiteral("modify.text"),
        QStringLiteral("modify.explode_paths"),
        QStringLiteral("modify.join_lines"),
        QStringLiteral("layer.create"),
        QStringLiteral("layer.update"),
        QStringLiteral("layer.delete"),
        QStringLiteral("modify.layer"),
        QStringLiteral("modify.appearance"),
        QStringLiteral("modify.link"),
        QStringLiteral("modify.unlink"),
        QStringLiteral("modify.break_at_point"),
        QStringLiteral("modify.trim"),
        QStringLiteral("modify.extend"),
        QStringLiteral("modify.offset_through"),
        QStringLiteral("modify.reverse_path"),
        QStringLiteral("modify.align_anchor_x"),
        QStringLiteral("modify.align_anchor_y"),
        QStringLiteral("modify.distribute_anchor_x"),
        QStringLiteral("modify.distribute_anchor_y"),
        QStringLiteral("edit.undo"),
        QStringLiteral("edit.redo"),
        QStringLiteral("modify.move"),
        QStringLiteral("modify.copy"),
        QStringLiteral("modify.scale"),
        QStringLiteral("modify.erase"),
    };
    if (!supportedOperations.contains(operation)) {
        return false;
    }
    QJsonArray semanticIds;
    for (const QString& semanticId : request.semanticIds) {
        semanticIds.append(semanticId);
    }
    QJsonArray points;
    for (const QPointF& point : request.points) {
        points.append(QJsonArray{point.x(), point.y()});
    }
    QJsonObject attributes = request.attributes;
    if (operation == QStringLiteral("modify.link") ||
        operation == QStringLiteral("modify.unlink")) {
        if (semanticIds.size() != 1) {
            return false;
        }
        if (operation == QStringLiteral("modify.link") &&
            !attributes.contains(QStringLiteral("target"))) {
            QString currentTarget;
            const auto links = QJsonArray::fromVariantList(property("aimoraDrawingLinks").toList());
            for (const auto& value : links) {
                const QJsonObject link = value.toObject();
                if (link.value(QStringLiteral("owner_id")) == semanticIds.first()) {
                    currentTarget = link.value(QStringLiteral("target")).toString();
                    break;
                }
            }
            const QRegularExpression validTarget{
                QStringLiteral("^https://[A-Za-z0-9][A-Za-z0-9.-]*[A-Za-z0-9]"
                               "(?::[0-9]{1,5})?(?:[/#?][^\\s\\p{Cc}]*)?$")};
            QString proposed = currentTarget;
            for (;;) {
                bool accepted = false;
                proposed = QInputDialog::getText(this,
                                                 tr("External Drawing Link"),
                                                 tr("HTTPS target:"),
                                                 QLineEdit::Normal,
                                                 proposed,
                                                 &accepted);
                if (!accepted) {
                    return false;
                }
                if (proposed.toUtf8().size() <= 2048 && validTarget.match(proposed).hasMatch()) {
                    break;
                }
                statusBar()->showMessage(tr("Enter a valid HTTPS target without credentials."));
            }
            attributes.insert(QStringLiteral("target"), proposed);
        }
    }
    if (operation == QStringLiteral("block.rename") ||
        operation == QStringLiteral("block.delete") ||
        operation == QStringLiteral("block.rebase") ||
        operation == QStringLiteral("block.remove")) {
        QStringList names;
        const auto blocks = QJsonArray::fromVariantList(property("aimoraDrawingBlocks").toList());
        for (const auto& value : blocks) {
            names.append(value.toObject().value(QStringLiteral("name")).toString());
        }
        if (names.isEmpty()) {
            QMessageBox::information(
                this, tr("Manage Geometry Blocks"), tr("This document has no block definitions."));
            return false;
        }
        bool accepted = false;
        const QString name = QInputDialog::getItem(
            this,
            tr("Manage Geometry Blocks"),
            operation == QStringLiteral("block.delete")
                ? tr("Unused block to remove (Undo restores it):")
            : operation == QStringLiteral("block.remove")
                ? tr("Block whose selected member will be detached:")
            : operation == QStringLiteral("block.rebase")
                ? tr("Block whose insertion base will change (existing geometry stays fixed):")
                : tr("Block to rename:"),
            names,
            0,
            false,
            &accepted);
        if (!accepted) {
            return false;
        }
        attributes.insert(QStringLiteral("block_name"), name);
        if (operation == QStringLiteral("block.rename")) {
            const QString replacement = QInputDialog::getText(this,
                                                              tr("Rename Geometry Block"),
                                                              tr("New unique name:"),
                                                              QLineEdit::Normal,
                                                              name,
                                                              &accepted);
            if (!accepted || replacement.trimmed().isEmpty()) {
                return false;
            }
            attributes.insert(QStringLiteral("new_name"), replacement.trimmed());
        }
    }
    if (operation == QStringLiteral("group.ungroup")) {
        QStringList names;
        const auto groups = QJsonArray::fromVariantList(property("aimoraDrawingGroups").toList());
        for (const auto& value : groups) {
            names.append(value.toObject().value(QStringLiteral("name")).toString());
        }
        if (names.isEmpty()) {
            QMessageBox::information(this, tr("Ungroup Objects"), tr("This view has no groups."));
            return false;
        }
        bool accepted = false;
        const QString name = QInputDialog::getItem(
            this, tr("Ungroup Objects"), tr("Group to remove:"), names, 0, false, &accepted);
        if (!accepted) {
            return false;
        }
        attributes.insert(QStringLiteral("group_name"), name);
    }
    if (operation == QStringLiteral("group.rename")) {
        QStringList names;
        const auto groups = QJsonArray::fromVariantList(property("aimoraDrawingGroups").toList());
        for (const auto& value : groups) {
            names.append(value.toObject().value(QStringLiteral("name")).toString());
        }
        if (names.isEmpty()) {
            QMessageBox::information(this, tr("Rename Group"), tr("This view has no groups."));
            return false;
        }
        bool accepted = false;
        const QString name = QInputDialog::getItem(
            this, tr("Rename Group"), tr("Group:"), names, 0, false, &accepted);
        if (!accepted) {
            return false;
        }
        const QString replacement = QInputDialog::getText(this,
                                                          tr("Rename Group"),
                                                          tr("New unique group name:"),
                                                          QLineEdit::Normal,
                                                          name,
                                                          &accepted);
        if (!accepted || replacement.trimmed().isEmpty()) {
            return false;
        }
        attributes.insert(QStringLiteral("group_name"), name);
        attributes.insert(QStringLiteral("new_name"), replacement.trimmed());
    }
    if (operation == QStringLiteral("group.create")) {
        bool accepted = false;
        const QString name = QInputDialog::getText(this,
                                                   tr("Group Drafting Objects"),
                                                   tr("Unique group name:"),
                                                   QLineEdit::Normal,
                                                   {},
                                                   &accepted);
        if (!accepted || name.trimmed().isEmpty()) {
            return false;
        }
        attributes.insert(QStringLiteral("group_name"), name.trimmed());
    }
    if (operation == QStringLiteral("selection_set.create")) {
        bool accepted = false;
        const QString name = QInputDialog::getText(this,
                                                   tr("Save Selection Set"),
                                                   tr("Unique selection-set name:"),
                                                   QLineEdit::Normal,
                                                   {},
                                                   &accepted);
        if (!accepted || name.trimmed().isEmpty()) {
            return false;
        }
        attributes.insert(QStringLiteral("selection_set_name"), name.trimmed());
    }
    if (operation == QStringLiteral("selection_set.delete")) {
        QStringList names;
        const auto sets =
            QJsonArray::fromVariantList(property("aimoraDrawingSelectionSets").toList());
        for (const auto& value : sets) {
            names.append(value.toObject().value(QStringLiteral("name")).toString());
        }
        if (names.isEmpty()) {
            QMessageBox::information(
                this, tr("Delete Selection Set"), tr("This view has no saved selection sets."));
            return false;
        }
        bool accepted = false;
        const QString name = QInputDialog::getItem(this,
                                                   tr("Delete Selection Set"),
                                                   tr("Selection set to remove:"),
                                                   names,
                                                   0,
                                                   false,
                                                   &accepted);
        if (!accepted) {
            return false;
        }
        attributes.insert(QStringLiteral("selection_set_name"), name);
    }
    if (operation == QStringLiteral("selection_set.rename")) {
        QStringList names;
        const auto sets =
            QJsonArray::fromVariantList(property("aimoraDrawingSelectionSets").toList());
        for (const auto& value : sets) {
            names.append(value.toObject().value(QStringLiteral("name")).toString());
        }
        if (names.isEmpty()) {
            QMessageBox::information(
                this, tr("Rename Selection Set"), tr("This view has no saved selection sets."));
            return false;
        }
        bool accepted = false;
        const QString name = QInputDialog::getItem(
            this, tr("Rename Selection Set"), tr("Selection set:"), names, 0, false, &accepted);
        if (!accepted) {
            return false;
        }
        const QString replacement = QInputDialog::getText(this,
                                                          tr("Rename Selection Set"),
                                                          tr("New unique selection-set name:"),
                                                          QLineEdit::Normal,
                                                          name,
                                                          &accepted);
        if (!accepted || replacement.trimmed().isEmpty()) {
            return false;
        }
        attributes.insert(QStringLiteral("selection_set_name"), name);
        attributes.insert(QStringLiteral("new_name"), replacement.trimmed());
    }
    if (operation == QStringLiteral("block.create") ||
        operation == QStringLiteral("block.insert") || operation == QStringLiteral("block.add")) {
        bool accepted = false;
        QString name;
        if (operation == QStringLiteral("block.create")) {
            name = QInputDialog::getText(this,
                                         tr("Create Geometry Block"),
                                         tr("Unique block name (geometry and unbound labels become "
                                            "reusable; electrical objects are not supported):"),
                                         QLineEdit::Normal,
                                         {},
                                         &accepted);
        } else {
            QStringList names;
            const auto blocks =
                QJsonArray::fromVariantList(property("aimoraDrawingBlocks").toList());
            for (const auto& value : blocks) {
                names.append(value.toObject().value(QStringLiteral("name")).toString());
            }
            if (names.isEmpty()) {
                QMessageBox::information(this,
                                         tr("Insert Geometry Block"),
                                         tr("Create a block in this document first."));
                return false;
            }
            name = QInputDialog::getItem(this,
                                         operation == QStringLiteral("block.add")
                                             ? tr("Add Selected Objects to Block")
                                             : tr("Insert Geometry Block"),
                                         operation == QStringLiteral("block.add")
                                             ? tr("Shared block to update (all instances change):")
                                             : tr("Block:"),
                                         names,
                                         0,
                                         false,
                                         &accepted);
        }
        if (!accepted || name.trimmed().isEmpty()) {
            return false;
        }
        attributes.insert(QStringLiteral("block_name"), name.trimmed());
    }
    if (operation == QStringLiteral("clipboard.paste")) {
        const QMimeData* mime = QApplication::clipboard()->mimeData();
        const QString format = QStringLiteral("application/vnd.aimora.drafting+json");
        if (mime == nullptr || !mime->hasFormat(format)) {
            QMessageBox::information(this,
                                     tr("Drawing Clipboard"),
                                     tr("Copy drafting objects in AIMORA before pasting."));
            return false;
        }
        const QByteArray bytes = mime->data(format);
        const QString text = QString::fromUtf8(bytes);
        if (bytes.isEmpty() || bytes.size() > 1'048'576 || text.toUtf8() != bytes) {
            QMessageBox::warning(this,
                                 tr("Drawing Clipboard"),
                                 tr("The clipboard is oversized or is not valid UTF-8."));
            return false;
        }
        attributes.insert(QStringLiteral("clipboard_json"), text);
    }
    if (operation == QStringLiteral("modify.appearance")) {
        if (semanticIds.isEmpty()) {
            return false;
        }
        if (attributes.isEmpty()) {
            const auto appearance = promptDrawingAppearance(this);
            if (!appearance.has_value()) {
                return false;
            }
            attributes = *appearance;
        }
    }
    if (operation.startsWith(QStringLiteral("draw.")) && !currentDrawingLayerId_.isEmpty()) {
        bool available = false;
        for (const auto& value : drawingLayers_) {
            const QJsonObject layer = value.toObject();
            if (layer.value(QStringLiteral("id")).toString() == currentDrawingLayerId_ &&
                layer.value(QStringLiteral("visible")).toBool()) {
                available = true;
                break;
            }
        }
        if (available) {
            attributes.insert(QStringLiteral("layer_id"), currentDrawingLayerId_);
        } else {
            currentDrawingLayerId_.clear();
        }
    }
    if (operation == QStringLiteral("layer.create") ||
        operation == QStringLiteral("layer.update") ||
        operation == QStringLiteral("layer.delete") ||
        operation == QStringLiteral("modify.layer")) {
        if (operation == QStringLiteral("modify.layer") && semanticIds.isEmpty()) {
            return false;
        }
        const auto layerEdit = promptDrawingLayerEdit(this, QStringView{operation}, drawingLayers_);
        if (!layerEdit.has_value()) {
            return false;
        }
        attributes = *layerEdit;
    }
    if (operation == QStringLiteral("modify.scale") &&
        !attributes.contains(QStringLiteral("factor")) &&
        !attributes.contains(QStringLiteral("factor_x")) &&
        !attributes.contains(QStringLiteral("factor_y"))) {
        bool accepted = false;
        const QString factor = QInputDialog::getText(
            this,
            tr("Scale Drafting Objects"),
            tr("Positive scale factor (text anchors and font sizes scale together):"),
            QLineEdit::Normal,
            QStringLiteral("1"),
            &accepted);
        if (!accepted || factor.trimmed().isEmpty()) {
            return false;
        }
        attributes.insert(QStringLiteral("factor"), factor.trimmed());
    }
    if (operation == QStringLiteral("draw.table") && !attributes.contains(QStringLiteral("rows"))) {
        bool accepted = false;
        const QString contents = QInputDialog::getMultiLineText(
            this,
            tr("Drafting Table"),
            tr("Enter one row per line and separate cells with tabs:"),
            {},
            &accepted);
        if (!accepted || contents.trimmed().isEmpty()) {
            return false;
        }
        QJsonArray rows;
        for (QString line : contents.split(QLatin1Char('\n'), Qt::KeepEmptyParts)) {
            if (line.endsWith(QLatin1Char('\r'))) {
                line.chop(1);
            }
            QJsonArray row;
            for (const QString& cell : line.split(QLatin1Char('\t'), Qt::KeepEmptyParts)) {
                row.append(cell);
            }
            rows.append(row);
        }
        QString cellWidth = QInputDialog::getText(this,
                                                  tr("Drafting Table"),
                                                  tr("Cell width in drawing units:"),
                                                  QLineEdit::Normal,
                                                  QStringLiteral("10"),
                                                  &accepted);
        if (!accepted || cellWidth.trimmed().isEmpty()) {
            return false;
        }
        QString cellHeight = QInputDialog::getText(this,
                                                   tr("Drafting Table"),
                                                   tr("Cell height in drawing units:"),
                                                   QLineEdit::Normal,
                                                   QStringLiteral("5"),
                                                   &accepted);
        if (!accepted || cellHeight.trimmed().isEmpty()) {
            return false;
        }
        attributes.insert(QStringLiteral("rows"), rows);
        attributes.insert(QStringLiteral("cell_width"), cellWidth.trimmed());
        attributes.insert(QStringLiteral("cell_height"), cellHeight.trimmed());
    }
    const bool associative = operation == QStringLiteral("cross_reference.update");
    if (associative && semanticIds.size() != 1) {
        return false;
    }
    if ((operation == QStringLiteral("draw.text") || operation == QStringLiteral("draw.leader") ||
         operation == QStringLiteral("modify.text") || associative) &&
        !attributes.contains(QStringLiteral("text"))) {
        const bool replacement = operation == QStringLiteral("modify.text");
        if (replacement && semanticIds.isEmpty()) {
            return false;
        }
        bool accepted = false;
        QString initialText;
        if (replacement && request.selectedItemIds.size() == 1) {
            const auto scene = drawingWorkspace_->sceneSurface()->scene();
            if (scene != nullptr) {
                for (const auto& label : scene->texts()) {
                    if (label.id == request.selectedItemIds.first()) {
                        initialText = label.text;
                        break;
                    }
                }
            }
        }
        QString text;
        if (operation == QStringLiteral("draw.text") || replacement) {
            const auto input = aimora::studio::shell::promptDraftingText(
                this, replacement ? tr("Edit Drafting Text") : tr("Text Annotation"), initialText);
            accepted = input.has_value();
            text = input.value_or(QString{});
        } else {
            text = QInputDialog::getText(
                this,
                replacement                                  ? tr("Edit Drafting Text")
                : associative                                ? tr("Associative Annotation")
                : operation == QStringLiteral("draw.leader") ? tr("Leader Annotation")
                                                             : tr("Text Annotation"),
                replacement   ? tr("Replacement text for all selected drafting labels:")
                : associative ? tr("Visible text for the selected semantic owner:")
                : operation == QStringLiteral("draw.leader") ? tr("Leader note:")
                                                             : tr("Text:"),
                QLineEdit::Normal,
                {},
                &accepted);
        }
        if (!accepted || text.trimmed().isEmpty()) {
            return false;
        }
        attributes.insert(QStringLiteral("text"), text);
    }
    if (operation == QStringLiteral("cross_reference.update") &&
        !attributes.contains(QStringLiteral("bound_field"))) {
        bool accepted = false;
        const QString field =
            QInputDialog::getText(this,
                                  tr("Associate Annotation"),
                                  tr("Semantic field to bind (for example, name):"),
                                  QLineEdit::Normal,
                                  QStringLiteral("name"),
                                  &accepted);
        if (!accepted || field.trimmed().isEmpty()) {
            return false;
        }
        attributes.insert(QStringLiteral("bound_field"), field.trimmed());
    }
    QJsonArray presentationItemIds;
    for (const quint64 itemId : request.selectedItemIds) {
        presentationItemIds.append(QString::number(itemId));
    }
    if (!presentationItemIds.isEmpty()) {
        attributes.insert(QStringLiteral("presentation_item_ids"), presentationItemIds);
    }
    // The Service derives persistent drawing IDs from this key. Command serials restart on open.
    const QJsonObject parameters{
        {QStringLiteral("project_id"), semanticProjectId_},
        {QStringLiteral("base_revision"), semanticRevision_},
        {QStringLiteral("transaction_id"),
         QStringLiteral("studio-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces))},
        {QStringLiteral("operation"), operation},
        {QStringLiteral("semantic_ids"), semanticIds},
        {QStringLiteral("points"), points},
        {QStringLiteral("attributes"), attributes},
    };
    const QString requestId =
        semanticEditClient_->sendRequest(protocol::generated::Method::SemanticCommit, parameters);
    if (requestId.isEmpty()) {
        return false;
    }
    pendingSemanticRequests_.insert(requestId);
    return true;
}

void StudioMainWindow::setInspectionIdentityResolver(InspectionIdentityResolver resolver) {
    inspectionIdentityResolver_ = std::move(resolver);
}

QAction* StudioMainWindow::commandAction(QStringView commandId) const {
    return actions_.value(commandId.toString(), nullptr);
}

StudioDockWidget* StudioMainWindow::panel(QStringView panelId) const {
    return panels_.value(panelId.toString(), nullptr);
}

QList<StudioDockWidget*> StudioMainWindow::panels() const {
    QList<StudioDockWidget*> result = panels_.values();
    std::sort(result.begin(),
              result.end(),
              [](const StudioDockWidget* first, const StudioDockWidget* second) {
                  return first->panelId() < second->panelId();
              });
    return result;
}

QStringList StudioMainWindow::menuTitles() const {
    QStringList titles;
    const QList<QAction*> menuActions = menuBar()->actions();
    titles.reserve(menuActions.size());
    for (const QAction* menuAction : menuActions) {
        titles.push_back(normalizedMenuTitle(menuAction->text()));
    }
    return titles;
}

WorkspaceRestoreStatus StudioMainWindow::restoreStatus() const noexcept {
    return restoreStatus_;
}

bool StudioMainWindow::shouldStartMaximized() const {
    return restoreStatus_ == WorkspaceRestoreStatus::Restored ? workspaceSettings_.wasMaximized()
                                                              : true;
}

void StudioMainWindow::saveWorkspace() {
    workspaceSettings_.save(*this);
    for (const StudioDockWidget* dock : panels()) {
        workspaceSettings_.savePanelPinned(dock->panelId(), dock->isPinned());
    }
}

void StudioMainWindow::resetWorkspace() {
    workspaceSettings_.clearLayout();
    applyDefaultWorkspace();
    restoreStatus_ = WorkspaceRestoreStatus::NoSavedState;
}

void StudioMainWindow::closeEvent(QCloseEvent* event) {
    if (!pendingProjectSave_.isEmpty() || !pendingSemanticRequests_.isEmpty()) {
        event->ignore();
        return;
    }
    if (isWindowModified()) {
        const auto* save = commandAction(QStringView{u"file.save"});
        const bool canSave = save != nullptr && save->isEnabled();
        const auto choice = QMessageBox::warning(
            this,
            tr("Unsaved Drawing"),
            tr("The drawing has unsaved changes."),
            (canSave ? QMessageBox::Save | QMessageBox::Discard : QMessageBox::Discard) |
                QMessageBox::Cancel,
            QMessageBox::Cancel);
        if (choice != QMessageBox::Discard) {
            event->ignore();
            if (choice == QMessageBox::Save) {
                closeAfterProjectSave_ = saveDrawingProject();
            }
            return;
        }
    }
    saveWorkspace();
    QMainWindow::closeEvent(event);
}

void StudioMainWindow::configureWindow() {
    setObjectName(QStringLiteral("aimora.main-window"));
    setWindowTitle(tr("%1 — Drawing Workspace").arg(core::ApplicationInfo::productName()));
    setMinimumSize(minimumWindowWidth, minimumWindowHeight);
    resize(defaultWindowWidth, defaultWindowHeight);
    setDockNestingEnabled(true);
    setDockOptions(QMainWindow::AllowNestedDocks | QMainWindow::AllowTabbedDocks |
                   QMainWindow::AnimatedDocks | QMainWindow::GroupedDragging);
    setCorner(Qt::TopLeftCorner, Qt::LeftDockWidgetArea);
    setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    setCorner(Qt::TopRightCorner, Qt::RightDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);

    drawingWorkspace_ = new DrawingWorkspace{this};
    setCentralWidget(drawingWorkspace_);
}

void StudioMainWindow::applyDefaultWorkspace() {
    for (StudioDockWidget* dock : panels()) {
        dock->setPinned(false);
        dock->setFloating(false);
        addDockWidget(defaultDockAreas_.value(dock->panelId()), dock);
        dock->hide();
    }
    resize(defaultWindowWidth, defaultWindowHeight);
}

void StudioMainWindow::restorePanelPins() {
    for (StudioDockWidget* dock : panels()) {
        dock->setPinned(workspaceSettings_.panelPinned(dock->panelId()));
    }
}

void StudioMainWindow::updateTheme() {
    drawingWorkspace_->setThemeTokens(themeController_.tokens());
    if (!activeDrawingScenePayload_.isEmpty()) {
        auto decoded = decodeDrawingScene(activeDrawingScenePayload_,
                                          themeController_.tokens().textPrimary,
                                          plotLineweightPreview_,
                                          themeController_.tokens().canvas);
        if (decoded.scene) {
            drawingWorkspace_->setPresentationScene(std::move(decoded.scene));
        }
    }
    update();
}

void StudioMainWindow::updateThemeActions() {
    const QString requested = themes::toString(themeController_.requestedMode());
    for (QAction* action : themeActionGroup_->actions()) {
        const QSignalBlocker blocker{action};
        action->setChecked(action->data().toString() == requested);
    }
}

void StudioMainWindow::showAboutDialog() {
    QMessageBox dialog{this};
    dialog.setWindowTitle(tr("About AIMORAStudio"));
    dialog.setIcon(QMessageBox::Information);
    dialog.setText(
        tr("<b>%1 %2</b>")
            .arg(core::ApplicationInfo::productName(), core::ApplicationInfo::version()));
    dialog.setInformativeText(
        tr("Native C++20 and Qt 6 drafting workspace connected to an out-of-process Julia "
           "engineering service. Project data, drawing edits, history, and persistence "
           "are owned by Julia. Capability availability depends on the connected project."));
    dialog.setStandardButtons(QMessageBox::Close);
    dialog.exec();
}

QMenu* StudioMainWindow::menu(QStringView menuId) const {
    return menus_.value(menuId.toString(), nullptr);
}

QAction* StudioMainWindow::registerAction(QString id,
                                          const QString& label,
                                          const QString& category,
                                          const QKeySequence& shortcut) {
    const commands::CommandDefinition definition{
        .id = id,
        .label = label,
        .category = category,
        .defaultShortcut = shortcut,
    };
    const commands::RegistrationResult result = commandRegistry_.registerCommand(definition);
    if (result != commands::RegistrationResult::Added) {
        qFatal("Invalid or duplicate AIMORAStudio command registration.");
    }

    QAction* action = new QAction{label, this};
    action->setObjectName(id);
    action->setShortcut(shortcut);
    action->setShortcutContext(Qt::WindowShortcut);
    action->setProperty("aimoraCommandCategory", category);
    addAction(action);
    actions_.insert(std::move(id), action);
    return action;
}

StudioDockWidget* StudioMainWindow::addPanel(QString panelId,
                                             const QString& title,
                                             Qt::DockWidgetArea defaultArea,
                                             QWidget* content) {
    StudioDockWidget* dock = new StudioDockWidget{panelId, title, content, this};
    defaultDockAreas_.insert(panelId, defaultArea);
    panels_.insert(std::move(panelId), dock);
    addDockWidget(defaultArea, dock);
    dock->hide();
    return dock;
}

QWidget* StudioMainWindow::createInformationPanel(const QString& title,
                                                  const QString& description) const {
    QWidget* panelContent = new QWidget;
    panelContent->setProperty("aimoraPanel", true);
    panelContent->setAccessibleName(title);

    auto* layout = new QVBoxLayout{panelContent};
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(10);

    auto* heading = new QLabel{title, panelContent};
    QFont headingFont = heading->font();
    headingFont.setBold(true);
    heading->setFont(headingFont);
    layout->addWidget(heading);

    auto* explanation = new QLabel{description, panelContent};
    explanation->setWordWrap(true);
    explanation->setTextInteractionFlags(Qt::TextSelectableByKeyboard);
    layout->addWidget(explanation);
    layout->addStretch(1);
    return panelContent;
}

namespace {

class DrawingCommandLineEdit final : public QLineEdit {
  public:
    explicit DrawingCommandLineEdit(QWidget* parent) : QLineEdit{parent} {}

  protected:
    void keyPressEvent(QKeyEvent* event) override {
        const auto modifiers = event->modifiers();
        if (event->key() == Qt::Key_Space && !modifiers.testFlag(Qt::ControlModifier) &&
            !modifiers.testFlag(Qt::AltModifier) && !modifiers.testFlag(Qt::MetaModifier)) {
            event->accept();
            if (!event->isAutoRepeat()) {
                Q_EMIT returnPressed();
            }
            return;
        }
        QLineEdit::keyPressEvent(event);
    }
};

} // namespace

QWidget* StudioMainWindow::createCommandPanel() {
    QWidget* panelContent = new QWidget;
    panelContent->setProperty("aimoraPanel", true);
    panelContent->setAccessibleName(tr("Command line"));

    auto* layout = new QVBoxLayout{panelContent};
    layout->setContentsMargins(12, 12, 12, 12);

    commandLine_ = new DrawingCommandLineEdit{panelContent};
    auto* commandHistory = new CommandLineHistory{*commandLine_};
    auto* historyAction = new QAction{tr("Command input history"), this};
    historyAction->setObjectName(QStringLiteral("aimora.command-history"));
    historyAction->setShortcut(QKeySequence{Qt::Key_F2});
    addAction(historyAction);
    connect(historyAction, &QAction::triggered, commandHistory, [commandHistory]() {
        commandHistory->toggleHistory();
    });
    commandLine_->setObjectName(QStringLiteral("aimora.command-line"));
    commandLine_->setPlaceholderText(
        tr("Command or coordinates: LINE, PL, MOVE, GRID, SNAP, ORTHO, POLAR"));
    commandLine_->setAccessibleDescription(
        tr("Enter a command alias, absolute coordinates, relative @x,y coordinates, "
           "or polar @distance<angle coordinates. Enter or Space submits input; "
           "empty input completes or repeats a command. Escape cancels."));
    commandLine_->setToolTip(
        tr("Enter / Space: submit, complete, or repeat\n"
           "Esc: cancel\n"
           "Coordinates: 100,50 | @100,50 | @100<45\n"
           "Active polyline: U undoes a vertex; C closes and submits\n"
           "Circle: enter center coordinates, then a positive radius to submit\n"
           "Scale: select geometry, SC, pivot coordinates, then a positive factor\n"
           "Ctrl+A on canvas: select drawing objects; in this field: select text\n"
           "Zoom: Z then E fits drawing extents; ZE also fits directly\n"
           "F3: object snap | F7: grid display | F9: grid snap | F8: ortho | F10: polar"));
    connect(commandLine_, &QLineEdit::returnPressed, this, [this]() {
        if (drawingWorkspace_->executeCommandText(commandLine_->text())) {
            commandLine_->clear();
            commandLine_->setProperty("aimoraInputRejected", false);
            for (const QString& actionId : {QStringLiteral("view.grid-snap"),
                                            QStringLiteral("view.grid-display"),
                                            QStringLiteral("view.object-snap"),
                                            QStringLiteral("view.ortho"),
                                            QStringLiteral("view.polar")}) {
                if (QAction* action = commandAction(QStringView{actionId}); action != nullptr) {
                    const QSignalBlocker blocker{action};
                    if (actionId.endsWith(QStringLiteral("grid-snap"))) {
                        action->setChecked(drawingWorkspace_->gridSnapEnabled());
                    } else if (actionId.endsWith(QStringLiteral("grid-display"))) {
                        action->setChecked(drawingWorkspace_->gridVisible());
                    } else if (actionId.endsWith(QStringLiteral("object-snap"))) {
                        action->setChecked(drawingWorkspace_->objectSnapEnabled());
                    } else if (actionId.endsWith(QStringLiteral("ortho"))) {
                        action->setChecked(drawingWorkspace_->orthoEnabled());
                    } else {
                        action->setChecked(drawingWorkspace_->polarEnabled());
                    }
                }
            }
        } else {
            commandLine_->setProperty("aimoraInputRejected", true);
            commandLine_->selectAll();
        }
    });
    layout->addWidget(commandLine_);
    return panelContent;
}

void StudioMainWindow::addUnavailableAction(QMenu& target, const QString& explanation) {
    QAction* unavailable = target.addAction(tr("No commands available in this release"));
    unavailable->setEnabled(false);
    unavailable->setStatusTip(explanation);
    unavailable->setToolTip(unavailable->statusTip());
}

} // namespace aimora::studio::shell
