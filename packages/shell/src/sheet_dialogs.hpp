// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <QJsonObject>
#include <functional>
#include <optional>

class QWidget;

namespace aimora::studio::shell {
[[nodiscard]] std::optional<QJsonObject> editSheetIndex(QWidget* parent, const QJsonObject& paper);
void previewSheet(QWidget* parent,
                  const QJsonObject& payload,
                  const QString& revision,
                  const QString& view,
                  const std::function<bool()>& current);
} // namespace aimora::studio::shell
