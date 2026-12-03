// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <QElapsedTimer>
#include <QtTest>
#include <aimora/studio/commands/drawing_interaction.hpp>

namespace aimora::studio::commands {

class ArcPointPreviewTests final : public QObject {
    Q_OBJECT
  private slots:
    void translationPreviewTracksPointerWithoutChangingRequests() {
        DrawingCommandSession session;
        QVERIFY(!session.translationPreview().has_value());
        QCOMPARE(session.begin(QStringView{u"modify.move"}), CommandStartResult::Started);
        QVERIFY(!session.translationPreview().has_value());
        const QPointF origin{3.0, 5.0};
        QVERIFY(session.acceptPoint(origin));
        QCOMPARE(session.translationPreview(), std::optional<QPointF>{QPointF{}});
        session.updatePointer(QPointF{13.0, 20.0});
        QCOMPARE(session.translationPreview(), std::optional<QPointF>{QPointF(10.0, 15.0)});
        QVERIFY(session.acceptPoint(QPointF{13.0, 20.0}));
        QCOMPARE(session.translationPreview(), std::optional<QPointF>{QPointF(10.0, 15.0)});
        const auto request = session.complete(QVector<quint64>{42});
        QVERIFY(request.has_value());
        QCOMPARE(request->points, QVector<QPointF>({origin, QPointF{13.0, 20.0}}));
        QVERIFY(!session.translationPreview().has_value());
        QCOMPARE(session.begin(QStringView{u"modify.move"}), CommandStartResult::Started);
        QVERIFY(session.selectLineEndpoint(1, QPointF{30.0, 0.0}));
        QVERIFY(session.acceptPoint(origin));
        session.updatePointer(QPointF{13.0, 20.0});
        QVERIFY(!session.translationPreview().has_value());
    }

    void rejectedGripDestinationReturnsToLivePointerPreview() {
        const std::array<QPointF, 3> points{
            QPointF{-20.0, 0.0}, QPointF{8.0, -18.0}, QPointF{20.0, 0.0}};
        for (const bool arc : {false, true}) {
            DrawingCommandSession session;
            QCOMPARE(session.begin(QStringView{u"modify.move"}), CommandStartResult::Started);
            QVERIFY(arc ? session.selectArcPoint(1, points)
                        : session.selectLineEndpoint(1, points[2]));
            QVERIFY(session.acceptPoint(points[0]));
            QVERIFY(session.acceptPoint(points[2]));
            const QPointF destination{-25.0, -3.0};
            for (int retry = 0; retry < 8; ++retry) {
                QVERIFY(session.prepareGripDestinationRetry());
                session.updatePointer(destination);
                const auto preview = session.preview();
                QVERIFY(!preview.segments.isEmpty());
                if (arc) {
                    QVERIFY((QLineF{preview.segments.first().p1(), destination}.length() < 1e-8));
                } else {
                    QCOMPARE(preview.segments.last().p2(), destination);
                }
                QVERIFY(session.acceptGripDestination(destination));
            }
            const auto request = session.complete(QVector<quint64>{42});
            QVERIFY(request.has_value());
            QCOMPARE(request->points, QVector<QPointF>({points[0], destination}));
            QCOMPARE(
                request->attributes.value(QStringLiteral("coordinate_inputs")).toArray().size(),
                qsizetype{2});
        }
    }

    void repeatedArcPointerUpdatesStayLocalAndBounded() {
        const std::array<QPointF, 3> points{
            QPointF{-20.0, 0.0}, QPointF{8.0, -18.0}, QPointF{20.0, 0.0}};
        constexpr int updatesPerGrip = 2000;
        qint64 elapsedNanoseconds = 0;
        qsizetype totalSegments = 0;
        for (int index = 1; index <= 3; ++index) {
            DrawingCommandSession session;
            QCOMPARE(session.begin(QStringView{u"modify.move"}), CommandStartResult::Started);
            QVERIFY(session.selectArcPoint(index, points));
            QVERIFY(session.acceptPoint(points[static_cast<std::size_t>(index - 1)]));
            QElapsedTimer timer;
            timer.start();
            for (int update = 0; update < updatesPerGrip; ++update) {
                const QPointF destination = points[static_cast<std::size_t>(index - 1)] +
                                            QPointF{static_cast<qreal>(update % 7), -4.5};
                session.updatePointer(destination);
                const auto preview = session.preview();
                QVERIFY(!preview.segments.isEmpty());
                QVERIFY(preview.segments.size() <= 128);
                totalSegments += preview.segments.size();
            }
            elapsedNanoseconds += timer.nsecsElapsed();
            QCOMPARE(session.completedEditCount(), quint64{0});
            QVERIFY(session.isActive());
            session.cancel();
            QVERIFY(session.preview().segments.isEmpty());
        }
        QVERIFY(totalSegments > 0);
        qInfo() << "Arc preview microseconds per pointer update:"
                << static_cast<double>(elapsedNanoseconds) / (1000.0 * 3.0 * updatesPerGrip);
    }

