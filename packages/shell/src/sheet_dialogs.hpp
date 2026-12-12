// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <QJsonObject>
#include <functional>
#include <optional>

class QWidget;

namespace aimora::studio::protocol {
class ServiceClient;
}
namespace aimora::studio::shell {
void exportSheetSet(QWidget* parent,
                    protocol::ServiceClient& client,
                    const QString& project,
                    const QString& revision,
                    const QJsonArray& sheets,
                    const std::function<bool()>& current);
[[nodiscard]] std::optional<QJsonObject> editSheetIndex(QWidget* parent, const QJsonObject& paper);
void previewSheet(QWidget* parent,
                  const QJsonObject& payload,
                  const QString& revision,
                  const QString& view,
                  const std::function<bool()>& current);
} // namespace aimora::studio::shell
