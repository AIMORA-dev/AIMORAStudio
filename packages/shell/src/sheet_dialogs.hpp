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
void plotModel(QWidget* parent,
               protocol::ServiceClient& client,
               const QString& project,
               const QString& revision,
               const QString& view,
               const std::function<bool()>& current);
void exportDxf(QWidget* parent,
               protocol::ServiceClient& client,
               const QString& project,
               const QString& revision,
               const QString& view,
               const std::function<bool()>& current);
void previewSheet(
    QWidget*, const QJsonObject&, const QString&, const QString&, const std::function<bool()>&);
void plotSheets(QWidget* parent,
                protocol::ServiceClient& client,
                const QString& project,
                const QString& revision,
                const QJsonArray& sheets,
                const QString& previewView,
                const std::function<bool()>& current);
[[nodiscard]] std::optional<QJsonObject> editSheetIndex(QWidget* parent, const QJsonObject& paper);
} // namespace aimora::studio::shell
