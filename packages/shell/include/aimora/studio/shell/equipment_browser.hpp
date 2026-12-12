// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QSignalBlocker>
#include <QTreeWidget>

namespace aimora::studio::shell {

inline void populateEquipmentBrowser(QTreeWidget& tree, const QJsonArray& rows) {
    const QSignalBlocker blocker{&tree};
    tree.clear();
    tree.setRootIsDecorated(false);
    tree.setHeaderLabel(QCoreApplication::translate("EquipmentBrowser", "Equipment"));
    for (const QJsonValue value : rows) {
        const auto row = value.toObject();
        const auto owner = row.value(QStringLiteral("owner_id")).toString();
        const auto model = row.value(QStringLiteral("model")).toString();
        auto name = row.value(QStringLiteral("name")).toString();
        if (owner.isEmpty() || name.isEmpty() || model.isEmpty()) {
            continue;
        }
        // Older projects return the canonical ID when no designator was assigned.
        if (name == owner) {
            if (model == QStringLiteral("asset.step_voltage_source")) {
                name = QCoreApplication::translate("EquipmentBrowser", "Step voltage source");
            } else if (model == QStringLiteral("asset.series_rl_branch")) {
                name = QCoreApplication::translate("EquipmentBrowser", "Series R–L branch");
            } else if (model == QStringLiteral("asset.shunt_capacitor")) {
                name = QCoreApplication::translate("EquipmentBrowser", "Shunt capacitor");
            }
        }
        auto* item = new QTreeWidgetItem{&tree, {name}};
        item->setData(0, Qt::UserRole, owner);
        const auto details = model + QLatin1Char('\n') + owner;
        item->setToolTip(0, details.toHtmlEscaped());
        item->setData(0, Qt::AccessibleDescriptionRole, details);
    }
}

} // namespace aimora::studio::shell
