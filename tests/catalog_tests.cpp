// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/catalog/catalog_library.hpp"

#include <QAbstractItemView>
#include <QAccessible>
#include <QCheckBox>
#include <QComboBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPushButton>
#include <QSet>
#include <QSignalSpy>
#include <QtTest>
#include <memory>

using namespace aimora::studio::catalog;

namespace {

constexpr auto catalogMimeType = "application/vnd.aimora.catalog-entry+json";
const QString breakerId =
    QStringLiteral("aimora://catalog/system/switching.circuit_breaker@1.0.0");

} // namespace

class CatalogTests final : public QObject {
    Q_OBJECT

  private slots:
    void parsesCompleteBundledCatalog();
    void searchesFiltersAndRequestsStableIds();
    void publishesStableDragPayload();
    void quickInsertSharesAvailabilityAndLeavesLibraryFiltersAlone();
    void explainsViewOnlySearchResults();
    void exactEquipmentAliasesPrecedeAvailablePartialMatches();
    void choosesBusbarContactsBeforePlacement();
    void rejectsDuplicateEntries();
    void searchesByNameBeforeDescriptionAndTracksAvailability();
};

void CatalogTests::parsesCompleteBundledCatalog() {
    QString error;
    const QJsonObject object = bundledCatalogDocument(&error);
    QVERIFY2(!object.isEmpty(), qPrintable(error));
    const auto document = CatalogDocument::fromJson(object, &error);
    QVERIFY2(document.has_value(), qPrintable(error));
    QCOMPARE(document->entries.size(), 16);
    QCOMPARE(document->collections.size(), 3);

    QSet<QString> categories;
    qsizetype assemblyCount = 0;
    for(const CatalogEntry& entry : document->entries) {
        categories.insert(entry.category);
        assemblyCount += entry.kind == QStringLiteral("assembly") ? 1 : 0;
        QVERIFY(!entry.parts.isEmpty());
    }
    QCOMPARE(categories.size(), 13);
    QCOMPARE(assemblyCount, 2);
}

void CatalogTests::searchesFiltersAndRequestsStableIds() {
    CatalogLibraryWidget widget;
    QCOMPARE(widget.entryCount(), 16);
    QVERIFY(widget.findChild<QLineEdit*>(QStringLiteral("aimora.catalog.search")));
    QVERIFY(widget.findChild<QComboBox*>(QStringLiteral("aimora.catalog.scope")));
    QVERIFY(widget.findChild<QComboBox*>(QStringLiteral("aimora.catalog.category")));

    widget.setSearchQuery(QStringLiteral("circuit breaker"));
    QVERIFY(widget.visibleEntryIds().contains(breakerId));
    widget.setCategoryFilter(QStringLiteral("switching"));
    QVERIFY(widget.visibleEntryIds().contains(breakerId));
    widget.setScopeFilter(QStringLiteral("project"));
    QVERIFY(widget.visibleEntryIds().isEmpty());
    widget.setScopeFilter(QStringLiteral("system"));
    QVERIFY(widget.visibleEntryIds().contains(breakerId));

    QVERIFY(widget.selectEntry(breakerId));
    QCOMPARE(widget.selectedEntryId(), breakerId);
    QSignalSpy placementSpy{&widget, &CatalogLibraryWidget::placementRequested};
    auto* place = widget.findChild<QPushButton*>(QStringLiteral("aimora.catalog.place"));
    QVERIFY(place != nullptr);
    place->click();
    QCOMPARE(placementSpy.count(), 1);
    QCOMPARE(placementSpy.first().at(0).toString(), breakerId);
    QVERIFY(!placementSpy.first().at(1).toBool());
}

