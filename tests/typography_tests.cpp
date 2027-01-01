// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/canvas/math_annotation.hpp"
#include "aimora/studio/canvas/painter_scene_renderer.hpp"
#include "aimora/studio/shell/drafting_text_prompt.hpp"
#include "aimora/studio/shell/drawing_appearance_dialog.hpp"
#include "aimora/studio/shell/drawing_scene_transport.hpp"
#include "aimora/studio/shell/studio_shell.hpp"

#include <QApplication>
#include <QFontMetricsF>
#include <QJsonArray>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QTimer>
#include <QtTest>

namespace {

QJsonObject textPayload(const QJsonObject& attributes = {}) {
    QJsonObject item{{QStringLiteral("item_id"), QStringLiteral("123")},
                     {QStringLiteral("owner_id"), QStringLiteral("drawing.label")},
                     {QStringLiteral("kind"), QStringLiteral("text")},
                     {QStringLiteral("points"), QJsonArray{QJsonValue{QJsonArray{0.0, 0.0}}}},
                     {QStringLiteral("text"), QStringLiteral("AIMORA")}};
    for (auto entry = attributes.begin(); entry != attributes.end(); ++entry) {
        item.insert(entry.key(), entry.value());
    }
    return {{QStringLiteral("items"), QJsonArray{item}},
            {QStringLiteral("unsupported_owner_ids"), QJsonArray{}}};
}

} // namespace

class TypographyTests final : public QObject {
    Q_OBJECT

  private slots:
    void stylesControlFontMetricsAndRetainedState();
    void malformedTypographyIsRejected();
    void appearanceDialogPreservesUnspecifiedFieldsAndRejectedInput();
    void plotLineweightDialogRetainsInvalidInput();
    void painterUsesTheRequestedFont();
    void multilineBoundsIncludeEveryBaseline();
    void paragraphWidthWrapsWithoutChangingText();
    void paragraphResizePreviewsLocallyAndCommitsOnce();
    void paragraphResizePreviewsLocallyAndCommitsOnce_data();
    void inlineMathPreservesSourceAndRejectsUnsupportedCommands();
    void inlineMathScriptsRequireABaseWithinTheirOwnSpan();
    void annotationPromptRetainsRejectedTextAndAllowsCorrection();
};

void TypographyTests::inlineMathScriptsRequireABaseWithinTheirOwnSpan() {
    using aimora::studio::canvas::parseMathAnnotation;
    using aimora::studio::shell::decodeDrawingScene;
    for (const auto& source : {QStringLiteral("\\(^2\\)"),
                               QStringLiteral("Prefix \\(_i\\)"),
                               QStringLiteral("\\(x\\) then \\(^2\\)"),
                               QStringLiteral("Prefix \\( ^2\\)"),
                               QStringLiteral("\\(x ^2\\)")}) {
        const auto parsed = parseMathAnnotation(source, QFont{});
        QVERIFY2(parsed.error.contains(QStringLiteral("base")), qPrintable(source));
        const auto rejected =
            decodeDrawingScene(textPayload({{QStringLiteral("text"), source}}), Qt::black);
        QVERIFY(rejected.scene == nullptr);
        QVERIFY(!rejected.error.isEmpty());
    }
    const auto corrected = QStringLiteral("Prefix \\(x^2_i\\) then \\(V_{rms}\\)");
    const auto parsed = parseMathAnnotation(corrected, QFont{});
    QVERIFY(parsed.error.isEmpty());
    QCOMPARE(parsed.display, QStringLiteral("Prefix x2i then Vrms"));
    QCOMPARE(parsed.formats.size(), qsizetype{3});
    const auto accepted =
        decodeDrawingScene(textPayload({{QStringLiteral("text"), corrected}}), Qt::black);
    QVERIFY(accepted.scene != nullptr);
    QCOMPARE(accepted.scene->texts().front().text, corrected);
}

