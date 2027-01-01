// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include "aimora/studio/inspector/inspection_document.hpp"

#include <QIcon>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QWidget>
#include <functional>
#include <memory>

namespace aimora::studio::protocol {
class ServiceClient;
}

namespace aimora::studio::inspector {

class SchemaInspectorWidget final : public QWidget {
    Q_OBJECT

  public:
    explicit SchemaInspectorWidget(QWidget* parent = nullptr);
    ~SchemaInspectorWidget() override;

    void bindServiceClient(protocol::ServiceClient* client);
    void inspect(const InspectionIdentity& identity, const QString& designator = {});
    [[nodiscard]] bool setDocument(const QJsonObject& object);
    void clearInspection();
    void setTransformBlocker(const QString& reason);
    void refreshModelIcons();
    void setModelIconProvider(std::function<QIcon(const QJsonObject&)> provider);
    void showPlacementModels(const QJsonArray& models, const QString& query);
    void clearPlacementModels();
    [[nodiscard]] QWidget* createContactBar(QWidget* parent, bool onDrawing);
    void operateContact(bool close);
    [[nodiscard]] bool hasOutstandingWork() const noexcept;

    [[nodiscard]] const InspectionDocument* document() const noexcept;
    [[nodiscard]] bool hasLocalEdits() const noexcept;
    [[nodiscard]] QJsonObject pendingCommitRequest() const;
    [[nodiscard]] QString statusMessage() const;

  signals:
    void contactRequested(bool close);
    void contactAvailabilityChanged(const QString& owner, const QString& state, bool available);
    void calculationRequested(const QString& path);
    void equipmentTransformRequested(bool scale);
    void pendingModelChanged(const QString& projection, const QJsonObject& option);
    void placementModelChanged(const QJsonObject& model, const QJsonObject& inputs);
    void canonicalProjectEdited(const QString& projectId,
                                const QString& revision,
                                bool modified,
                                bool canUndo,
                                bool canRedo,
                                const QJsonObject& result);
    void affectedViewsChanged(const QStringList& modelPaths,
                              const QStringList& viewIds,
                              const QStringList& invalidatedResultIds);

  private:
    struct State;
    std::unique_ptr<State> state_;

    void renderDocument();
    void previewSelectedModel();
    void updateActions();
    void setStatus(const QString& message, bool error = false);
    void stageScalar(const QString& path);
    void stageTable(const QString& path);
    void submitCommit();
    void submitHistory(bool undo);
    void reloadAuthoritative();
    void handleResponse(const QString& requestId,
                        bool ok,
                        const QJsonObject& result,
                        const QString& errorCode,
                        const QString& errorMessage);
};

} // namespace aimora::studio::inspector
