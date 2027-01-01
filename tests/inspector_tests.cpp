// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/inspector/inspection_document.hpp"
#include "aimora/studio/inspector/schema_inspector_widget.hpp"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QGroupBox>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QTableView>
#include <QtTest>

using namespace aimora::studio::inspector;

namespace {

[[nodiscard]] QJsonObject
field(const QString& path, const QString& label, const QString& kind, const QString& unit = {}) {
    QJsonObject result{
        {QStringLiteral("path"), path},
        {QStringLiteral("label"), label},
        {QStringLiteral("kind"), kind},
        {QStringLiteral("canonical_unit"), unit},
        {QStringLiteral("display_units"), QJsonArray{}},
        {QStringLiteral("choices"), QJsonArray{}},
        {QStringLiteral("dependencies"), QJsonArray{}},
        {QStringLiteral("read_only"), false},
    };
    if (!unit.isEmpty()) {
        result.insert(QStringLiteral("display_units"),
                      QJsonArray{QJsonObject{{QStringLiteral("symbol"), unit}},
                                 QJsonObject{{QStringLiteral("symbol"), QStringLiteral("kV")}}});
    }
    if (kind == QStringLiteral("choice")) {
        result.insert(QStringLiteral("choices"),
                      QJsonArray{QJsonObject{{QStringLiteral("value"), QStringLiteral("closed")},
                                             {QStringLiteral("label"), QStringLiteral("Closed")}},
                                 QJsonObject{{QStringLiteral("value"), QStringLiteral("open")},
                                             {QStringLiteral("label"), QStringLiteral("Open")}}});
    }
    return result;
}

[[nodiscard]] QJsonObject value(QJsonValue item, const QString& unit = {}, bool mixed = false) {
    return {
        {QStringLiteral("value"), std::move(item)},
        {QStringLiteral("canonical_unit"), unit},
        {QStringLiteral("provenance"), QStringLiteral("catalog.breaker")},
        {QStringLiteral("issues"), QJsonArray{}},
        {QStringLiteral("mixed"), mixed},
    };
}

[[nodiscard]] QJsonObject inspectionFixture() {
    const QJsonArray fields{
        field(QStringLiteral("general.enabled"),
              QStringLiteral("Enabled"),
              QStringLiteral("boolean")),
        field(QStringLiteral("general.poles"), QStringLiteral("Poles"), QStringLiteral("integer")),
        field(QStringLiteral("ratings.voltage"),
              QStringLiteral("Rated voltage"),
              QStringLiteral("number"),
              QStringLiteral("V")),
        field(QStringLiteral("general.name"), QStringLiteral("Name"), QStringLiteral("text")),
        field(QStringLiteral("general.state"), QStringLiteral("State"), QStringLiteral("choice")),
        field(QStringLiteral("general.bus"), QStringLiteral("Bus"), QStringLiteral("reference")),
        field(QStringLiteral("curves.points"), QStringLiteral("Curve"), QStringLiteral("curve")),
        field(QStringLiteral("ratings.rows"), QStringLiteral("Ratings"), QStringLiteral("table")),
    };
    const QJsonArray rows{
        QJsonObject{{QStringLiteral("row_id"), QStringLiteral("row.1")},
                    {QStringLiteral("x"), 1.0},
                    {QStringLiteral("y"), 2.0}},
    };
    return {
        {QStringLiteral("schema_version"), QStringLiteral("1.0.0")},
        {QStringLiteral("revision"), QStringLiteral("7")},
        {QStringLiteral("identity"),
         QJsonObject{{QStringLiteral("project_id"), QStringLiteral("project.1")},
                     {QStringLiteral("asset_id"), QStringLiteral("asset.breaker.1")},
                     {QStringLiteral("projection_id"), QStringLiteral("projection.breaker.1")},
                     {QStringLiteral("view_id"), QStringLiteral("view.sld.1")},
                     {QStringLiteral("equipment_class"), QStringLiteral("breaker")},
                     {QStringLiteral("result_bindings"),
                      QJsonArray{QStringLiteral("result.short-circuit.1")}}}},
        {QStringLiteral("sections"),
         QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("general")},
                                {QStringLiteral("title"), QStringLiteral("General and ratings")},
                                {QStringLiteral("available"), true},
                                {QStringLiteral("fields"), fields}},
                    QJsonObject{{QStringLiteral("id"), QStringLiteral("study_facets")},
                                {QStringLiteral("title"), QStringLiteral("Study facets")},
                                {QStringLiteral("available"), false},
                                {QStringLiteral("unavailable_reason"),
                                 QStringLiteral("No active study supports this equipment.")},
                                {QStringLiteral("fields"), QJsonArray{}}}}},
        {QStringLiteral("values"),
         QJsonObject{{QStringLiteral("general.enabled"), value(true)},
                     {QStringLiteral("general.poles"), value(3)},
                     {QStringLiteral("ratings.voltage"), value(11000.0, QStringLiteral("V"))},
                     {QStringLiteral("general.name"), value(QStringLiteral("Q1"))},
                     {QStringLiteral("general.state"), value(QStringLiteral("closed"))},
                     {QStringLiteral("general.bus"), value(QStringLiteral("bus.1"))},
                     {QStringLiteral("curves.points"), value(rows)},
                     {QStringLiteral("ratings.rows"), value(rows)}}},
        {QStringLiteral("undo_available"), true},
        {QStringLiteral("redo_available"), false},
    };
}

} // namespace