void TypographyTests::annotationPromptRetainsRejectedTextAndAllowsCorrection() {
    const auto invalid = QStringLiteral("Prefix \\(^2\\)");
    const auto corrected = QStringLiteral("Prefix \\(x^2\\)");
    bool retained = false;
    bool explained = false;
    QTimer::singleShot(0, [&]() {
        auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
        if (dialog == nullptr) {
            return;
        }
        dialog->setTextValue(invalid);
        QTimer::singleShot(0, [&]() {
            auto* retry = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
            if (retry == nullptr) {
                return;
            }
            retained = retry->textValue() == invalid;
            explained = retry->labelText().contains(QStringLiteral("base"));
            retry->setTextValue(corrected);
            retry->accept();
        });
        dialog->accept();
    });
    const auto result =
        aimora::studio::shell::promptDraftingText(nullptr, QStringLiteral("Text"), {});
    QVERIFY(result.has_value());
    QCOMPARE(*result, corrected);
    QVERIFY(retained);
    QVERIFY(explained);
    QTimer::singleShot(0, []() {
        if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
            dialog->reject();
        }
    });
    QVERIFY(!aimora::studio::shell::promptDraftingText(nullptr, QStringLiteral("Text"), corrected));
}

void TypographyTests::inlineMathPreservesSourceAndRejectsUnsupportedCommands() {
    using aimora::studio::shell::decodeDrawingScene;
    const auto source = QStringLiteral("Voltage \\(V_{rms}=I^2 \\Omega\\)");
    const auto parsed = aimora::studio::canvas::parseMathAnnotation(source, QFont{});
    QVERIFY(parsed.error.isEmpty());
    QCOMPARE(parsed.display, QStringLiteral("Voltage Vrms=I2 ") + QChar{0x03a9});
    QCOMPARE(parsed.formats.size(), qsizetype{2});
    const auto decoded =
        decodeDrawingScene(textPayload({{QStringLiteral("text"), source}}), Qt::black);
    QVERIFY(decoded.scene != nullptr);
    QCOMPARE(decoded.scene->texts().front().text, source);
    for (const auto& unsupported : {QStringLiteral("\\(\\input{secret}\\)"),
                                    QStringLiteral("\\(\\frac{1}{2}\\)"),
                                    QStringLiteral("\\(x^{2}"),
                                    QStringLiteral("\\(x^{y^2}\\)")}) {
        const auto invalid =
            decodeDrawingScene(textPayload({{QStringLiteral("text"), unsupported}}), Qt::black);
        QVERIFY(invalid.scene == nullptr);
        QVERIFY(invalid.error.contains(QStringLiteral("Annotation")));
    }
}

