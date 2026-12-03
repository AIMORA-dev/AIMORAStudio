// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/shell/studio_shell.hpp"

#include <QLineF>
#include <QMenu>
#include <limits>

namespace aimora::studio::shell {

bool DrawingWorkspace::requestPathVertexRemoval(canvas::SceneItemId itemId, int vertexIndex) {
    if (submittedCommand_.has_value() || objectDragActive_ || radialGripDrag_.has_value() ||
        semanticMemberIds_.contains(itemId)) {
        return false;
    }
    const auto scene = sceneSurface_->scene();
    if (!scene) {
        return false;
    }
    QVector<QPointF> points;
    for (qsizetype index = 0; index < scene->segments().size(); ++index) {
        if (scene->segments().ids[index] != itemId) {
            continue;
        }
        if (scene->segments().exactLinear[index] == 0 || points.size() >= 100'000) {
            return false;
        }
        const auto start = scene->segments().starts[index];
        if (points.isEmpty()) {
            points.append(start);
        } else if (points.last() != start) {
            return false;
        }
        points.append(scene->segments().ends[index]);
    }
    if (vertexIndex <= 1 || vertexIndex >= points.size() ||
        (points.first() == points.last() && points.size() <= 4)) {
        return false;
    }
    const qsizetype position = vertexIndex - 1;
    if (points[position - 1] == points[position + 1]) {
        return false;
    }
    commands::CanonicalEditRequest request;
    request.commandId = QStringLiteral("modify.move");
    request.selectedItemIds = {itemId};
    const QString ownerId = semanticItemIds_.value(itemId);
    if (!ownerId.isEmpty()) {
        request.semanticIds = {ownerId};
    }
    request.points = {points[position], points[position]};
    request.attributes.insert(QStringLiteral("path_vertex_remove_index"),
                              QString::number(vertexIndex));
    commandSession_.cancel();
    commandSemanticIds_.clear();
    return dispatchCanonicalEdit(request);
}

bool DrawingWorkspace::showPathVertexMenu(const QPoint& pixelPoint) {
    const auto scene = sceneSurface_->scene();
    if (!scene || submittedCommand_.has_value() || objectDragActive_) {
        return false;
    }
    const QSizeF extent{interactionSurface_->size()};
    const auto scenePoint = precisionViewport_.scenePoint(pixelPoint, extent);
    const auto nearby =
        precisionViewport_.scenePoint(QPointF{pixelPoint} + QPointF{8.0, 0.0}, extent);
    const qreal tolerance = QLineF{scenePoint, nearby}.length();
    const auto hits = sceneSurface_->hitTest(pixelPoint, snapSettings_.tolerancePixels);
    if (!hits.isEmpty() && !selection_.contains(hits.front())) {
        selection_.applyHit(hits, commands::SelectionOperation::Replace);
        if (inspectionSelectionHandler_) {
            inspectionSelectionHandler_(selection_.selectedIds(), false);
        }
    }
    canvas::SceneItemId bestId = std::numeric_limits<canvas::SceneItemId>::max();
    qreal bestDistance = tolerance;
    int bestVertex = 0;
    qsizetype segmentOrdinal = 0;
    qsizetype pathFirstIndex = 0;
    qsizetype pathEndIndex = 0;
    for (qsizetype index = 0; index + 1 < scene->segments().size(); ++index) {
        const auto id = scene->segments().ids[index];
        if (index == 0 || scene->segments().ids[index - 1] != id) {
            pathFirstIndex = index;
            pathEndIndex = index + 1;
            while (pathEndIndex < scene->segments().size() &&
                   scene->segments().ids[pathEndIndex] == id) {
                ++pathEndIndex;
            }
        }
        segmentOrdinal =
            index > 0 && scene->segments().ids[index - 1] == id ? segmentOrdinal + 1 : 1;
        if (!selection_.contains(id) || scene->segments().ids[index + 1] != id ||
            scene->segments().exactLinear[index] == 0 ||
            scene->segments().exactLinear[index + 1] == 0 || semanticMemberIds_.contains(id) ||
            scene->segments().ends[index] != scene->segments().starts[index + 1] ||
            QLineF{scenePoint, scene->segments().ends[index]}.length() > tolerance) {
            continue;
        }
        if (scene->segments().starts[index] == scene->segments().ends[index + 1] ||
            (pathEndIndex - pathFirstIndex <= 3 && scene->segments().starts[pathFirstIndex] ==
                                                       scene->segments().ends[pathEndIndex - 1])) {
            continue;
        }
        const qreal distance = QLineF{scenePoint, scene->segments().ends[index]}.length();
        if (distance < bestDistance || (distance == bestDistance && id < bestId)) {
            bestId = id;
            bestDistance = distance;
            bestVertex = static_cast<int>(segmentOrdinal + 1);
        }
    }
    if (bestVertex == 0 && selection_.size() == 0) {
        return false;
    }
    QVector<QPointF> pathPoints;
    int insertionSegment = 0;
    QPointF insertionPoint;
    if (selection_.size() == 1) {
        const auto selected = selection_.selectedIds().front();
        if (!semanticMemberIds_.contains(selected)) {
            qreal nearestDistance = tolerance;
            for (qsizetype index = 0; index < scene->segments().size(); ++index) {
                if (scene->segments().ids[index] != selected) {
                    continue;
                }
                const QPointF start = scene->segments().starts[index];
                const QPointF end = scene->segments().ends[index];
                if (scene->segments().exactLinear[index] == 0 ||
                    (!pathPoints.isEmpty() && pathPoints.last() != start)) {
                    pathPoints.clear();
                    insertionSegment = 0;
                    break;
                }
                if (pathPoints.isEmpty()) {
                    pathPoints.append(start);
                }
                pathPoints.append(end);
                const QPointF delta = end - start;
                const qreal squaredLength = QPointF::dotProduct(delta, delta);
                if (squaredLength <= 0.0) {
                    continue;
                }
                const qreal parameter =
                    QPointF::dotProduct(scenePoint - start, delta) / squaredLength;
                if (parameter <= 0.0 || parameter >= 1.0) {
                    continue;
                }
                const QPointF projected = start + delta * parameter;
                const qreal distance = QLineF{scenePoint, projected}.length();
                if (distance < nearestDistance) {
                    nearestDistance = distance;
                    insertionSegment = static_cast<int>(pathPoints.size() - 1);
                    insertionPoint = projected;
                }
            }
        }
    }
    QMenu menu{this};
    QAction* remove = nullptr;
    if (bestVertex != 0) {
        remove = menu.addAction(tr("Remove Route Vertex"));
        remove->setEnabled(static_cast<bool>(canonicalEditHandler_));
        menu.setActiveAction(remove);
        menu.addSeparator();
    }
    menu.addSection(selection_.size() > 1 ? tr("Selection (%1 objects)").arg(selection_.size())
                                          : tr("Selected Object"));
    const auto addCommand = [this, &menu](const QString& label, const QString& command) {
        auto* action = menu.addAction(label);
        action->setEnabled(static_cast<bool>(canonicalEditHandler_));
        connect(action, &QAction::triggered, this, [this, command] {
            if (commandInputHandler_) {
                commandInputHandler_(command);
            } else {
                static_cast<void>(executeCommandText(command));
            }
        });
        return action;
    };
    addCommand(tr("Move Selection"), QStringLiteral("modify.move"));
    addCommand(tr("Copy Selection"), QStringLiteral("modify.copy"));
    addCommand(tr("Rotate Selection"), QStringLiteral("modify.rotate"));
    addCommand(tr("Scale Selection"), QStringLiteral("modify.scale"));
    addCommand(tr("Erase Drawing Selection"), QStringLiteral("modify.erase"));
    if (pathPoints.size() >= 2) {
        addCommand(tr("Reverse Path"), QStringLiteral("modify.reverse_path"));
        if (insertionSegment != 0) {
            auto* insert = menu.addAction(tr("Insert Route Vertex"));
            insert->setEnabled(static_cast<bool>(canonicalEditHandler_));
            connect(insert,
                    &QAction::triggered,
                    this,
                    [this, pathPoints, insertionSegment, insertionPoint] {
                        if (commandSession_.begin(QStringView{u"modify.move"}) !=
                            commands::CommandStartResult::Started) {
                            return;
                        }
                        if (!commandSession_.selectPathInsertion(insertionSegment, pathPoints) ||
                            !commandSession_.acceptPoint(insertionPoint)) {
                            commandSession_.cancel();
                            return;
                        }
                        commandSemanticIds_.clear();
                        interactionSurface_->update();
                    });
        }
    }
    if (selection_.size() > 1) {
        auto* group = addCommand(tr("Group Selected Objects"), QStringLiteral("group.create"));
        group->setEnabled(static_cast<bool>(canonicalEditHandler_) &&
                          static_cast<bool>(commandInputHandler_));
    }
    auto* inspect = menu.addAction(tr("Properties"));
    inspect->setEnabled(static_cast<bool>(inspectionSelectionHandler_));
    connect(inspect, &QAction::triggered, this, [this] {
        inspectionSelectionHandler_(selection_.selectedIds(), true);
    });
    auto* zoom = menu.addAction(tr("Zoom to Selection"));
    connect(zoom, &QAction::triggered, this, [this] { static_cast<void>(zoomToSelection()); });
    if (menu.exec(interactionSurface_->mapToGlobal(pixelPoint)) == remove && remove != nullptr) {
        static_cast<void>(requestPathVertexRemoval(bestId, bestVertex));
    }
    return true;
}

} // namespace aimora::studio::shell