class InspectorTests final : public QObject {
    Q_OBJECT

  private slots:
    void parsesSchemaAndBuildsDeterministicTransaction();
    void rendersNativeEditorsAndStagesLocally();
    void wrapsBreakerRatingsAtDockWidth();
    void rejectsUnstableTableRows();
    void editsTableCellsByPointerAndKeyboard();
    void stagesPlacementInputsWithoutChangingSelection();
    void previewsWindingInputsAndReverts();
};

void InspectorTests::parsesSchemaAndBuildsDeterministicTransaction() {
    QString error;
    const auto document = InspectionDocument::fromJson(inspectionFixture(), &error);
    QVERIFY2(document.has_value(), qPrintable(error));
    QCOMPARE(document->sections.size(), 2);
    QCOMPARE(document->values.size(), 8);
    QCOMPARE(document->identity.assetIds, QStringList{QStringLiteral("asset.breaker.1")});

    InspectionDraft draft;
    draft.reset(*document);
    draft.setEdit(QStringLiteral("ratings.voltage"), 13.8, QStringLiteral("kV"));
    draft.setEdit(QStringLiteral("general.name"), QStringLiteral("Q2"));
    QVERIFY(draft.isDirty());
    const QJsonObject request = draft.commitRequest();
    QCOMPARE(request.value(QStringLiteral("base_revision")).toString(), QStringLiteral("7"));
    const QJsonArray edits = request.value(QStringLiteral("edits")).toArray();
    QCOMPARE(edits.size(), 2);
    QCOMPARE(edits.at(0).toObject().value(QStringLiteral("path")).toString(),
             QStringLiteral("general.name"));
    QCOMPARE(edits.at(1).toObject().value(QStringLiteral("display_unit")).toString(),
             QStringLiteral("kV"));
}

void InspectorTests::wrapsBreakerRatingsAtDockWidth() {
    auto document = inspectionFixture();
    auto general = document.value(QStringLiteral("sections")).toArray().first().toObject();
    const auto path = QStringLiteral("nameplate.voltage");
    const auto label = QStringLiteral("Rated line voltage (kV) > 0 · required for Closed breaker "
                                      "with nameplate, Open breaker with nameplate");
    general.insert(QStringLiteral("fields"),
                   QJsonArray{field(path, label, QStringLiteral("text"))});
    document.insert(QStringLiteral("sections"), QJsonArray{general});
    document.insert(QStringLiteral("values"), QJsonObject{{path, value(QStringLiteral("0.4"))}});
    SchemaInspectorWidget widget;
    QVERIFY(widget.setDocument(document));
    widget.resize(280, 480);
    widget.show();
    auto* area = widget.findChild<QScrollArea*>();
    auto* editor = widget.findChild<QLineEdit*>(QStringLiteral("aimora.inspector.field.") + path);
    QVERIFY(area && editor);
    QLabel* caption = nullptr;
    for (auto* candidate : widget.findChildren<QLabel*>())
        if (candidate->buddy() == editor)
            caption = candidate;
    QVERIFY(caption);
    QCOMPARE(caption->text(), label);
    for (int width : {280, 360, 280}) {
        widget.resize(width, 480);
        QTRY_VERIFY(caption->isVisible());
        QTRY_VERIFY(caption->mapTo(area->viewport(), caption->rect().topRight()).x() <
                    area->viewport()->width());
        QTRY_VERIFY(caption->height() >= caption->heightForWidth(caption->width()));
        QVERIFY(caption->mapTo(area->viewport(), caption->rect().bottomLeft()).y() <
                editor->mapTo(area->viewport(), QPoint{}).y());
    }
}