    void gripKindsCannotProduceContradictoryRequests() {
        DrawingCommandSession session;
        const std::array<QPointF, 3> points{
            QPointF{-20.0, 0.0}, QPointF{8.0, -18.0}, QPointF{20.0, 0.0}};
        QCOMPARE(session.begin(QStringView{u"modify.move"}), CommandStartResult::Started);
        QVERIFY(session.selectLineEndpoint(1, points[2]));
        QVERIFY(!session.selectArcPoint(2, points));
        QVERIFY(session.acceptPoint(points[0]));
        QVERIFY(session.acceptPoint(QPointF{-25.0, 3.0}));
        const auto lineRequest = session.complete(QVector<quint64>{42});
        QVERIFY(lineRequest.has_value());
        QVERIFY(lineRequest->attributes.contains(QStringLiteral("endpoint_index")));
        QVERIFY(!lineRequest->attributes.contains(QStringLiteral("arc_point_index")));
        QCOMPARE(session.begin(QStringView{u"modify.move"}), CommandStartResult::Started);
        QVERIFY(session.selectArcPoint(2, points));
        QVERIFY(!session.selectLineEndpoint(1, points[2]));
        QVERIFY(session.acceptPoint(points[1]));
        QVERIFY(session.acceptPoint(QPointF{8.0, -25.0}));
        const auto arcRequest = session.complete(QVector<quint64>{42});
        QVERIFY(arcRequest.has_value());
        QVERIFY(arcRequest->attributes.contains(QStringLiteral("arc_point_index")));
        QVERIFY(!arcRequest->attributes.contains(QStringLiteral("endpoint_index")));
    }

    void definingPointPreviewAndRequest_data() {
        QTest::addColumn<int>("pointIndex");
        QTest::newRow("start") << 1;
        QTest::newRow("through") << 2;
        QTest::newRow("finish") << 3;
    }

    void definingPointPreviewAndRequest() {
        QFETCH(int, pointIndex);
        const std::array<QPointF, 3> points{
            QPointF{-20.0, 0.0}, QPointF{0.0, -20.0}, QPointF{20.0, 0.0}};
        const QPointF origin = points[static_cast<std::size_t>(pointIndex - 1)];
        const QPointF destination = origin + QPointF{3.25, -4.5};
        DrawingCommandSession session;
        QVERIFY(!session.selectArcPoint(pointIndex, points));
        QCOMPARE(session.begin(QStringView{u"modify.move"}), CommandStartResult::Started);
        QVERIFY(!session.selectArcPoint(0, points));
        QVERIFY(!session.selectArcPoint(4, points));
        QVERIFY(session.selectArcPoint(pointIndex, points));
        QVERIFY(session.acceptPoint(origin));
        session.updatePointer(destination);
        const auto preview = session.preview();
        QVERIFY(!preview.segments.isEmpty());
        const QPointF expectedStart = pointIndex == 1 ? destination : points[0];
        const QPointF expectedFinish = pointIndex == 3 ? destination : points[2];
        QVERIFY((QLineF{preview.segments.first().p1(), expectedStart}.length() < 1e-8));
        QVERIFY((QLineF{preview.segments.last().p2(), expectedFinish}.length() < 1e-8));
        QCOMPARE(session.completedEditCount(), quint64{0});
        QVERIFY(session.acceptPoint(destination));
        const auto request = session.complete(QVector<quint64>{42});
        QVERIFY(request.has_value());
        QCOMPARE(request->commandId, QStringLiteral("modify.move"));
        QCOMPARE(request->points, QVector<QPointF>({origin, destination}));
        QCOMPARE(request->selectedItemIds, QVector<quint64>{42});
        QCOMPARE(request->attributes.value(QStringLiteral("arc_point_index")).toString(),
                 QString::number(pointIndex));
        QVERIFY(!request->attributes.contains(QStringLiteral("arc_points")));
        QVERIFY(!request->attributes.contains(QStringLiteral("arc_geometry")));
        QVERIFY(!request->attributes.contains(QStringLiteral("endpoint_index")));
        QVERIFY(!session.isActive());
        QVERIFY(session.preview().segments.isEmpty());
        QCOMPARE(session.completedEditCount(), quint64{1});
    }

    void cancellationDropsArcContext() {
        DrawingCommandSession session;
        const std::array<QPointF, 3> points{
            QPointF{-20.0, 0.0}, QPointF{0.0, -20.0}, QPointF{20.0, 0.0}};
        QCOMPARE(session.begin(QStringView{u"modify.move"}), CommandStartResult::Started);
        QVERIFY(session.selectArcPoint(2, points));
        QVERIFY(session.acceptPoint(points[1]));
        session.updatePointer(QPointF{0.0, -30.0});
        QVERIFY(!session.preview().segments.isEmpty());
        session.cancel();
        QVERIFY(session.preview().segments.isEmpty());
        QCOMPARE(session.begin(QStringView{u"modify.move"}), CommandStartResult::Started);
        QVERIFY(session.acceptPoint(QPointF{1.0, 2.0}));
        QVERIFY(session.acceptPoint(QPointF{5.0, 6.0}));
        const auto request = session.complete(QVector<quint64>{42});
        QVERIFY(request.has_value());
        QVERIFY(!request->attributes.contains(QStringLiteral("arc_point_index")));
    }
};

} // namespace aimora::studio::commands

QTEST_GUILESS_MAIN(aimora::studio::commands::ArcPointPreviewTests)
#include "arc_point_preview_tests.moc"
