// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include "aimora/studio/canvas/retained_scene.hpp"
#include "aimora/studio/commands/drawing_interaction.hpp"

#include <QHash>
#include <QJsonObject>
#include <QSet>
#include <QStringList>

namespace aimora::studio::shell {

enum class PlotInk { Color, Grayscale, Monochrome };
struct DrawingSceneDecodeResult final {
    std::shared_ptr<const canvas::RetainedScene> scene;
    QHash<quint64, QString> ownerIds;
    QHash<quint64, QString> memberIds;
    QHash<quint64, QString> routeNodes;
    QSet<quint64> editableTextIds;
    QVector<commands::SnapCandidate> electricalPorts;
    QStringList unsupportedOwnerIds;
    QString error;
    bool possibleTitleOverlap{false};
    QString indexWarning;
    QString crossedLabel;
};

[[nodiscard]] DrawingSceneDecodeResult decodeDrawingScene(const QJsonObject& payload,
                                                          const QColor& foreground,
                                                          bool plotLineweightPreview = false,
                                                          const QColor& background = {},
                                                          PlotInk ink = PlotInk::Color,
                                                          const QString& plotFont = {});

} // namespace aimora::studio::shell