void InspectorTests::rendersNativeEditorsAndStagesLocally() {
    SchemaInspectorWidget widget;
    QVERIFY(widget.setDocument(inspectionFixture()));
    QCOMPARE(widget.findChildren<QGroupBox*>().size(), 2);
    QCOMPARE(widget.findChildren<QTableView*>().size(), 2);
    for (const auto* table : widget.findChildren<QTableView*>()) {
        QCOMPARE(table->model()->rowCount(), 1);
        QCOMPARE(table->model()->columnCount(), 3);
        QCOMPARE(table->model()->index(0, 0).data().toString(), QStringLiteral("row.1"));
        QCOMPARE(table->model()->index(0, 1).data().toString(), QStringLiteral("1"));
        QCOMPARE(table->model()->index(0, 2).data().toString(), QStringLiteral("2"));
    }
    QVERIFY(widget.findChild<QCheckBox*>(QStringLiteral("aimora.inspector.field.general.enabled")));
    auto* voltage =
        widget.findChild<QLineEdit*>(QStringLiteral("aimora.inspector.field.ratings.voltage"));
    QVERIFY(voltage != nullptr);
    QCOMPARE(voltage->accessibleName(), QStringLiteral("Rated voltage"));
    voltage->setText(QStringLiteral("13.8"));
    QVERIFY(QMetaObject::invokeMethod(voltage, "editingFinished", Qt::DirectConnection));
    QVERIFY(widget.hasLocalEdits());
    QCOMPARE(widget.pendingCommitRequest()
                 .value(QStringLiteral("edits"))
                 .toArray()
                 .at(0)
                 .toObject()
                 .value(QStringLiteral("path"))
                 .toString(),
             QStringLiteral("ratings.voltage"));
}

void InspectorTests::editsTableCellsByPointerAndKeyboard() {
    SchemaInspectorWidget widget;
    auto fixture = inspectionFixture();
    auto fields = fixture.value(QStringLiteral("values")).toObject();
    const QString key = QStringLiteral("ratings.rows");
    fields.insert(key,
                  value(QJsonArray{QJsonObject{{QStringLiteral("row_id"), QStringLiteral("load-1")},
                                               {QStringLiteral("primary"), QString{}},
                                               {QStringLiteral("secondary"), QString{}},
                                               {QStringLiteral("tertiary"), QString{}}}}));
    fixture.insert(QStringLiteral("values"), fields);
    QVERIFY(widget.setDocument(fixture));
    QAction history(&widget);
    history.setShortcut(QKeySequence{Qt::Key_F2});
    widget.addAction(&history);
    QSignalSpy opened(&history, &QAction::triggered);
    widget.resize(280, 800);
    widget.show();
    widget.activateWindow();
    QTRY_VERIFY(widget.isActiveWindow());
    auto* table =
        widget.findChild<QTableView*>(QStringLiteral("aimora.inspector.field.ratings.rows"));
    QVERIFY(table && table->isVisible());
    QCOMPARE(table->model()->columnCount(), 4);
    for (int col = 1; col <= 3; ++col) {
        const auto cell = table->model()->index(0, col);
        const auto point = table->visualRect(cell).center();
        QVERIFY(cell.flags().testFlag(Qt::ItemIsEditable));
        QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        if (col == 2)
            QTest::keyClick(table, Qt::Key_F2);
        else
            QTest::mouseDClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QCOMPARE(opened.count(), 0);
        QTRY_VERIFY(qobject_cast<QLineEdit*>(QApplication::focusWidget()) &&
                    table->isAncestorOf(QApplication::focusWidget()));
        auto* entry = qobject_cast<QLineEdit*>(QApplication::focusWidget());
        QCOMPARE(table->indexAt(entry->mapTo(table->viewport(), entry->rect().center())), cell);
        const auto text = QString::number(col);
        QTest::keyClicks(entry, text);
        if (col < 3)
            QTest::keyClick(entry, Qt::Key_Return);
        else
            widget.findChild<QLineEdit*>(QStringLiteral("aimora.inspector.field.general.name"))
                ->setFocus();
        QTRY_COMPARE(cell.data().toString(), text);
    }
    QTest::keyClick(&widget, Qt::Key_F2);
    QCOMPARE(opened.count(), 1);
    const auto edits = widget.pendingCommitRequest().value(QStringLiteral("edits")).toArray();
    QCOMPARE(edits.size(), 1);
    QCOMPARE(edits.first()
                 .toObject()
                 .value(QStringLiteral("value"))
                 .toArray()
                 .first()
                 .toObject()
                 .value(QStringLiteral("tertiary"))
                 .toString(),
             QStringLiteral("3"));
}