void CatalogTests::publishesStableDragPayload() {
    CatalogLibraryWidget widget;
    widget.setSearchQuery(QStringLiteral("circuit breaker"));
    auto* list =
        widget.findChild<QAbstractItemView*>(QStringLiteral("aimora.catalog.entries"));
    QVERIFY(list != nullptr);
    QVERIFY(list->model()->rowCount() > 0);
    const QModelIndex index = list->model()->index(0, 0);
    std::unique_ptr<QMimeData> mime{list->model()->mimeData({index})};
    QVERIFY(mime->hasFormat(QString::fromLatin1(catalogMimeType)));
    const QJsonDocument payload = QJsonDocument::fromJson(
        mime->data(QString::fromLatin1(catalogMimeType))
    );
    QCOMPARE(
        payload.object().value(QStringLiteral("catalog_id")).toString(),
        breakerId
    );
    QCOMPARE(
        payload.object().value(QStringLiteral("kind")).toString(),
        QStringLiteral("equipment")
    );
}

void CatalogTests::searchesByNameBeforeDescriptionAndTracksAvailability() {
    CatalogLibraryWidget widget;
    const auto source = QStringLiteral("aimora://catalog/system/power.source@1.0.0");
    const auto cable = QStringLiteral("aimora://catalog/system/network.cable@1.0.0");
    const QJsonObject available{{QStringLiteral("available"), true}};
    widget.setPlacementContext({{cable, available}});
    widget.setSearchQuery(QStringLiteral("Power source"));
    QVERIFY(widget.visibleEntryIds().contains(cable));
    QCOMPARE(widget.visibleEntryIds().value(0), source);
    QVERIFY(widget.selectEntry(source));
    auto* place = widget.findChild<QPushButton*>(QStringLiteral("aimora.catalog.place"));
    QVERIFY(place && !place->isEnabled());
    auto* check = widget.findChild<QCheckBox*>();
    QVERIFY(check);
    check->setChecked(true);
    QCOMPARE(widget.visibleEntryIds(), QStringList{cable});
    widget.setPlacementContext({{source, available}});
    QCOMPARE(widget.visibleEntryIds(), QStringList{source});
    widget.setPlacementContext({});
    QVERIFY(!check->isChecked());
    QVERIFY(!check->isEnabled());
}

void CatalogTests::explainsViewOnlySearchResults() {
    CatalogLibraryWidget widget;
    widget.setSearchQuery(QStringLiteral("Transformer"));
    const auto matches = widget.visibleEntryIds();
    QVERIFY(!matches.isEmpty());
    const auto reason = QStringLiteral("Placement unavailable for this model.");
    QJsonObject context;
    for (const auto& id : matches) {
        context.insert(
            id,
            QJsonObject{{QStringLiteral("available"), false}, {QStringLiteral("reason"), reason}});
    }
    widget.setPlacementContext(context);
    widget.resize(280, 620);
    widget.show();
    QCoreApplication::processEvents();
    auto* status = widget.findChild<QLabel*>(QStringLiteral("aimora.catalog.status"));
    auto* entries = widget.findChild<QAbstractItemView*>(QStringLiteral("aimora.catalog.entries"));
    QVERIFY(status && entries);
    QVERIFY(status->geometry().bottom() < entries->geometry().top());
    QVERIFY(widget.statusMessage().contains(reason));
    auto* accessible = QAccessible::queryAccessibleInterface(status);
    QVERIFY(accessible);
    QCOMPARE(accessible->text(QAccessible::Name), widget.statusMessage());
    QVERIFY(widget.statusMessage().contains(QStringLiteral("Select a result")));
    context.insert(matches.first(), QJsonObject{{QStringLiteral("available"), true}});
    widget.setPlacementContext(context);
    QVERIFY(!widget.statusMessage().contains(QStringLiteral("View only")));
    widget.setSearchQuery(QStringLiteral("nonexistent match"));
    QVERIFY(!widget.statusMessage().contains(reason));
}