void TypographyTests::paragraphResizePreviewsLocallyAndCommitsOnce() {
    using namespace aimora::studio;
    QFETCH(qreal, initialWidth);
    const auto decoded = shell::decodeDrawingScene(
        textPayload({{QStringLiteral("text"),
                      QStringLiteral("An original engineering paragraph with several words")},
                     {QStringLiteral("paragraph_width"), initialWidth}}),
        Qt::black);
    QVERIFY(decoded.scene != nullptr);
    shell::DrawingWorkspace workspace;
    workspace.resize(1000, 800);
    workspace.setScene(decoded.scene);
    workspace.setSemanticItemIds(decoded.ownerIds);
    workspace.setCanonicalEditConfirmationRequired(true);
    QVector<commands::CanonicalEditRequest> requests;
    workspace.setCanonicalEditHandler([&](const auto& request) {
        requests.append(request);
        return true;
    });
    workspace.show();
    QApplication::processEvents();
    QVERIFY(workspace.replaceSelectionForSemanticIds({QStringLiteral("drawing.label")}));
    auto* surface = workspace.interactionSurface();
    const QSizeF extent{surface->size()};
    const auto& text = decoded.scene->texts().front();
    const QPointF grip{initialWidth > 0 ? text.position.x() + initialWidth : text.bounds.right(),
                       text.bounds.center().y()};
    const QPointF destination{text.position.x() + 80, grip.y()};
    const auto pointer = [&](QEvent::Type type,
                             QPointF scenePoint,
                             Qt::MouseButton button,
                             Qt::MouseButtons buttons) {
        const auto pixel = workspace.precisionViewport().pixelPoint(scenePoint, extent);
        QMouseEvent event{type,
                          pixel,
                          QPointF{surface->mapToGlobal(pixel.toPoint())},
                          button,
                          buttons,
                          Qt::NoModifier};
        QApplication::sendEvent(surface, &event);
    };
    pointer(QEvent::MouseButtonPress, grip, Qt::LeftButton, Qt::LeftButton);
    pointer(QEvent::MouseButtonRelease, grip, Qt::LeftButton, Qt::NoButton);
    QVERIFY(requests.isEmpty());
    pointer(QEvent::MouseButtonPress, grip, Qt::LeftButton, Qt::LeftButton);
    pointer(QEvent::MouseMove, destination, Qt::NoButton, Qt::LeftButton);
    QApplication::processEvents();
    QVERIFY(requests.isEmpty());
    QCOMPARE(workspace.sceneSurface()->scene(), decoded.scene);
    pointer(QEvent::MouseButtonRelease, destination, Qt::LeftButton, Qt::NoButton);
    QCOMPARE(requests.size(), qsizetype{1});
    QCOMPARE(requests.front().commandId, QStringLiteral("modify.appearance"));
    QCOMPARE(requests.front().semanticIds, QStringList{QStringLiteral("drawing.label")});
    QCOMPARE(requests.front().attributes.value(QStringLiteral("paragraph_width")).toString(),
             QStringLiteral("80"));
    QVERIFY(requests.front().points.isEmpty());
    workspace.resolveCanonicalEdit(false);
    QApplication::processEvents();
    QCOMPARE(workspace.sceneSurface()->scene(), decoded.scene);
    QCOMPARE(decoded.scene->texts().front().paragraphWidth, initialWidth);
    pointer(QEvent::MouseButtonPress, grip, Qt::LeftButton, Qt::LeftButton);
    pointer(QEvent::MouseMove, destination, Qt::NoButton, Qt::LeftButton);
    for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
        QKeyEvent escape{type, Qt::Key_Escape, Qt::NoModifier};
        QApplication::sendEvent(surface, &escape);
    }
    pointer(QEvent::MouseButtonRelease, destination, Qt::LeftButton, Qt::NoButton);
    QCOMPARE(requests.size(), qsizetype{1});
    pointer(QEvent::MouseButtonPress, grip, Qt::LeftButton, Qt::LeftButton);
    pointer(QEvent::MouseMove, destination, Qt::NoButton, Qt::LeftButton);
    QVERIFY(workspace.executeCommandText(QStringView{u"cancel"}));
    pointer(QEvent::MouseButtonRelease, destination, Qt::LeftButton, Qt::NoButton);
    QCOMPARE(requests.size(), qsizetype{1});
    pointer(QEvent::MouseButtonPress, grip, Qt::LeftButton, Qt::LeftButton);
    pointer(QEvent::MouseMove, destination, Qt::NoButton, Qt::LeftButton);
    const auto replacement = shell::decodeDrawingScene(textPayload(), Qt::black);
    QVERIFY(replacement.scene != nullptr);
    workspace.setScene(replacement.scene);
    pointer(QEvent::MouseButtonRelease, destination, Qt::LeftButton, Qt::NoButton);
    QCOMPARE(requests.size(), qsizetype{1});
}

void TypographyTests::paragraphResizePreviewsLocallyAndCommitsOnce_data() {
    QTest::addColumn<qreal>("initialWidth");
    QTest::newRow("wrapped") << qreal{120};
    QTest::newRow("initially-unwrapped") << qreal{0};
}

void TypographyTests::paragraphWidthWrapsWithoutChangingText() {
    using aimora::studio::shell::decodeDrawingScene;
    const auto content = QStringLiteral("A long original engineering note with several words");
    const auto plain =
        decodeDrawingScene(textPayload({{QStringLiteral("text"), content}}), Qt::black);
    const auto wrapped = decodeDrawingScene(
        textPayload({{QStringLiteral("text"), content}, {QStringLiteral("paragraph_width"), 80.0}}),
        Qt::black);
    QVERIFY(plain.scene != nullptr && wrapped.scene != nullptr);
    const auto& text = wrapped.scene->texts().front();
    QCOMPARE(text.text, content);
    QCOMPARE(text.paragraphWidth, qreal{80});
    QVERIFY(text.bounds.height() > plain.scene->texts().front().bounds.height());
    QVERIFY(text.bounds.width() <= 81);
    for (const auto width : {-1.0, 1001.0}) {
        QVERIFY(
            decodeDrawingScene(textPayload({{QStringLiteral("paragraph_width"), width}}), Qt::black)
                .scene == nullptr);
    }
}