void InspectorTests::stagesPlacementInputsWithoutChangingSelection() {
    SchemaInspectorWidget widget;
    QVERIFY(widget.setDocument(inspectionFixture()));
    const auto original = widget.pendingCommitRequest();
    QSignalSpy changes{&widget, &SchemaInspectorWidget::placementModelChanged};
    const QJsonObject rating{{QStringLiteral("field"), QStringLiteral("tertiary.rating")},
                             {QStringLiteral("label"), QStringLiteral("Tertiary rating")},
                             {QStringLiteral("unit"), QStringLiteral("MVA")}};
    const QJsonArray models{
        QJsonObject{{QStringLiteral("label"), QStringLiteral("Two windings")}},
        QJsonObject{{QStringLiteral("label"), QStringLiteral("Three windings")},
                    {QStringLiteral("aliases"), QJsonArray{QStringLiteral("3w")}},
                    {QStringLiteral("required"), QJsonArray{rating}}}};
    widget.showPlacementModels(models, QStringLiteral("3W"));
    auto* selector = widget.findChild<QComboBox*>(QStringLiteral("aimora.placement.model"));
    QVERIFY(selector);
    QCOMPARE(selector->currentIndex(), 1);
    const auto key = QStringLiteral("nameplate.tertiary.rating");
    auto* input = widget.findChild<QLineEdit*>(key);
    QVERIFY(input);
    input->setText(QStringLiteral("0.1"));
    QCOMPARE(changes.last().last().toJsonObject().value(key).toString(), QStringLiteral("0.1"));
    selector->setCurrentIndex(0);
    QVERIFY(!widget.findChild<QLineEdit*>(key));
    QVERIFY(changes.last().last().toJsonObject().isEmpty());
    const QJsonObject resistance{{QStringLiteral("field"), QStringLiteral("resistance")},
                                 {QStringLiteral("label"), QStringLiteral("Resistance")},
                                 {QStringLiteral("default"), QStringLiteral("1.5811")}};
    const QJsonArray resistorModels{
        QJsonObject{{QStringLiteral("label"), QStringLiteral("Linear resistor")},
                    {QStringLiteral("required"), QJsonArray{resistance}}},
        QJsonObject{{QStringLiteral("label"), QStringLiteral("Linear resistor with power rating")},
                    {QStringLiteral("aliases"), QJsonArray{QStringLiteral("rated resistor")}}}};
    widget.showPlacementModels(resistorModels, QStringLiteral("Linear resistor"));
    selector = widget.findChild<QComboBox*>(QStringLiteral("aimora.placement.model"));
    QVERIFY(selector);
    QCOMPARE(selector->currentIndex(), 0);
    QCOMPARE(changes.last()
                 .last()
                 .toJsonObject()
                 .value(QStringLiteral("nameplate.resistance"))
                 .toString(),
             QStringLiteral("1.5811"));
    widget.showPlacementModels(resistorModels, QStringLiteral("Rated resistor"));
    selector = widget.findChild<QComboBox*>(QStringLiteral("aimora.placement.model"));
    QVERIFY(selector);
    QCOMPARE(selector->currentIndex(), 1);
    widget.clearPlacementModels();
    QVERIFY(!widget.findChild<QComboBox*>(QStringLiteral("aimora.placement.model")));
    QCOMPARE(widget.pendingCommitRequest(), original);
}

