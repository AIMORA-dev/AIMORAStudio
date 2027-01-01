// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/canvas/retained_scene.hpp"

#include <QtTest/QTest>

namespace aimora::studio::canvas {
class RadialIdentityTests final : public QObject {
    Q_OBJECT

  private slots:
    void equalRadiiRetainDistinctCircleAndEllipseKinds() {
        SceneDocument document;
        document.styles.append(SceneStyle{});
        for (const auto kind :
             {PrimitiveKind::Circle, PrimitiveKind::Ellipse, PrimitiveKind::Arc}) {
            PrimitiveVector primitive;
            primitive.id = static_cast<SceneItemId>(document.primitives.size() + 1);
            primitive.kind = kind;
            primitive.points = QVector<QPointF>{QPointF{1.0, 2.0}};
            primitive.radii = QSizeF{4.0, 4.0};
            primitive.startDegrees = 0.0;
            primitive.sweepDegrees = kind == PrimitiveKind::Arc ? 90.0 : 360.0;
            document.primitives.append(primitive);
        }
        const auto compiled = RetainedSceneCompiler{}.compile(document);
        QVERIFY(compiled.succeeded());
        const auto& curves = compiled.scene->segments().analyticRadials;
        QCOMPARE(curves.size(), 3);
        for (qsizetype index = 0; index < curves.size(); ++index) {
            QCOMPARE(curves[index].kind, document.primitives[index].kind);
            QCOMPARE(curves[index].id, document.primitives[index].id);
        }
        SegmentBuffer invalid = compiled.scene->segments();
        invalid.analyticRadials[0].kind = PrimitiveKind::Line;
        QVERIFY(!invalid.isValid(1));
    }
};
} // namespace aimora::studio::canvas

QTEST_GUILESS_MAIN(aimora::studio::canvas::RadialIdentityTests)
#include "radial_identity_tests.moc"
