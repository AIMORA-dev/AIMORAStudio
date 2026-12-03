// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <QCheckBox>
#include <QDialog>
#include <QFontMetricsF>
#include <QLabel>
#include <QPushButton>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest>
#include <aimora/studio/shell/interface_scale.hpp>

namespace aimora::studio::shell {

class ApplicationAppearanceScope final {
  public:
    explicit ApplicationAppearanceScope(QApplication& application)
        : application_{application}, font_{application.font()},
          styleSheet_{application.styleSheet()},
          baseFont_{application.property("aimoraInterfaceBaseFont")},
          scale_{application.property("aimoraInterfaceScale")} {}

    ~ApplicationAppearanceScope() {
        application_.setStyleSheet(styleSheet_);
        application_.setFont(font_);
        application_.setProperty("aimoraInterfaceBaseFont", baseFont_);
        application_.setProperty("aimoraInterfaceScale", scale_);
    }

    ApplicationAppearanceScope(const ApplicationAppearanceScope&) = delete;
    ApplicationAppearanceScope& operator=(const ApplicationAppearanceScope&) = delete;

  private:
    QApplication& application_;
    QFont font_;
    QString styleSheet_;
    QVariant baseFont_;
    QVariant scale_;
};

class InterfaceScalingTests final : public QObject {
    Q_OBJECT

  private slots:
    void applicationDestroysItsInstalledMetricStyleWhenReplaced() {
        ApplicationAppearanceScope appearance{*qApp};
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QSettings settings{directory.filePath(QStringLiteral("ownership.ini")),
                           QSettings::IniFormat};
        setInterfaceScale(*qApp, settings, 100);
        // Remove Qt's stylesheet wrapper before inspecting the native metric style.
        qApp->setStyleSheet(QString{});
        auto* ownedStyle = dynamic_cast<InterfaceScaleStyle*>(qApp->style());
        QVERIFY(ownedStyle != nullptr);
        bool destroyed = false;
        QObject lifetimeObserver;
        connect(ownedStyle, &QObject::destroyed, &lifetimeObserver, [&destroyed]() {
            destroyed = true;
        });
        QVERIFY(qApp->setStyle(QStringLiteral("Fusion")) != nullptr);
        QVERIFY(destroyed);
        qApp->setProperty("aimoraInterfaceMetricStyleInstalled", false);
        setInterfaceScale(*qApp, settings, 100);
    }

    void controlsAndLayoutMetricsScaleWithoutCumulativeGrowth() {
        ApplicationAppearanceScope appearance{*qApp};
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QSettings settings{directory.filePath(QStringLiteral("metrics.ini")), QSettings::IniFormat};
        setInterfaceScale(*qApp, settings, 100);
        const QList<QStyle::PixelMetric> metrics{QStyle::PM_SmallIconSize,
                                                 QStyle::PM_ScrollBarExtent,
                                                 QStyle::PM_IndicatorWidth,
                                                 QStyle::PM_SplitterWidth,
                                                 QStyle::PM_LayoutHorizontalSpacing,
                                                 QStyle::PM_DockWidgetTitleMargin};
        QList<int> baseline;
        for (const auto metric : metrics) {
            baseline.append(qApp->style()->pixelMetric(metric));
        }
        for (const int percent : {200, 150, 75, 200, 100}) {
            setInterfaceScale(*qApp, settings, percent);
            for (qsizetype index = 0; index < metrics.size(); ++index) {
                const int base = baseline[index];
                QCOMPARE(qApp->style()->pixelMetric(metrics[index]),
                         base <= 0 ? base : std::max(1, (base * percent + 50) / 100));
            }
        }
    }