void TypographyTests::multilineBoundsIncludeEveryBaseline() {
    const auto decoded = aimora::studio::shell::decodeDrawingScene(
        textPayload({{QStringLiteral("text"), QStringLiteral("First\n\nLast paragraph")}}),
        Qt::black);
    QVERIFY(decoded.scene != nullptr);
    const auto& text = decoded.scene->texts().front();
    QFont font{text.fontFamily};
    font.setPointSizeF(text.pointSize);
    const QFontMetricsF metrics{font};
    const auto first = metrics.boundingRect(QStringLiteral("First"));
    const auto last = metrics.boundingRect(QStringLiteral("Last paragraph"))
                          .translated(0, metrics.lineSpacing() * 2);
    QVERIFY(text.bounds.contains(first));
    QVERIFY(text.bounds.contains(last));
    QVERIFY(text.bounds.height() > metrics.height() * 2);
}

void TypographyTests::stylesControlFontMetricsAndRetainedState() {
    using aimora::studio::shell::decodeDrawingScene;
    const auto plain = decodeDrawingScene(textPayload(), Qt::black);
    const auto styled =
        decodeDrawingScene(textPayload({{QStringLiteral("font_family"), QFont{}.family()},
                                        {QStringLiteral("font_point_size"), 24.5},
                                        {QStringLiteral("font_bold"), true},
                                        {QStringLiteral("font_italic"), true}}),
                           Qt::black);
    QVERIFY(plain.scene != nullptr);
    QVERIFY(styled.scene != nullptr);
    const auto& text = styled.scene->texts().front();
    QCOMPARE(text.pointSize, qreal{24.5});
    QVERIFY(text.bold);
    QVERIFY(text.italic);
    QVERIFY(!plain.scene->texts().front().bold);
    QFont expected{text.fontFamily};
    expected.setPointSizeF(24.5);
    expected.setBold(true);
    expected.setItalic(true);
    QCOMPARE(text.bounds, QFontMetricsF{expected}.boundingRect(text.text));
    QVERIFY(text.bounds.width() > plain.scene->texts().front().bounds.width());
    QCOMPARE(styled.ownerIds, plain.ownerIds);
}

void TypographyTests::malformedTypographyIsRejected() {
    for (const QJsonObject& invalid :
         {QJsonObject{{QStringLiteral("font_family"), QStringLiteral("Bad\nFont")}},
          QJsonObject{{QStringLiteral("font_family"), QString(257, QChar{'x'})}},
          QJsonObject{{QStringLiteral("font_point_size"), 0.0}},
          QJsonObject{{QStringLiteral("font_point_size"), 1001.0}},
          QJsonObject{{QStringLiteral("font_point_size"), QStringLiteral("12")}},
          QJsonObject{{QStringLiteral("font_bold"), 1}},
          QJsonObject{{QStringLiteral("font_italic"), QStringLiteral("false")}}}) {
        const auto result =
            aimora::studio::shell::decodeDrawingScene(textPayload(invalid), Qt::black);
        QVERIFY(result.scene == nullptr);
        QVERIFY(!result.error.isEmpty());
    }
}