void CatalogTests::exactEquipmentAliasesPrecedeAvailablePartialMatches() {
    CatalogLibraryWidget widget;
    const auto id = [](const QString& name) {
        return QStringLiteral("aimora://catalog/system/") + name + QStringLiteral("@1.0.0");
    };
    const auto ct = id(QStringLiteral("measurement.current_transformer"));
    const auto vt = id(QStringLiteral("measurement.voltage_transformer"));
    const auto feeder = id(QStringLiteral("assembly.feeder_bay"));
    const auto cable = id(QStringLiteral("network.cable"));
    const auto motor = id(QStringLiteral("machine.induction_motor"));
    const auto reason = QStringLiteral("View only. Choose an available item.");
    const QJsonObject blocked{{QStringLiteral("available"), false},
                              {QStringLiteral("reason"), reason}};
    const QJsonObject available{{QStringLiteral("available"), true}};
    const QJsonObject variant{{QStringLiteral("aliases"),
                               QJsonArray{QStringLiteral("cb"), QStringLiteral("open breaker")}}};
    auto breaker = available;
    breaker.insert(QStringLiteral("models"), QJsonArray{variant});
    widget.setPlacementContext({{ct, blocked},
                                {vt, blocked},
                                {feeder, blocked},
                                {breakerId, breaker},
                                {motor, available},
                                {cable, available}});
    widget.show();
    QSignalSpy immediate{&widget, &CatalogLibraryWidget::quickPlacementRequested};
    QSignalSpy staged{&widget, &CatalogLibraryWidget::placementRequested};
    widget.showQuickInsert(widget.mapToGlobal(QPoint(12, 12)));
    auto* popup = QApplication::activePopupWidget();
    QVERIFY(popup);
    auto* search = popup->findChild<QLineEdit*>();
    auto* list =
        popup->findChild<QAbstractItemView*>(QStringLiteral("aimora.catalog.quick.results"));
    auto* hint = popup->findChild<QLabel*>(QStringLiteral("aimora.catalog.quick.hint"));
    QVERIFY(search && list && hint);
    const auto check = [&](const QString& term, const QString& expected, const QString& label) {
        widget.setSearchQuery(term);
        QCOMPARE(widget.visibleEntryIds().value(0), expected);
        QCOMPARE(widget.selectedEntryId(), expected);
        search->setText(term);
        QVERIFY(list->currentIndex().data().toString().startsWith(label));
        QCOMPARE(hint->text(), reason);
        QTest::keyClick(search, Qt::Key_Return);
        QCOMPARE(immediate.count(), 0);
        QCOMPARE(staged.count(), 0);
        QVERIFY(popup->isVisible());
    };
    check(QStringLiteral("CT"), ct, QStringLiteral("Current transformer"));
    check(QStringLiteral("vT"), vt, QStringLiteral("Voltage transformer"));
    check(QStringLiteral(" PT "), vt, QStringLiteral("Voltage transformer"));
    check(QStringLiteral("feeder"), feeder, QStringLiteral("Feeder bay"));
    widget.setSearchQuery(QStringLiteral("OPEN breaker"));
    QCOMPARE(widget.selectedEntryId(), breakerId);
    search->setText(QStringLiteral("CB"));
    QTest::keyClick(search, Qt::Key_Return);
    QCOMPARE(immediate.count(), 1);
    QCOMPARE(immediate.first().first().toString(), breakerId);
}