    void widgetFootprintsGrowAndReturnToTheirOriginalSize() {
        ApplicationAppearanceScope appearance{*qApp};
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QSettings settings{directory.filePath(QStringLiteral("footprints.ini")),
                           QSettings::IniFormat};
        QPushButton button{QStringLiteral("Configure device")};
        QCheckBox checkBox{QStringLiteral("Orthogonal routing")};
        QScrollBar scrollBar{Qt::Vertical};
        QToolButton toolButton;
        toolButton.setText(QStringLiteral("Arrange"));
        const QList<QWidget*> controls{&button, &checkBox, &scrollBar, &toolButton};
        setInterfaceScale(*qApp, settings, 100);
        QList<QSize> baseline;
        for (QWidget* control : controls) {
            control->ensurePolished();
            baseline.append(control->sizeHint());
        }
        setInterfaceScale(*qApp, settings, 200);
        for (qsizetype index = 0; index < controls.size(); ++index) {
            controls[index]->ensurePolished();
            const QSize enlarged = controls[index]->sizeHint();
            QVERIFY(enlarged.width() > baseline[index].width());
            QVERIFY(enlarged.height() > baseline[index].height());
        }
        setInterfaceScale(*qApp, settings, 100);
        for (qsizetype index = 0; index < controls.size(); ++index) {
            controls[index]->ensurePolished();
            QCOMPARE(controls[index]->sizeHint(), baseline[index]);
        }
    }

    void repeatedScalingUsesTheOriginalFontAndPersistsClampedValues() {
        auto* application = qobject_cast<QApplication*>(QCoreApplication::instance());
        QVERIFY(application != nullptr);
        ApplicationAppearanceScope appearance{*application};
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QSettings settings{directory.filePath(QStringLiteral("interface.ini")),
                           QSettings::IniFormat};
        QFont base = application->font();
        base.setPointSizeF(12.0);
        application->setStyleSheet(QString{});
        application->setFont(base);
        application->setProperty("aimoraInterfaceBaseFont", QVariant{});
        for (const int requested : {75, 150, 200, 100, -1, 999, 100}) {
            setInterfaceScale(*application, settings, requested);
            const int accepted = std::clamp(requested, 75, 200);
            QCOMPARE(application->font().pointSizeF(), 12.0 * accepted / 100.0);
            QCOMPARE(application->property("aimoraInterfaceScale").toInt(), accepted);
            QCOMPARE(settings.value(QStringLiteral("interface/scalePercent")).toInt(), accepted);
            QCOMPARE(application->styleSheet().count(QStringLiteral("/* aimora-interface-font */")),
                     1);
        }
        QDialog dialog;
        QLabel label{QStringLiteral("Drawing preferences"), &dialog};
        label.ensurePolished();
        const qreal initialHeight = QFontMetricsF{label.font()}.height();
        setInterfaceScale(*application, settings, 200);
        label.ensurePolished();
        QVERIFY(QFontMetricsF{label.font()}.height() > initialHeight * 1.5);
        setInterfaceScale(*application, settings, 100);
        label.ensurePolished();
        QCOMPARE(QFontMetricsF{label.font()}.height(), initialHeight);
    }

    void generatedFontRuleDoesNotDiscardOtherStyleRules() {
        QFont font;
        font.setPointSizeF(12.0);
        const QString initial = QStringLiteral("QLabel { color: #102030; }");
        const QString appended = QStringLiteral("\nQLineEdit { border: 1px solid #405060; }");
        const QString first = themes::interfaceFontStyleSheet(initial, font) + appended;
        font.setPointSizeF(18.0);
        const QString scaled = themes::interfaceFontStyleSheet(first, font);
        QVERIFY(scaled.contains(initial));
        QVERIFY(scaled.contains(appended));
        QVERIFY(scaled.contains(QStringLiteral("font-size: 18.000pt;")));
        QVERIFY(!scaled.contains(QStringLiteral("font-size: 12.000pt;")));
        QCOMPARE(scaled.count(QStringLiteral("/* aimora-interface-font */")), 1);
        QCOMPARE(themes::interfaceFontStyleSheet(scaled, font), scaled);
    }

    void pixelFontRuleIsReplacedWithoutDroppingTrailingRules() {
        QFont font;
        font.setPixelSize(15);
        const QString appended = QStringLiteral("\nQMenu { padding: 4px; }");
        const QString first = themes::interfaceFontStyleSheet(QString{}, font) + appended;
        font.setPixelSize(30);
        const QString scaled = themes::interfaceFontStyleSheet(first, font);
        QVERIFY(scaled.contains(appended));
        QVERIFY(scaled.contains(QStringLiteral("font-size: 30px;")));
        QVERIFY(!scaled.contains(QStringLiteral("font-size: 15px;")));
        QCOMPARE(scaled.count(QStringLiteral("/* aimora-interface-font */")), 1);
    }
};

} // namespace aimora::studio::shell

QTEST_MAIN(aimora::studio::shell::InterfaceScalingTests)
#include "interface_scaling_tests.moc"