void TypographyTests::appearanceDialogPreservesUnspecifiedFieldsAndRejectedInput() {
    bool untouchedDisabled = false;
    bool rejectedRetained = false;
    QString guidanceText;
    QTimer::singleShot(0, [&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (dialog == nullptr) {
            return;
        }
        auto* size = dialog->findChild<QLineEdit*>(QStringLiteral("fontPointSize"));
        auto* weight = dialog->findChild<QComboBox*>(QStringLiteral("fontWeight"));
        auto* guidance = dialog->findChild<QLabel*>(QStringLiteral("appearanceGuidance"));
        auto* buttons = dialog->findChild<QDialogButtonBox*>();
        if (size == nullptr || weight == nullptr || guidance == nullptr || buttons == nullptr) {
            dialog->reject();
            return;
        }
        guidanceText = guidance->text();
        auto* accept = buttons->button(QDialogButtonBox::Ok);
        untouchedDisabled = !accept->isEnabled();
        size->setText(QStringLiteral("0"));
        accept->click();
        rejectedRetained = dialog->isVisible() && size->text() == QStringLiteral("0");
        size->setText(QStringLiteral("12.5000000000000000000000000000000001"));
        weight->setCurrentIndex(2);
        accept->click();
    });
    const auto attributes = aimora::studio::shell::promptDrawingAppearance(nullptr);
    QVERIFY(attributes.has_value());
    QVERIFY(untouchedDisabled);
    QVERIFY(rejectedRetained);
    QVERIFY(guidanceText.contains(QStringLiteral("associative labels")));
    QCOMPARE(attributes->size(), qsizetype{2});
    QCOMPARE(attributes->value(QStringLiteral("font_point_size")).toString(),
             QStringLiteral("12.5000000000000000000000000000000001"));
    QCOMPARE(attributes->value(QStringLiteral("font_bold")).toBool(), true);
}

void TypographyTests::plotLineweightDialogRetainsInvalidInput() {
    bool enabledAfterEdit = false;
    bool rejectedRetained = false;
    QTimer::singleShot(0, [&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (dialog == nullptr) {
            return;
        }
        auto* weight = dialog->findChild<QLineEdit*>(QStringLiteral("plotLineweight"));
        auto* buttons = dialog->findChild<QDialogButtonBox*>();
        if (weight == nullptr || buttons == nullptr) {
            dialog->reject();
            return;
        }
        auto* accept = buttons->button(QDialogButtonBox::Ok);
        weight->setText(QStringLiteral("-1"));
        enabledAfterEdit = accept->isEnabled();
        accept->click();
        rejectedRetained = dialog->isVisible() && weight->text() == QStringLiteral("-1");
        weight->setText(QStringLiteral("0.35"));
        accept->click();
    });
    const auto attributes = aimora::studio::shell::promptDrawingAppearance(nullptr);
    QVERIFY(attributes.has_value());
    QVERIFY(enabledAfterEdit);
    QVERIFY(rejectedRetained);
    QCOMPARE(attributes->size(), qsizetype{1});
    QCOMPARE(attributes->value(QStringLiteral("plot_lineweight")).toString(),
             QStringLiteral("0.35"));
}

void TypographyTests::painterUsesTheRequestedFont() {
    using namespace aimora::studio::canvas;
    const QString family = QFont{}.family();
    const auto decoded = aimora::studio::shell::decodeDrawingScene(
        textPayload({{QStringLiteral("font_family"), family},
                     {QStringLiteral("font_point_size"), 18.0},
                     {QStringLiteral("font_bold"), true},
                     {QStringLiteral("font_italic"), true}}),
        Qt::black);
    QVERIFY(decoded.scene != nullptr);
    RenderPalette palette;
    palette.gridVisible = false;
    palette.canvas = Qt::white;
    const auto rendered = PainterSceneRenderer{}.renderReferenceImage(
        *decoded.scene, ViewportState{}, QSize{320, 120}, palette);
    QImage expected{QSize{320, 120}, QImage::Format_ARGB32_Premultiplied};
    expected.fill(Qt::white);
    QPainter painter{&expected};
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.translate(160.0, 60.0);
    QFont font{family};
    font.setPointSizeF(18.0);
    font.setBold(true);
    font.setItalic(true);
    painter.setFont(font);
    painter.setPen(Qt::black);
    painter.drawText(QPointF{0.0, 0.0}, QStringLiteral("AIMORA"));
    painter.end();
    QCOMPARE(rendered, expected);
}

QTEST_MAIN(TypographyTests)

#include "typography_tests.moc"