void InspectorTests::previewsWindingInputsAndReverts() {
    auto document = inspectionFixture();
    auto sections = document.value(QStringLiteral("sections")).toArray();
    auto general = sections.first().toObject();
    const auto modelKey = QStringLiteral("model.id");
    const auto ratingKey = QStringLiteral("nameplate.tertiary.rating");
    const auto two = QStringLiteral("two");
    const auto three = QStringLiteral("three");
    auto selectorField = field(modelKey, QStringLiteral("Model"), QStringLiteral("choice"));
    selectorField.insert(
        QStringLiteral("choices"),
        QJsonArray{
            QJsonObject{{QStringLiteral("value"), two}, {QStringLiteral("label"), two}},
            QJsonObject{{QStringLiteral("value"), three}, {QStringLiteral("label"), three}}});
    general.insert(
        QStringLiteral("fields"),
        QJsonArray{selectorField,
                   field(ratingKey, QStringLiteral("Rated power"), QStringLiteral("text"))});
    sections[0] = general;
    document.insert(QStringLiteral("sections"), sections);
    document.insert(QStringLiteral("values"),
                    QJsonObject{{modelKey, value(two)}, {ratingKey, value(QString{})}});
    document.insert(
        QStringLiteral("model_options"),
        QJsonArray{
            QJsonObject{{QStringLiteral("id"), two}, {QStringLiteral("paths"), QJsonArray{}}},
            QJsonObject{{QStringLiteral("id"), three},
                        {QStringLiteral("paths"), QJsonArray{ratingKey}},
                        {QStringLiteral("terminals"), QJsonArray{QStringLiteral("tertiary")}}}});
    SchemaInspectorWidget widget;
    QVERIFY(widget.setDocument(document));
    widget.show();
    const auto editor = [&widget, &ratingKey] {
        return widget.findChild<QLineEdit*>(QStringLiteral("aimora.inspector.field.") + ratingKey);
    };
    QVERIFY(editor() && !editor()->isVisible());
    auto* selector =
        widget.findChild<QComboBox*>(QStringLiteral("aimora.inspector.field.model.id"));
    QVERIFY(selector && selector->isVisible());
    selector->setCurrentIndex(1);
    QVERIFY(editor()->isVisible());
    auto* preview = widget.findChild<QLabel*>(QStringLiteral("aimora.inspector.model.preview"));
    QVERIFY(preview && preview->text().contains(QStringLiteral("tertiary")));
    editor()->setText(QStringLiteral("0.1"));
    QVERIFY(QMetaObject::invokeMethod(editor(), "editingFinished"));
    selector->setCurrentIndex(0);
    QVERIFY(editor()->isVisible());
    QVERIFY(preview->text().contains(QStringLiteral("Rated power")));
    editor()->clear();
    QVERIFY(QMetaObject::invokeMethod(editor(), "editingFinished"));
    QVERIFY(!editor()->isVisible());
    QVERIFY(!preview->text().contains(QStringLiteral("Rated power")));
    QVERIFY(!widget.hasLocalEdits());
    selector->setCurrentIndex(1);
    QVERIFY(widget.hasLocalEdits());
    auto* revert = widget.findChild<QPushButton*>(QStringLiteral("aimora.inspector.revert"));
    QVERIFY(revert);
    revert->click();
    QVERIFY(editor() && !editor()->isVisible());
    QVERIFY(!widget.hasLocalEdits());
}

void InspectorTests::rejectsUnstableTableRows() {
    QJsonObject fixture = inspectionFixture();
    QJsonObject values = fixture.value(QStringLiteral("values")).toObject();
    values.insert(QStringLiteral("ratings.rows"),
                  value(QJsonArray{QJsonObject{{QStringLiteral("x"), 1.0}}}));
    fixture.insert(QStringLiteral("values"), values);
    QString error;
    QVERIFY(!InspectionDocument::fromJson(fixture, &error).has_value());
    QVERIFY(error.contains(QStringLiteral("row_id")));
}

QTEST_MAIN(InspectorTests)
#include "inspector_tests.moc"
