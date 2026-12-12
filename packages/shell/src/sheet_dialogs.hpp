// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <QJsonObject>
#include <optional>

class QWidget;

namespace aimora::studio::shell {
[[nodiscard]] std::optional<QJsonObject> editSheetIndex(QWidget* parent, const QJsonObject& paper);
void previewSheet(QWidget* parent, const QJsonObject& payload);
} // namespace aimora::studio::shell