void CatalogTests::choosesBusbarContactsBeforePlacement() {
    CatalogLibraryWidget widget;
    const auto bus = QStringLiteral("aimora://catalog/system/power.busbar@1.0.0");
    const auto option = [](QString name, QString alias, int count) {
        QJsonArray roles, points;
        for (int i = 0; i < count; ++i) {
            roles.append(QString::number(i));
            points.append(QJsonArray{i * 4 - 8, 0});
        }
        const QJsonObject line{
            {QStringLiteral("kind"), QStringLiteral("line")},
            {QStringLiteral("points"), QJsonArray{QJsonArray{-8, 0}, QJsonArray{8, 0}}}};
        return QJsonObject{{QStringLiteral("label"), name},
                           {QStringLiteral("aliases"), QJsonArray{alias}},
                           {QStringLiteral("terminals"), roles},
                           {QStringLiteral("terminal_points"), points},
                           {QStringLiteral("bounds"), QJsonArray{-10, 10, -10, 10}},
                           {QStringLiteral("geometry"), QJsonArray{line}}};
    };
    auto single = option(QStringLiteral("Single bus terminal"), QStringLiteral("bus terminal"), 1);
    const auto span = option(QStringLiteral("Five-tap busbar"), QStringLiteral("busbar span"), 5);
    single.insert(QStringLiteral("available"), true);
    single.insert(QStringLiteral("models"), QJsonArray{single, span});
    widget.setPlacementContext({{bus, single}});
    widget.show();
    QSignalSpy immediate{&widget, &CatalogLibraryWidget::quickPlacementRequested};
    QSignalSpy previews{&widget, &CatalogLibraryWidget::quickPreviewChanged};
    widget.showQuickInsert(widget.mapToGlobal(QPoint(12, 12)), QStringLiteral("busbar"));
    auto* popup = QApplication::activePopupWidget();
    QVERIFY(popup);
    auto* search = popup->findChild<QLineEdit*>();
    auto* choice = popup->findChild<QComboBox*>(QStringLiteral("aimora.catalog.quick.model"));
    QVERIFY(search && choice && choice->isVisible());
    QCOMPARE(choice->count(), 2);
    QVERIFY(choice->currentText().contains(QStringLiteral("1 terminal")));
    QVERIFY(choice->itemText(1).contains(QStringLiteral("5 terminals")));
    QVERIFY(choice->itemIcon(0).pixmap(42, 30).toImage() !=
            choice->itemIcon(1).pixmap(42, 30).toImage());
    search->setText(QStringLiteral("busbar span"));
    QCOMPARE(choice->currentIndex(), 1);
    search->setText(QStringLiteral("busbar"));
    QCOMPARE(choice->currentIndex(), 0);
    choice->setFocus();
    QTest::keyClick(choice, Qt::Key_Down);
    QCOMPARE(choice->currentIndex(), 1);
    auto* results =
        popup->findChild<QAbstractItemView*>(QStringLiteral("aimora.catalog.quick.results"));
    QVERIFY(results && !previews.isEmpty());
    const auto graphic = choice->itemIcon(1).pixmap(42, 30).toImage();
    QCOMPARE(
        results->currentIndex().data(Qt::DecorationRole).value<QIcon>().pixmap(42, 30).toImage(),
        graphic);
    QCOMPARE(previews.last().first().value<QIcon>().pixmap(42, 30).toImage(), graphic);
    QTest::keyClick(search, Qt::Key_Return);
    QCOMPARE(immediate.count(), 1);
    QCOMPARE(immediate.first().at(2).toJsonObject(), span);
}

void CatalogTests::rejectsDuplicateEntries() {
    QJsonObject object = bundledCatalogDocument();
    QJsonArray entries = object.value(QStringLiteral("entries")).toArray();
    entries.push_back(entries.first());
    object.insert(QStringLiteral("entries"), entries);
    QString error;
    QVERIFY(!CatalogDocument::fromJson(object, &error).has_value());
    QVERIFY(error.contains(QStringLiteral("duplicated")));
}

