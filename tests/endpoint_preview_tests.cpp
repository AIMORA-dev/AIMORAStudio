// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/commands/drawing_interaction.hpp"

#include <QtTest/QTest>

namespace aimora::studio::commands {
class EndpointPreviewTests final : public QObject {
    Q_OBJECT

  private slots:
    void rejectedDestinationRetainsAnchorAndExactInput_data() {
        QTest::addColumn<QString>("command");
        QTest::addColumn<bool>("anchored");
        QTest::newRow("split") << QStringLiteral("modify.break_at_point") << false;
        QTest::newRow("offset") << QStringLiteral("modify.offset_through") << false;
        QTest::newRow("trim") << QStringLiteral("modify.trim") << true;
        QTest::newRow("extend") << QStringLiteral("modify.extend") << true;
    }

    void rejectedDestinationRetainsAnchorAndExactInput() {
        QFETCH(QString, command);
        QFETCH(bool, anchored);
        DrawingCommandSession session;
        QCOMPARE(session.begin(QStringView{command}), CommandStartResult::Started);
        if (anchored) {
            QVERIFY(session.acceptCoordinateInput(QStringView{u"1.25,2.5"}, QPointF{}));
        }
        QVERIFY(session.acceptCoordinateInput(QStringView{u"8.75,9.5"}, QPointF{}));
        const auto retained = session;
        const QVector<quint64> owners{41, 42};
        QVERIFY(session.complete(owners).has_value());
        // The workspace restores the pre-submission session after canonical rejection.
        session = retained;
        QVERIFY(session.prepareRejectedDestinationRetry());
        QCOMPARE(session.completedEditCount(), quint64{0});
        QVERIFY(session.acceptCoordinateInput(QStringView{u"3.125,4.0625"}, QPointF{}));
        const auto corrected = session.complete(owners);
        QVERIFY(corrected.has_value());
        QCOMPARE(corrected->commandId, command);
        QCOMPARE(corrected->selectedItemIds, owners);
        QVector<QPointF> expected;
        if (anchored) {
            expected.append(QPointF{1.25, 2.5});
        }
        expected.append(QPointF{3.125, 4.0625});
        QCOMPARE(corrected->points, expected);
        const auto inputs =
            corrected->attributes.value(QStringLiteral("coordinate_inputs")).toArray();
        QCOMPARE(inputs.size(), expected.size());
        QCOMPARE(inputs.last().toObject().value(QStringLiteral("text")).toString(),
                 QStringLiteral("3.125,4.0625"));
        if (anchored) {
            QCOMPARE(inputs.first().toObject().value(QStringLiteral("text")).toString(),
                     QStringLiteral("1.25,2.5"));
        }
    }

    void rejectedDestinationRetryDoesNotResetAnUnrelatedDrawingCommand() {
        DrawingCommandSession session;
        QCOMPARE(session.begin(QStringView{u"draw.polyline"}), CommandStartResult::Started);
        QVERIFY(session.acceptPoint(QPointF{1, 2}));
        QVERIFY(session.acceptPoint(QPointF{3, 4}));
        QVERIFY(!session.prepareRejectedDestinationRetry());
        const auto request = session.complete(QVector<quint64>{});
        QVERIFY(request.has_value());
        QCOMPARE(request->points, (QVector<QPointF>{QPointF{1, 2}, QPointF{3, 4}}));
    }

    void endpointPreviewKeepsTheOppositeEndFixed() {
        DrawingCommandSession session;
        QCOMPARE(session.begin(QStringView{u"modify.move"}), CommandStartResult::Started);
        const QPointF fixed{10.0, 20.0};
        QVERIFY(session.selectLineEndpoint(1, fixed));
        QVERIFY(session.acceptPoint(QPointF{-5.0, 4.0}));
        for (const QPointF destination : {QPointF{-12.125, 7.0625}, QPointF{30.0, -9.0}}) {
            session.updatePointer(destination);
            const auto preview = session.preview();
            QCOMPARE(preview.segments.size(), 1);
            QCOMPARE(preview.segments.first().p1(), fixed);
            QCOMPARE(preview.segments.first().p2(), destination);
        }
        QVERIFY(session.acceptPoint(QPointF{30.0, -9.0}));
        QCOMPARE(session.preview().segments.first(), QLineF(fixed, QPointF{30.0, -9.0}));
        const auto request = session.complete(QVector<quint64>{42});
        QVERIFY(request.has_value());
        QCOMPARE(request->commandId, QStringLiteral("modify.move"));
        QCOMPARE(request->attributes.size(), 2);
        QVERIFY(request->attributes.contains(QStringLiteral("coordinate_inputs")));
        QCOMPARE(request->points, (QVector<QPointF>{QPointF{-5.0, 4.0}, QPointF{30.0, -9.0}}));
        QCOMPARE(request->selectedItemIds, QVector<quint64>{42});
        QCOMPARE(request->attributes.value(QStringLiteral("endpoint_index")).toString(),
                 QStringLiteral("1"));
        session.cancel();
        QVERIFY(session.preview().segments.isEmpty());
        QCOMPARE(session.begin(QStringView{u"modify.move"}), CommandStartResult::Started);
        QVERIFY(session.selectLineEndpoint(2));
        QVERIFY(session.acceptPoint(QPointF{1.0, 2.0}));
        session.updatePointer(QPointF{3.0, 4.0});
        const auto subsequent = session.preview();
        QCOMPARE(subsequent.segments.size(), 1);
        QCOMPARE(subsequent.segments.first(), QLineF(QPointF{1.0, 2.0}, QPointF{3.0, 4.0}));
    }

    void secondEndpointPreviewDoesNotReuseTheFirstEndpointContext() {
        DrawingCommandSession session;
        QCOMPARE(session.begin(QStringView{u"modify.move"}), CommandStartResult::Started);
        QVERIFY(session.selectLineEndpoint(1, QPointF{80.0, 90.0}));
        QVERIFY(session.acceptPoint(QPointF{10.0, 20.0}));
        session.cancel();
        QCOMPARE(session.begin(QStringView{u"modify.move"}), CommandStartResult::Started);
        const QPointF fixed{-3.0, 7.0};
        QVERIFY(session.selectLineEndpoint(2, fixed));
        QVERIFY(session.acceptPoint(QPointF{4.0, 8.0}));
        const QPointF destination{5.25, -2.5};
        session.updatePointer(destination);
        const auto preview = session.preview();
        QCOMPARE(preview.segments.size(), 1);
        QCOMPARE(preview.segments.first(), QLineF(fixed, destination));
        QVERIFY(session.acceptPoint(destination));
        const auto request = session.complete(QVector<quint64>{42});
        QVERIFY(request.has_value());
        QCOMPARE(request->attributes.size(), 2);
        QVERIFY(request->attributes.contains(QStringLiteral("coordinate_inputs")));
        QCOMPARE(request->points, (QVector<QPointF>{QPointF{4.0, 8.0}, destination}));
        QCOMPARE(request->selectedItemIds, QVector<quint64>{42});
        QCOMPARE(request->attributes.value(QStringLiteral("endpoint_index")).toString(),
                 QStringLiteral("2"));
    }
};
} // namespace aimora::studio::commands

QTEST_GUILESS_MAIN(aimora::studio::commands::EndpointPreviewTests)
#include "endpoint_preview_tests.moc"
