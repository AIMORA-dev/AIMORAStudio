// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/shell/drawing_scene_transport.hpp"

#include <QJsonArray>
#include <QtTest/QTest>

namespace aimora::studio::shell {
namespace {
QJsonObject arcItem() {
    return {{QStringLiteral("item_id"), QStringLiteral("42")},
            {QStringLiteral("owner_id"), QStringLiteral("drawing.arc")},
            {QStringLiteral("kind"), QStringLiteral("polyline")},
            {QStringLiteral("points"),
             QJsonArray{QJsonArray{-4.0, 0.0}, QJsonArray{0.0, -4.0}, QJsonArray{4.0, 0.0}}},
            {QStringLiteral("arc_points"),
             QJsonArray{QJsonArray{-4.0, 0.0}, QJsonArray{0.0, -4.0}, QJsonArray{4.0, 0.0}}},
            {QStringLiteral("arc_geometry"),
             QJsonObject{{QStringLiteral("center"), QJsonArray{0.0, 0.0}},
                         {QStringLiteral("radius"), 4.0},
                         {QStringLiteral("start_degrees"), -180.0},
                         {QStringLiteral("sweep_degrees"), 180.0}}}};
}
DrawingSceneDecodeResult decodeArc(const QJsonObject& item) {
    return decodeDrawingScene({{QStringLiteral("items"), QJsonArray{item}},
                               {QStringLiteral("unsupported_owner_ids"), QJsonArray{}}},
                              Qt::black);
}
} // namespace

class ArcSceneTransportTests final : public QObject {
    Q_OBJECT

  private slots:
    void affineEllipseRetainsCanonicalOwnerAndAxes() {
        const QJsonObject item{
            {QStringLiteral("item_id"), QStringLiteral("43")},
            {QStringLiteral("owner_id"), QStringLiteral("drawing.ellipse")},
            {QStringLiteral("kind"), QStringLiteral("polyline")},
            {QStringLiteral("points"), QJsonArray{QJsonArray{14.0, 23.0},
                                                   QJsonArray{8.0, 22.0}}},
            {QStringLiteral("ellipse_bounds"),
             QJsonArray{QJsonArray{10.0, 20.0}, QJsonArray{14.0, 23.0},
                        QJsonArray{8.0, 22.0}}}};
        const auto decoded = decodeArc(item);
        QVERIFY2(decoded.error.isEmpty(), qPrintable(decoded.error));
        QVERIFY(decoded.scene != nullptr);
        QCOMPARE(decoded.ownerIds.value(43), QStringLiteral("drawing.ellipse"));
        const auto& instances = decoded.scene->symbolInstances();
        QCOMPARE(instances.size(), 1);
        QCOMPARE(instances.first().id, canvas::SceneItemId{43});
        QCOMPARE(instances.first().transform.map(QPointF{}), QPointF(10.0, 20.0));
        QCOMPARE(instances.first().transform.map(QPointF(1.0, 0.0)), QPointF(14.0, 23.0));
        QCOMPARE(instances.first().transform.map(QPointF(0.0, 1.0)), QPointF(8.0, 22.0));
        auto degenerate = item;
        degenerate.insert(QStringLiteral("ellipse_bounds"),
                          QJsonArray{QJsonArray{10.0, 20.0}, QJsonArray{14.0, 23.0},
                                     QJsonArray{18.0, 26.0}});
        const auto rejected = decodeArc(degenerate);
        QVERIFY(!rejected.error.isEmpty());
        QVERIFY(rejected.scene == nullptr);
        QVERIFY(rejected.ownerIds.isEmpty());
    }

