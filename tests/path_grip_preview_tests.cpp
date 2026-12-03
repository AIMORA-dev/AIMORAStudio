// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/commands/drawing_interaction.hpp"

#include <QTest>
#include <limits>

class PathGripPreviewTests final : public QObject {
    Q_OBJECT
  private slots:
    void vertexPreviewKeepsOtherPointsFixed() {
        using namespace aimora::studio::commands;
        DrawingCommandSession session;
        QCOMPARE(session.begin(QStringView{u"MOVE"}), CommandStartResult::Started);
        const QVector<QPointF> points{{0, 0}, {10, 0}, {10, 10}};
        QVERIFY(session.selectPathVertex(2, points));
        QVERIFY(session.isPointGripEdit());
        QVERIFY(session.acceptPoint(points[1]));
        session.updatePointer(QPointF{12, 3});
        const auto preview = session.preview();
        QCOMPARE(preview.segments.size(), qsizetype{2});
        QCOMPARE(preview.segments[0], (QLineF{points[0], QPointF{12, 3}}));
        QCOMPARE(preview.segments[1], (QLineF{QPointF{12, 3}, points[2]}));
        QVERIFY(!session.translationPreview().has_value());
        QVERIFY(!session.selectLineEndpoint(1));
        QVERIFY(
            !session.selectArcPoint(1, std::array<QPointF, 3>{{points[0], points[1], points[2]}}));
        QVERIFY(session.acceptGripDestination(QPointF{14, 4}));
        QVERIFY(session.prepareRejectedDestinationRetry());
        QCOMPARE(session.preview().segments, (QVector<QLineF>{{points[0], points[1]},
                                                              {points[1], points[2]}}));
        session.updatePointer(QPointF{15, 5});
        QCOMPARE(session.preview().segments[0].p2(), (QPointF{15, 5}));
        QVERIFY(session.acceptGripDestination(QPointF{15, 5}));
        QCOMPARE(session.preview().segments[0].p2(), (QPointF{15, 5}));
        session.cancel();
        QVERIFY(!session.isPointGripEdit());
        QVERIFY(session.preview().segments.isEmpty());
    }

    void insertionPreviewAddsOneVertexRatherThanMovingTheBody() {
        using namespace aimora::studio::commands;
        DrawingCommandSession session;
        QCOMPARE(session.begin(QStringView{u"MOVE"}), CommandStartResult::Started);
        const QVector<QPointF> points{{0, 0}, {10, 0}};
        QVERIFY(session.selectPathInsertion(1, points));
        QVERIFY(session.acceptPoint(QPointF{5, 0}));
        session.updatePointer(QPointF{5, 4});
        const auto preview = session.preview();
        QCOMPARE(preview.segments.size(), qsizetype{2});
        QCOMPARE(preview.segments[0], (QLineF{points[0], QPointF{5, 4}}));
        QCOMPARE(preview.segments[1], (QLineF{QPointF{5, 4}, points[1]}));
        QVERIFY(!session.translationPreview().has_value());
    }

    void closedEndpointsRemainCoincidentInPreview() {
        using namespace aimora::studio::commands;
        const QVector<QPointF> points{{0, 0}, {10, 0}, {10, 10}, {0, 0}};
        for (const int index : {1, 4}) {
            DrawingCommandSession session;
            QCOMPARE(session.begin(QStringView{u"MOVE"}), CommandStartResult::Started);
            QVERIFY(session.selectPathVertex(index, points));
            QVERIFY(session.acceptPoint(QPointF{0, 0}));
            session.updatePointer(QPointF{-2, 3});
            const auto preview = session.preview();
            QCOMPARE(preview.segments.first().p1(), (QPointF{-2, 3}));
            QCOMPARE(preview.segments.last().p2(), (QPointF{-2, 3}));
        }
    }

    void invalidOrConflictingGripsAreRejected() {
        using namespace aimora::studio::commands;
        DrawingCommandSession session;
        const QVector<QPointF> points{{0, 0}, {10, 0}};
        QVERIFY(!session.selectPathVertex(1, points));
        QCOMPARE(session.begin(QStringView{u"MOVE"}), CommandStartResult::Started);
        QVERIFY(!session.selectPathVertex(0, points));
        QVERIFY(!session.selectPathVertex(3, points));
        QVERIFY(!session.selectPathInsertion(0, points));
        QVERIFY(!session.selectPathInsertion(2, points));
        QVERIFY(!session.selectPathVertex(
            1, QVector<QPointF>{{0, 0}, {std::numeric_limits<qreal>::quiet_NaN(), 1}}));
        QVERIFY(session.selectLineEndpoint(1));
        QVERIFY(!session.selectPathVertex(1, points));
        QVERIFY(!session.selectPathInsertion(1, points));
    }

    void segmentPreviewMovesOnlyItsTwoVertices() {
        using namespace aimora::studio::commands;
        DrawingCommandSession session;
        QCOMPARE(session.begin(QStringView{u"MOVE"}), CommandStartResult::Started);
        const QVector<QPointF> points{{0, 0}, {10, 0}, {10, 10}, {20, 10}};
        QVERIFY(session.selectPathSegment(2, points));
        QVERIFY(session.isPointGripEdit());
        QVERIFY(session.acceptPoint(QPointF{10, 5}));
        session.updatePointer(QPointF{14, 5});
        QCOMPARE(
            session.preview().segments,
            (QVector<QLineF>{{points[0], {14, 0}}, {{14, 0}, {14, 10}}, {{14, 10}, points[3]}}));
        QVERIFY(!session.translationPreview().has_value());
        QVERIFY(session.acceptGripDestination(QPointF{15, 5}));
        QVERIFY(session.prepareGripDestinationRetry());
        QVERIFY(session.acceptGripDestination(QPointF{16, 5}));
        QCOMPARE(session.preview().segments[1], (QLineF{{16, 0}, {16, 10}}));
        QVERIFY(!session.selectLineEndpoint(1));
        session.cancel();
        QVERIFY(!session.isPointGripEdit());
    }

    void adjacentBendMergePreviewRetainsOneContinuousPath() {
        using namespace aimora::studio::commands;
        DrawingCommandSession session;
        QCOMPARE(session.begin(QStringView{u"MOVE"}), CommandStartResult::Started);
        const QVector<QPointF> points{{0, 0}, {80, 0}, {80, 80}};
        QVERIFY(session.selectPathVertex(2, points));
        QVERIFY(session.acceptPoint(points[1]));
        session.updatePointer(points[0]);
        QCOMPARE(session.preview().segments, (QVector<QLineF>{{points[0], points[2]}}));
        QVERIFY(session.acceptGripDestination(points[0]));
        const auto request = session.complete({1});
        QVERIFY(request.has_value());
        QVERIFY(request->attributes.value(QStringLiteral("merge_adjacent_vertices")).toBool());
    }
};

QTEST_APPLESS_MAIN(PathGripPreviewTests)
#include "path_grip_preview_tests.moc"