void CatalogTests::quickInsertSharesAvailabilityAndLeavesLibraryFiltersAlone() {
    QJsonObject placement{
        {QStringLiteral("bounds"), QJsonArray{-10, 10, -10, 10}},
        {QStringLiteral("terminals"),
         QJsonArray{QStringLiteral("secondary"), QStringLiteral("primary")}},
        {QStringLiteral("snap_role"), QStringLiteral("primary")},
        {QStringLiteral("terminal_points"), QJsonArray{QJsonArray{10, 0}, QJsonArray{-10, 0}}}};
    QCOMPARE(previewPinOffset(placement), QPointF(-12, 0));
    placement.insert(QStringLiteral("snap_role"), QStringLiteral("absent"));
    QCOMPARE(previewPinOffset(placement), QPointF{});
    CatalogLibraryWidget widget;
    widget.setSearchQuery(QStringLiteral("Busbar"));
    const auto before = widget.visibleEntryIds();
    widget.setPlacementContext({{breakerId, QJsonObject{{QStringLiteral("available"), true}}}});
    widget.show();
    QSignalSpy spy{&widget, &CatalogLibraryWidget::quickPlacementRequested};
    QSignalSpy staged{&widget, &CatalogLibraryWidget::placementRequested};
    QSignalSpy commands{&widget, &CatalogLibraryWidget::canvasCommandRequested};
    widget.showQuickInsert(widget.mapToGlobal(QPoint(12, 12)));
    auto* popup = QApplication::activePopupWidget();
    QVERIFY(popup);
    auto* field = popup->findChild<QLineEdit*>();
    auto* list = popup->findChild<QAbstractItemView*>();
    QVERIFY(field && list);
    QTest::keyClick(field, Qt::Key_Down);
    QCOMPARE(list->currentIndex().row(), 1);
    QTest::keyClick(field, Qt::Key_Up);
    QCOMPARE(list->currentIndex().row(), 0);
    field->setText(QStringLiteral("Busbar"));
    QTest::keyClick(field, Qt::Key_Return);
    QCOMPARE(spy.count(), 0);
    field->setText(QStringLiteral("breaker"));
    QTest::keyClick(field, Qt::Key_Return);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.first().first().toString(), breakerId);
    QCOMPARE(widget.visibleEntryIds(), before);
    widget.showQuickInsert(widget.mapToGlobal(QPoint(20, 20)));
    popup = QApplication::activePopupWidget();
    QVERIFY(popup);
    QTest::keyClick(popup->findChild<QLineEdit*>(), Qt::Key_Escape);
    QTRY_VERIFY(!QApplication::activePopupWidget());
    QVERIFY(!widget.previewDroppedModel(breakerId));
    QCOMPARE(spy.count(), 1);
    const auto transformer =
        QStringLiteral("aimora://catalog/system/transformer.two_winding@1.0.0");
    const QJsonObject model{{QStringLiteral("id"), QStringLiteral("transformer.three_winding")}};
    widget.setPlacementContext({{transformer,
                                 QJsonObject{{QStringLiteral("available"), true},
                                             {QStringLiteral("models"), QJsonArray{model}}}}});
    widget.setSearchQuery(QStringLiteral("3w"));
    QVERIFY(widget.previewDroppedModel(transformer));
    QCOMPARE(widget.placementQuery(), QStringLiteral("3w"));
    QCOMPARE(staged.count(), 1);
    QCOMPARE(staged.last().first().toString(), transformer);
    widget.showQuickInsert(widget.mapToGlobal(QPoint(20, 20)), QStringLiteral("tra"));
    popup = QApplication::activePopupWidget();
    QVERIFY(popup);
    field = popup->findChild<QLineEdit*>();
    list = popup->findChild<QAbstractItemView*>();
    QVERIFY(field && list);
    QCOMPARE(field->text(), QStringLiteral("tra"));
    QKeyEvent repeated(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QString{}, true);
    QApplication::sendEvent(field, &repeated);
    QCOMPARE(spy.count(), 1);
    QTest::mouseClick(list->viewport(),
                      Qt::LeftButton,
                      Qt::NoModifier,
                      list->visualRect(list->currentIndex()).center());
    QCOMPARE(spy.count(), 2);
    QCOMPARE(spy.last().first().toString(), transformer);
    QVERIFY(!QApplication::activePopupWidget());
    widget.showQuickInsert(
        widget.mapToGlobal(QPoint(20, 20)), QStringLiteral("l"), {QStringLiteral("l")});
    popup = QApplication::activePopupWidget();
    QVERIFY(popup);
    QTest::keyClick(popup->findChild<QLineEdit*>(), Qt::Key_Return);
    QCOMPARE(commands.count(), 1);
    QCOMPARE(spy.count(), 2);
}

QTEST_MAIN(CatalogTests)
#include "catalog_tests.moc"