    void analyticArcRetainsItsActualDefiningPoints() {
        const auto decoded = decodeArc(arcItem());
        QVERIFY2(decoded.error.isEmpty(), qPrintable(decoded.error));
        QVERIFY(decoded.scene != nullptr);
        QCOMPARE(decoded.ownerIds.value(42), QStringLiteral("drawing.arc"));
        const auto& curves = decoded.scene->segments().analyticRadials;
        QCOMPARE(curves.size(), 1);
        const auto& curve = curves.first();
        QCOMPARE(curve.kind, canvas::PrimitiveKind::Arc);
        QVERIFY(curve.hasDefiningPoints);
        QCOMPARE(curve.center, QPointF{});
        QCOMPARE(curve.radiusX, 4.0);
        QCOMPARE(curve.radiusY, 4.0);
        QCOMPARE(curve.startDegrees, -180.0);
        QCOMPARE(curve.sweepDegrees, 180.0);
        QCOMPARE(curve.definingPoints[0], QPointF(-4.0, 0.0));
        QCOMPARE(curve.definingPoints[1], QPointF(0.0, -4.0));
        QCOMPARE(curve.definingPoints[2], QPointF(4.0, 0.0));
    }

    void malformedArcMetadataRejectsTheWholeScene() {
        const QJsonObject original = arcItem();
        QList<QJsonObject> malformed;
        for (const auto& key : {QStringLiteral("arc_points"), QStringLiteral("arc_geometry")}) {
            auto item = original;
            item.remove(key);
            malformed.append(item);
            item = original;
            item.insert(key, true);
            malformed.append(item);
        }
        for (const auto& kind :
             {QStringLiteral("line"), QStringLiteral("circle"), QStringLiteral("text")}) {
            auto item = original;
            item.insert(QStringLiteral("kind"), kind);
            malformed.append(item);
        }
        for (const auto& key : {QStringLiteral("radius"),
                                QStringLiteral("start_degrees"),
                                QStringLiteral("sweep_degrees"),
                                QStringLiteral("center")}) {
            auto item = original;
            auto geometry = item.value(QStringLiteral("arc_geometry")).toObject();
            geometry.insert(key, QStringLiteral("invalid"));
            item.insert(QStringLiteral("arc_geometry"), geometry);
            malformed.append(item);
        }
        for (const double sweep : {0.0, 361.0, -361.0}) {
            auto item = original;
            auto geometry = item.value(QStringLiteral("arc_geometry")).toObject();
            geometry.insert(QStringLiteral("sweep_degrees"), sweep);
            item.insert(QStringLiteral("arc_geometry"), geometry);
            malformed.append(item);
        }
        for (const auto& controls :
             {QJsonArray{},
              QJsonArray{QJsonArray{0.0, 0.0}},
              QJsonArray{QJsonArray{0.0, 0.0}, QJsonArray{1.0, 1.0}},
              QJsonArray{true, QJsonArray{0.0, -4.0}, QJsonArray{4.0, 0.0}}}) {
            auto item = original;
            item.insert(QStringLiteral("arc_points"), controls);
            malformed.append(item);
        }
        auto mixed = original;
        mixed.insert(QStringLiteral("ellipse_bounds"),
                     QJsonArray{QJsonArray{-4.0, -4.0}, QJsonArray{4.0, 4.0}});
        malformed.append(mixed);
        auto shared = original;
        shared.insert(QStringLiteral("member_id"), QStringLiteral("block.member"));
        malformed.append(shared);
        for (const auto& item : malformed) {
            const auto decoded = decodeArc(item);
            QVERIFY(!decoded.error.isEmpty());
            QVERIFY(decoded.scene == nullptr);
            QVERIFY(decoded.ownerIds.isEmpty());
        }
    }

    void definingPointsCountAgainstTheDisplayBudget() {
        QJsonArray points;
        for (int index = 0; index < 99997; ++index) {
            points.append(QJsonArray{0.0, 0.0});
        }
        auto item = arcItem();
        item.insert(QStringLiteral("points"), points);
        const auto decoded = decodeArc(item);
        QVERIFY(!decoded.error.isEmpty());
        QVERIFY(decoded.scene == nullptr);
    }
};
} // namespace aimora::studio::shell

QTEST_GUILESS_MAIN(aimora::studio::shell::ArcSceneTransportTests)
#include "arc_scene_transport_tests.moc"
