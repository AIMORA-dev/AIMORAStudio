// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/canvas/painter_scene_renderer.hpp"
#include "aimora/studio/protocol/service_process.hpp"
#include "aimora/studio/shell/assistant_proposal.hpp"
#include "aimora/studio/shell/command_completion.hpp"
#include "aimora/studio/shell/command_input_focus.hpp"
#include "aimora/studio/shell/compact_window_chrome.hpp"
#include "aimora/studio/shell/drawing_appearance_dialog.hpp"
#include "aimora/studio/shell/drawing_scene_transport.hpp"
#include "aimora/studio/shell/equipment_browser.hpp"
#include "aimora/studio/shell/interface_scale.hpp"
#include "aimora/studio/shell/local_service_configuration.hpp"
#include "aimora/studio/shell/portable_preferences.hpp"
#include "aimora/studio/shell/sheet_plot.hpp"
#include "aimora/studio/shell/studio_shell.hpp"
#include "aimora/studio/themes/theme_system.hpp"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QImage>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPair>
#include <QPrinter>
#include <QProcess>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolBar>
#include <QTreeWidget>
#include <QtTest>
#include <algorithm>

namespace {

[[nodiscard]] QJsonObject loadFixture(const QString& mode) {
    const QString path = QStringLiteral(AIMORA_TEST_FIXTURE_DIR) + QStringLiteral("/theme-") +
                         mode + QStringLiteral(".json");
    QFile fixture{path};
    if (!fixture.open(QIODevice::ReadOnly)) {
        return {};
    }

    const QJsonDocument document = QJsonDocument::fromJson(fixture.readAll());
    return document.isObject() ? document.object() : QJsonObject{};
}

[[nodiscard]] QJsonObject tokenObject(const aimora::studio::themes::ThemeTokens& tokens) {
    return QJsonObject{
        {QStringLiteral("window"), tokens.window.name(QColor::HexRgb).toUpper()},
        {QStringLiteral("panel"), tokens.panel.name(QColor::HexRgb).toUpper()},
        {QStringLiteral("panel_alternate"), tokens.panelAlternate.name(QColor::HexRgb).toUpper()},
        {QStringLiteral("canvas"), tokens.canvas.name(QColor::HexRgb).toUpper()},
        {QStringLiteral("grid_minor"), tokens.gridMinor.name(QColor::HexRgb).toUpper()},
        {QStringLiteral("grid_major"), tokens.gridMajor.name(QColor::HexRgb).toUpper()},
        {QStringLiteral("text_primary"), tokens.textPrimary.name(QColor::HexRgb).toUpper()},
        {QStringLiteral("text_secondary"), tokens.textSecondary.name(QColor::HexRgb).toUpper()},
        {QStringLiteral("text_disabled"), tokens.textDisabled.name(QColor::HexRgb).toUpper()},
        {QStringLiteral("border"), tokens.border.name(QColor::HexRgb).toUpper()},
        {QStringLiteral("accent"), tokens.accent.name(QColor::HexRgb).toUpper()},
        {QStringLiteral("accent_text"), tokens.accentText.name(QColor::HexRgb).toUpper()},
        {QStringLiteral("selection"), tokens.selection.name(QColor::HexRgb).toUpper()},
        {QStringLiteral("focus"), tokens.focus.name(QColor::HexRgb).toUpper()},
        {QStringLiteral("warning"), tokens.warning.name(QColor::HexRgb).toUpper()},
        {QStringLiteral("error"), tokens.error.name(QColor::HexRgb).toUpper()},
        {QStringLiteral("success"), tokens.success.name(QColor::HexRgb).toUpper()},
        {QStringLiteral("conductor"), tokens.conductor.name(QColor::HexRgb).toUpper()},
    };
}

[[nodiscard]] QImage renderWidget(QWidget& widget) {
    QImage image{widget.size(), QImage::Format_ARGB32_Premultiplied};
    image.fill(Qt::transparent);
    QPainter painter{&image};
    widget.render(&painter);
    return image;
}

} // namespace

// A single nested QJsonArray can select the copy constructor on some compilers.
static QJsonArray oneRow(const QJsonArray& row) {
    QJsonArray rows;
    rows.append(row);
    return rows;
}

class ShellTests final : public QObject {
    Q_OBJECT

  private slots:
    void assistantProposalIsBoundedAndSinglePurpose() {
        using namespace aimora::studio::shell;
        const auto nonce = QStringLiteral("session");
        const auto proposal = [&](const QByteArray& values, bool load = false) {
            return parseProposal("[\"aimora-review-v1\",\"session\"," + values + "]", nonce, load);
        };
        QVERIFY(!proposal(R"("line",0,1,1,1)").isEmpty());
        QVERIFY(!proposal(R"("rectangle",0,0,1,1)").isEmpty());
        QVERIFY(!proposal(R"("demand","45","-0.1")", true).isEmpty());
        QVERIFY(proposal(R"("study.run",0,0,1,1)").isEmpty());
        QVERIFY(proposal(R"("rectangle",0,0,0,1)").isEmpty());
        QVERIFY(proposal(R"("line",0,0,0,0)").isEmpty());
        QVERIFY(proposal(R"("line",0,0,0.5,1)").isEmpty());
        QVERIFY(proposal(R"("line",0,0,1000001,1)").isEmpty());
        QVERIFY(proposal(R"("line",0,0,1,1)", true).isEmpty());
        QVERIFY(proposal(R"("demand","45","18")").isEmpty());
        QVERIFY(proposal(R"("demand","-1","1")", true).isEmpty());
        QVERIFY(proposal(R"("demand","1","NaN")", true).isEmpty());
        QVERIFY(proposal(R"("demand","1","1","extra")", true).isEmpty());
        QVERIFY(parseProposal(R"(["aimora-review-v1","old","line",1,2,3,4])",
                              nonce, false).isEmpty());
        QVERIFY(parseProposal(QByteArray(4097, 'x'), nonce, false).isEmpty());
    }

    void paperInkAndLineweights() {
        using namespace aimora::studio::shell;
        const QJsonObject line{
            {QStringLiteral("item_id"), QStringLiteral("41")},
            {QStringLiteral("owner_id"), QStringLiteral("wire.ink")},
            {QStringLiteral("kind"), QStringLiteral("line")},
            {QStringLiteral("stroke_color"), QStringLiteral("#483299")},
            {QStringLiteral("stroke_width"), 0.3},
            {QStringLiteral("plot_lineweight"), 0.7},
            {QStringLiteral("points"), QJsonArray{QJsonArray{0, 0}, QJsonArray{10, 0}}}};
        const QJsonObject payload{{QStringLiteral("items"), QJsonArray{line}},
                                  {QStringLiteral("unsupported_owner_ids"), QJsonArray{}}};
        const QColor color{QStringLiteral("#483299")};
        const int gray = qGray(color.rgb());
        for (const auto ink : {PlotInk::Color, PlotInk::Grayscale, PlotInk::Monochrome}) {
            for (const auto usePlot : {false, true}) {
                const auto view = decodeDrawingScene(payload, Qt::black, usePlot, Qt::white, ink);
                QVERIFY2(view.scene, qPrintable(view.error));
                const auto& segment = view.scene->segments();
                QCOMPARE(segment.styleIndices.size(), 1);
                const auto& style = view.scene->styles()[segment.styleIndices.first()];
                QCOMPARE(style.strokeWidth, usePlot ? 0.7 : 0.3);
                const QColor expected = ink == PlotInk::Color        ? color
                                        : ink == PlotInk::Monochrome ? QColor{Qt::black}
                                                                     : QColor{gray, gray, gray};
                QCOMPARE(style.stroke, expected);
            }
        }
    }
    void plotExtentsUsePublicationFont() {
        const auto label = QStringLiteral("Series R–L · 5 mH, 1.5811 Ω");
        const QJsonObject text{
            {QStringLiteral("item_id"), QStringLiteral("41")},
            {QStringLiteral("owner_id"), QStringLiteral("caption")},
            {QStringLiteral("kind"), QStringLiteral("text")},
            {QStringLiteral("text"), label},
            {QStringLiteral("font_family"), QStringLiteral("DejaVu Sans Condensed")},
            {QStringLiteral("font_point_size"), 12},
            {QStringLiteral("points"), oneRow(QJsonArray{0, 0})}};
        const auto plot = aimora::studio::shell::decodePlotScene(
            {{QStringLiteral("items"), QJsonArray{text}},
             {QStringLiteral("unsupported_owner_ids"), QJsonArray{}}});
        QVERIFY2(plot.scene, qPrintable(plot.error));
        QCOMPARE(plot.scene->texts().size(), 1);
        const auto& caption = plot.scene->texts().front();
        QFont face{QStringLiteral("DejaVu Sans")};
        face.setPixelSize(16);
        QCOMPARE(caption.fontFamily, face.family());
        QVERIFY(caption.bounds.contains(QFontMetricsF{face}.boundingRect(label)));
    }
    void plotWindowLabelWarning() {
        using namespace aimora::studio::shell;
        const QJsonObject text{{QStringLiteral("item_id"), QStringLiteral("41")},
                               {QStringLiteral("owner_id"), QStringLiteral("caption")},
                               {QStringLiteral("kind"), QStringLiteral("text")},
                               {QStringLiteral("text"), QStringLiteral("Cable")},
                               {QStringLiteral("font_point_size"), 10},
                               {QStringLiteral("points"), oneRow(QJsonArray{0, 0})}};
        const QJsonObject model{{QStringLiteral("items"), QJsonArray{text}},
                                {QStringLiteral("unsupported_owner_ids"), QJsonArray{}}};
        const auto wireNearLabel = [&](int x, bool electrical, bool expected) {
            auto wire = QJsonObject{
                {QStringLiteral("item_id"), QStringLiteral("42")},
                {QStringLiteral("owner_id"), QStringLiteral("wire")},
                {QStringLiteral("kind"), QStringLiteral("polyline")},
                {QStringLiteral("points"), QJsonArray{QJsonArray{x, -12}, QJsonArray{x, 15}}}};
            if (electrical)
                wire.insert(QStringLiteral("electrical_node"), QStringLiteral("node.lv"));
            auto drawing = model;
            drawing.insert(QStringLiteral("items"), QJsonArray{text, wire});
            const auto view = decodeDrawingScene(drawing, Qt::black);
            QVERIFY2(view.scene, qPrintable(view.error));
            QCOMPARE(view.crossedLabel, expected ? QStringLiteral("Cable") : QString{});
            const QJsonObject viewport{{QStringLiteral("id"), QStringLiteral("window")},
                                       {QStringLiteral("origin"), QJsonArray{10, 30}},
                                       {QStringLiteral("clip"), QJsonArray{0, 0, 100, 100}},
                                       {QStringLiteral("scale"), 1},
                                       {QStringLiteral("rotation"), 0},
                                       {QStringLiteral("model"), drawing}};
            const QJsonObject paper{{QStringLiteral("item_id"), QStringLiteral("12")},
                                    {QStringLiteral("width"), 100},
                                    {QStringLiteral("height"), 100},
                                    {QStringLiteral("viewports"), QJsonArray{viewport}}};
            const auto plot =
                decodePlotScene({{QStringLiteral("items"), QJsonArray{}},
                                 {QStringLiteral("unsupported_owner_ids"), QJsonArray{}},
                                 {QStringLiteral("paper"), paper}});
            QVERIFY2(plot.scene, qPrintable(plot.error));
            QCOMPARE(plot.crossedLabel, view.crossedLabel);
        };
        wireNearLabel(6, true, true);
        wireNearLabel(6, false, false);
        wireNearLabel(85, true, false);
        const auto check = [&](int y, bool clipped, int secondX, bool overlap) {
            const QJsonObject window{{QStringLiteral("id"), QStringLiteral("window")},
                                     {QStringLiteral("origin"), QJsonArray{30, y}},
                                     {QStringLiteral("clip"), QJsonArray{0, 0, 100, 100}},
                                     {QStringLiteral("scale"), 1.5},
                                     {QStringLiteral("rotation"), 90},
                                     {QStringLiteral("model"), model}};
            auto second = window;
            second.insert(QStringLiteral("id"), QStringLiteral("comparison"));
            second.insert(QStringLiteral("origin"), QJsonArray{secondX, y});
            const QJsonObject paper{{QStringLiteral("item_id"), QStringLiteral("12")},
                                    {QStringLiteral("width"), 100},
                                    {QStringLiteral("height"), 100},
                                    {QStringLiteral("viewports"), QJsonArray{window, second}}};
            const auto view =
                decodePlotScene({{QStringLiteral("items"), QJsonArray{}},
                                 {QStringLiteral("unsupported_owner_ids"), QJsonArray{}},
                                 {QStringLiteral("paper"), paper}});
            QVERIFY2(view.scene, qPrintable(view.error));
            QCOMPARE(mayClipLabel(*view.scene), clipped);
            QCOMPARE(mayOverlapLabels(*view.scene), overlap);
        };
        check(10, false, 75, false);
        check(10, false, 31, true);
        check(85, true, 31, true);
        check(130, false, 31, false);
    }

    void printCopyOrdering() {
        using aimora::studio::shell::printTileIndex;
        for (int i = 0; i < 6; ++i) {
            QCOMPARE(printTileIndex(i, 3, 2, true, false), i % 3);
            QCOMPARE(printTileIndex(i, 3, 2, false, false), i / 2);
            QCOMPARE(printTileIndex(i, 3, 2, false, true), 2 - i / 2);
            QCOMPARE(printTileIndex(i, 3, 2, true, true), 2 - i % 3);
        }
        QCOMPARE(printTileIndex(6, 3, 2, true, false), -1);
    }

    void vectorSheetPlot() {
        const auto page = [](const QString& text, int width = 420) {
            const QJsonObject artwork{
                {QStringLiteral("rules"), oneRow(QJsonArray{0, 10, 90, 10, 0.35})},
                {QStringLiteral("cells"),
                 QJsonArray{QJsonObject{{QStringLiteral("rect"), QJsonArray{0, 10, 90, 70}},
                                        {QStringLiteral("text"), text}}}}};
            const QJsonObject paper{{QStringLiteral("item_id"), QStringLiteral("12")},
                                    {QStringLiteral("width"), width},
                                    {QStringLiteral("height"), 297},
                                    {QStringLiteral("viewports"), QJsonArray{}},
                                    {QStringLiteral("index"), artwork}};
            return aimora::studio::shell::decodeDrawingScene(
                {{QStringLiteral("items"), QJsonArray{}},
                 {QStringLiteral("unsupported_owner_ids"), QJsonArray{}},
                 {QStringLiteral("paper"), paper}},
                Qt::black,
                true,
                Qt::white);
        };
        const auto drawing = page(QStringLiteral("1.5811 Ω   5 µF   1 V"));
        QVERIFY2(drawing.scene, qPrintable(drawing.error));
        using aimora::studio::shell::plotSheetPdf;
        const auto revision = QStringLiteral("sha256:example");
        const auto view = QStringLiteral("view.bay");
        const auto pdf = plotSheetPdf(*drawing.scene, revision, view);
        QVERIFY(QFontDatabase::families().contains(QStringLiteral("DejaVu Sans")));
        QVERIFY2(pdf.error.isEmpty(), qPrintable(pdf.error));
        QVERIFY(pdf.bytes.contains("/MediaBox [0 0 1190.551181 841.889764]"));
        QVERIFY(pdf.bytes.contains("/TrimBox [0 0 1190.551181 841.889764]"));
        QVERIFY(!pdf.bytes.contains("/CreationDate"));
        QVERIFY(pdf.bytes.contains("/FontFile2"));
        QVERIFY(pdf.bytes.contains("/ToUnicode"));
        QVERIFY(!pdf.bytes.contains("/Subtype /Image"));
        QVERIFY(pdf.bytes.contains("sha256:example"));
        QVERIFY(!plotSheetPdf(*drawing.scene, {}, view).error.isEmpty());
        QCOMPARE(plotSheetPdf(*drawing.scene, revision, view).bytes, pdf.bytes);
        const auto detail = page(QStringLiteral("Detail"), 210);
        QVERIFY(detail.scene);
        using namespace aimora::studio::shell;
        const QList<PlotPage> pages{{std::cref(*detail.scene), QStringLiteral("detail")},
                                    {std::cref(*drawing.scene), view}};
        const auto book = plotSheetSetPdf(pages, revision);
        QVERIFY2(book.error.isEmpty(), qPrintable(book.error));
        QCOMPARE(book.bytes.count("/Type /Page\n"), 2);
        QVERIFY(book.bytes.contains("/MediaBox [0 0 595.275591 841.889764]"));
        QVERIFY(book.bytes.contains("/MediaBox [0 0 1190.551181 841.889764]"));
        QVERIFY(!plotSheetSetPdf({pages.first(), pages.first()}, revision).error.isEmpty());
        QCOMPARE(book.bytes, plotSheetSetPdf(pages, revision).bytes);
        const QSizeF a3{420, 297};
        const QSizeF a4{210, 297};
        QVERIFY(!planPrint(a3, a4, PrintSizing::Actual).error.isEmpty());
        QCOMPARE(planPrint(a3, a4, PrintSizing::Fit).scale, 0.5);
        QCOMPARE(planPrint(a3, a4, PrintSizing::Tile).columns, 2);
        QCOMPARE(planPrint(a3, a4, PrintSizing::Tile).rows, 1);
        QVERIFY(!planPrint(a3, {1, 1}, PrintSizing::Tile).error.isEmpty());
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QPrinter printer{QPrinter::HighResolution};
        printer.setOutputFormat(QPrinter::PdfFormat);
        const auto target = directory.filePath(QStringLiteral("local-device.pdf"));
        printer.setOutputFileName(target);
        QVERIFY(printer.setPageSize(QPageSize{QPageSize::A4}));
        QVERIFY(printer.setPageMargins(QMarginsF{}, QPageLayout::Millimeter));
        QVERIFY(!printSheet(printer, *drawing.scene, PrintSizing::Actual).isEmpty());
        QVERIFY(!QFile::exists(target));
        const auto printed = printSheet(printer, *drawing.scene, PrintSizing::Tile);
        QVERIFY2(printed.isEmpty(), qPrintable(printed));
        QFile local{target};
        QVERIFY(local.open(QIODevice::ReadOnly));
        QCOMPARE(local.readAll().count("/Type /Page\n"), 2);
        local.close();
        printer.setCopyCount(2);
        printer.setCollateCopies(false);
        if (!printer.supportsMultipleCopies() && printer.copyCount() == 2) {
            const auto copies = printSheet(printer, *drawing.scene, PrintSizing::Tile);
            QVERIFY2(copies.isEmpty(), qPrintable(copies));
            QVERIFY(local.open(QIODevice::ReadOnly));
            QCOMPARE(local.readAll().count("/Type /Page\n"), 4);
        }
        const auto missing = page(QStringLiteral("\uFFFF"));
        QVERIFY(missing.scene);
        QVERIFY(!plotSheetPdf(*missing.scene, revision, view).error.isEmpty());
    }

    void paperFrameIsVisibleWithoutCreatingDraftingHits() {
        using namespace aimora::studio::canvas;
        const auto decode = [](double x, const QJsonObject& index = {}) {
            const QJsonObject cell{{QStringLiteral("rect"), QJsonArray{10, 0, 40, 10}},
                                   {QStringLiteral("text"), QStringLiteral("1")}};
            const QJsonObject frame{
                {QStringLiteral("rules"), oneRow(QJsonArray{x, 10, 90, 10, 0.5})},
                {QStringLiteral("cells"), QJsonArray{cell}}};
            const QJsonObject title{
                {QStringLiteral("rules"), oneRow(QJsonArray{10, 90, 90, 90, 0.35})},
                {QStringLiteral("cells"),
                 QJsonArray{QJsonObject{{QStringLiteral("rect"), QJsonArray{10, 80, 80, 10}},
                                        {QStringLiteral("text"), QStringLiteral("Sheet 1 / 2")}}}}};
            QJsonObject paper{{QStringLiteral("item_id"), QStringLiteral("12")},
                              {QStringLiteral("title"), title},
                              {QStringLiteral("width"), 100},
                              {QStringLiteral("height"), 100},
                              {QStringLiteral("viewports"), QJsonArray{}},
                              {QStringLiteral("frame"), frame}};
            if (!index.isEmpty())
                paper.insert(QStringLiteral("index"), index);
            return aimora::studio::shell::decodeDrawingScene(
                {{QStringLiteral("items"), QJsonArray{}},
                 {QStringLiteral("unsupported_owner_ids"), QJsonArray{}},
                 {QStringLiteral("paper"), paper}},
                Qt::black);
        };
        auto result = decode(10);
        QVERIFY2(result.scene, qPrintable(result.error));
        QCOMPARE(result.scene->spatialIndex().recordCount(), 0);
        QCOMPARE(result.scene->page()->artwork.cells.first().text, QStringLiteral("1"));
        QCOMPARE(result.scene->page()->artwork.cells.last().text, QStringLiteral("Sheet 1 / 2"));
        RenderPalette palette;
        palette.gridVisible = false;
        const auto image = PainterSceneRenderer{}.renderReferenceImage(
            *result.scene, ViewportState{{50, 50}, 4}, QSize{400, 400}, palette);
        QVERIFY(image.pixelColor(120, 40).lightness() < 40);
        QVERIFY(!decode(-1).scene);
        const QJsonObject index{
            {QStringLiteral("rules"), oneRow(QJsonArray{10, 80, 90, 80, 0.35})},
            {QStringLiteral("cells"),
             QJsonArray{QJsonObject{{QStringLiteral("rect"), QJsonArray{10, 80, 80, 10}},
                                    {QStringLiteral("text"), QStringLiteral("Schedule")}}}}};
        const auto conflict = decode(10, index);
        QVERIFY(conflict.scene);
        QVERIFY(conflict.possibleTitleOverlap);
        QVERIFY(!conflict.indexWarning.isEmpty());
        QCOMPARE(conflict.scene->spatialIndex().recordCount(), 0);
        const auto overflow =
            decode(10, {{QStringLiteral("warning"), QStringLiteral("Sheet too small")}});
        QVERIFY(overflow.scene);
        QCOMPARE(overflow.indexWarning, QStringLiteral("Sheet too small"));
        QVERIFY(!overflow.possibleTitleOverlap);
    }

    void clippedModelViewportIsReadOnlyAndKeepsPaperSpaceIndependent() {
        using namespace aimora::studio::canvas;
        const QJsonObject line{
            {QStringLiteral("item_id"), QStringLiteral("7")},
            {QStringLiteral("owner_id"), QStringLiteral("model.line")},
            {QStringLiteral("kind"), QStringLiteral("line")},
            {QStringLiteral("points"), QJsonArray{QJsonArray{-80, 0}, QJsonArray{80, 0}}}};
        const QJsonObject model{{QStringLiteral("items"), QJsonArray{line}},
                                {QStringLiteral("unsupported_owner_ids"), QJsonArray{}}};
        QJsonObject window{{QStringLiteral("id"), QStringLiteral("viewport.one")},
                           {QStringLiteral("origin"), QJsonArray{60, 50}},
                           {QStringLiteral("clip"), QJsonArray{20, 20, 60, 60}},
                           {QStringLiteral("scale"), 2},
                           {QStringLiteral("rotation"), 90},
                           {QStringLiteral("model"), model}};
        QJsonObject block;
        const auto decode = [&]() {
            QJsonObject paper{{QStringLiteral("item_id"), QStringLiteral("12")},
                              {QStringLiteral("width"), 100},
                              {QStringLiteral("height"), 100},
                              {QStringLiteral("viewports"), QJsonArray{window}}};
            if (!block.isEmpty())
                paper.insert(QStringLiteral("title"), block);
            return aimora::studio::shell::decodeDrawingScene(
                {{QStringLiteral("items"), QJsonArray{}},
                 {QStringLiteral("unsupported_owner_ids"), QJsonArray{}},
                 {QStringLiteral("paper"), paper}},
                Qt::black);
        };
        const auto decoded = decode();
        QVERIFY2(decoded.scene != nullptr, qPrintable(decoded.error));
        QVERIFY(decoded.ownerIds.isEmpty());
        QVERIFY(decoded.electricalPorts.isEmpty());
        QCOMPARE(decoded.scene->spatialIndex().recordCount(), 0);
        QVERIFY(decoded.scene->page().has_value());
        const auto& frames = decoded.scene->page()->viewports;
        QCOMPARE(frames.size(), 1);
        QCOMPARE(frames.first().modelToPaper.map(QPointF(5, 0)), QPointF(60, 60));
        RenderPalette palette;
        palette.gridVisible = false;
        const auto image = PainterSceneRenderer{}.renderReferenceImage(
            *decoded.scene, ViewportState{{50, 50}, 1}, QSize{100, 100}, palette);
        QVERIFY(image.pixelColor(60, 45).lightness() < 220);
        QCOMPARE(image.pixelColor(60, 10), QColor{Qt::white});
        QCOMPARE(image.pixelColor(60, 90), QColor{Qt::white});
        const auto titleAt = [](int y) {
            return QJsonObject{
                {QStringLiteral("rules"), oneRow(QJsonArray{50, y, 80, y, 0.35})},
                {QStringLiteral("cells"),
                 QJsonArray{QJsonObject{{QStringLiteral("rect"), QJsonArray{50, y, 30, 10}},
                                        {QStringLiteral("text"), QStringLiteral("Overview")}}}}};
        };
        block = titleAt(40);
        QVERIFY(decode().possibleTitleOverlap);
        block = titleAt(5);
        QVERIFY(!decode().possibleTitleOverlap);
        window.insert(QStringLiteral("scale"), 0);
        QVERIFY(!decode().scene);
        window.insert(QStringLiteral("scale"), 1);
        auto nested = model;
        nested.insert(QStringLiteral("paper"), QJsonObject{});
        window.insert(QStringLiteral("model"), nested);
        QVERIFY(!decode().scene);
    }

    void portablePreferencesRoundTripWithoutMachinePaths() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto path = root.filePath(QStringLiteral("settings.json"));
        QSettings local{root.filePath(QStringLiteral("local.ini")), QSettings::IniFormat};
        aimora::studio::shell::PortablePreferences preferences{path};
        QString error;
        QVERIFY2(preferences.load(local, error), qPrintable(error));
        local.setValue(QStringLiteral("appearance/theme"), QStringLiteral("light"));
        local.setValue(QStringLiteral("interface/scalePercent"), QStringLiteral("125"));
        local.setValue(QStringLiteral("commands/aliases"),
                       QVariantMap{{QStringLiteral("P"), QStringLiteral("draw.polyline")}});
        local.setValue(QStringLiteral("service/program"), QStringLiteral("private-machine-path"));
        QVERIFY2(preferences.save(local, error), qPrintable(error));
        QFile file{path};
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto bytes = file.readAll();
        QVERIFY(!bytes.contains("private-machine-path"));
        QCOMPARE(QJsonDocument::fromJson(bytes).object().value(
                     QStringLiteral("interface.scalePercent")),
                 QJsonValue{125});
        QSettings other{root.filePath(QStringLiteral("other.ini")), QSettings::IniFormat};
        aimora::studio::shell::PortablePreferences relocated{path};
        QVERIFY2(relocated.load(other, error), qPrintable(error));
        QCOMPARE(other.value(QStringLiteral("appearance/theme")).toString(),
                 QStringLiteral("light"));
        QCOMPARE(other.value(QStringLiteral("interface/scalePercent")).toInt(), 125);
        QCOMPARE(other.value(QStringLiteral("commands/aliases")).toMap(),
                 local.value(QStringLiteral("commands/aliases")).toMap());
    }

    void portablePreferencesMigrateLegacyStringScale() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto path = root.filePath(QStringLiteral("settings.json"));
        QFile file{path};
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray legacy{R"({"interface.scalePercent":"100"})"};
        QCOMPARE(file.write(legacy), qint64{legacy.size()});
        file.close();

        QSettings local{root.filePath(QStringLiteral("local.ini")), QSettings::IniFormat};
        aimora::studio::shell::PortablePreferences preferences{path};
        QString error;
        QVERIFY2(preferences.load(local, error), qPrintable(error));
        QCOMPARE(local.value(QStringLiteral("interface/scalePercent")).toInt(), 100);
        QVERIFY2(preferences.save(local, error), qPrintable(error));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(file.readAll())
                     .object()
                     .value(QStringLiteral("interface.scalePercent")),
                 QJsonValue{100});
    }

    void portablePreferencesRejectMalformedAndPreserveExternalEdits() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto path = root.filePath(QStringLiteral("settings.json"));
        QFile file{path};
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("{broken"), qint64{7});
        file.close();
        QSettings local{root.filePath(QStringLiteral("local.ini")), QSettings::IniFormat};
        QString error;
        aimora::studio::shell::PortablePreferences malformed{path};
        QVERIFY(!malformed.load(local, error));
        QVERIFY(malformed.save(local, error));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray{"{broken"});
        file.close();
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        const QByteArray original{"{\"extension.preference\":true}"};
        QCOMPARE(file.write(original), qint64{original.size()});
        file.close();
        aimora::studio::shell::PortablePreferences preferences{path};
        QVERIFY(preferences.load(local, error));
        QVERIFY(preferences.save(local, error));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(QJsonDocument::fromJson(file.readAll())
                    .object()
                    .value(QStringLiteral("extension.preference"))
                    .toBool());
        file.close();
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        const QByteArray external{"{\"appearance.theme\":\"dark\"}"};
        QCOMPARE(file.write(external), qint64{external.size()});
        file.close();
        QVERIFY(!preferences.save(local, error));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), external);
    }

    void themeSwitchRefreshesDrawingInkWithoutEditingTheProject() {
        QTemporaryDir root;
        QSettings settings{root.filePath(QStringLiteral("theme.ini")), QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController controller{*qApp, themeSettings};
        controller.setRequestedMode(aimora::studio::themes::ThemeMode::Dark);
        aimora::studio::shell::StudioMainWindow window{controller, settings};
        aimora::studio::protocol::ServiceLaunchConfiguration configuration;
        configuration.program = QCoreApplication::applicationDirPath() +
                                QStringLiteral("/aimora_studio_mock_service") +
#ifdef Q_OS_WIN
                                QStringLiteral(".exe");
#else
                                QString{};
#endif
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        aimora::studio::protocol::ServiceProcess service{configuration};
        service.start();
        QTRY_COMPARE_WITH_TIMEOUT(
            service.state(), aimora::studio::protocol::ServiceProcess::State::Ready, 10000);
        window.bindProjectService(service.client());
        QVERIFY(window.openDrawingProject(root.filePath(QStringLiteral("theme.aimora.yaml"))));
        auto* workspace = window.drawingWorkspace();
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty(), 10000);
        QVERIFY(workspace->executeCommandText(QStringView{u"draw.line"}));
        QVERIFY(workspace->executeCommandText(QStringView{u"0,0"}));
        QVERIFY(workspace->executeCommandText(QStringView{u"40,0"}));
        static_cast<void>(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(!workspace->sceneSurface()->scene()->segments().ids.isEmpty(),
                                 10000);
        QVERIFY(workspace->selectAllDrawingItems());
        const auto selected = workspace->selection().selectedIds();
        const auto edits = workspace->dispatchedCanonicalEditCount();
        QCOMPARE(workspace->sceneSurface()->scene()->styles().first().stroke,
                 aimora::studio::themes::darkThemeTokens().textPrimary);
        controller.setRequestedMode(aimora::studio::themes::ThemeMode::Light);
        QCOMPARE(workspace->sceneSurface()->scene()->styles().first().stroke,
                 aimora::studio::themes::lightThemeTokens().textPrimary);
        QCOMPARE(workspace->selection().selectedIds(), selected);
        QCOMPARE(workspace->dispatchedCanonicalEditCount(), edits);
        controller.setRequestedMode(aimora::studio::themes::ThemeMode::Dark);
        QCOMPARE(workspace->sceneSurface()->scene()->styles().first().stroke,
                 aimora::studio::themes::darkThemeTokens().textPrimary);
    }

    void assistantReviewRequiresOperatorAndCurrentProject() {
        using namespace aimora::studio::protocol;
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto projectPath = root.filePath(QStringLiteral("review-fixture.aimora.yaml"));
        QFile project{projectPath};
        QVERIFY(project.open(QIODevice::WriteOnly));
        project.close();
        QSettings settings{root.filePath(QStringLiteral("save-recovery.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController controller{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{controller, settings};
        ServiceLaunchConfiguration configuration;
        configuration.program = QCoreApplication::applicationDirPath() +
                                QStringLiteral("/aimora_studio_mock_service") +
#ifdef Q_OS_WIN
                                QStringLiteral(".exe");
#else
                                QString{};
#endif
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Ready, 10000);
        auto* client = service.client();
        if (client == nullptr) {
            QFAIL("Missing ready project service client.");
        }
        window.bindProjectService(client);
        window.show();
        QVERIFY(window.openDrawingProject(projectPath));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty(), 10000);
        enum class Choice { Cancel, Expire, Apply, Demand, DeclineLoad, Stale };
        const auto run = [&](Choice choice) {
            const bool load = choice == Choice::Demand || choice == Choice::DeclineLoad;
            bool started = false;
            bool completed = false;
            QString directory;
            QTimer driver;
            int attempts = 0;
            connect(&driver, &QTimer::timeout, &window, [&]() {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (dialog == nullptr)
                    return;
                if (++attempts > 100) {
                    dialog->reject();
                    return;
                }
                if (load && dialog->objectName() == QStringLiteral("feeder.scenario")) {
                    auto* buttons = dialog->findChild<QDialogButtonBox*>();
                    auto* active = dialog->findChild<QLineEdit*>(QStringLiteral("feeder.active"));
                    auto* q = dialog->findChild<QLineEdit*>(QStringLiteral("feeder.reactive"));
                    if (!buttons || !active || !q || active->text() != QStringLiteral("45") ||
                        q->text() != QStringLiteral("18") || !active->isReadOnly() ||
                        !q->isReadOnly())
                        return;
                    auto* submit = buttons->button(QDialogButtonBox::Ok);
                    if (submit && submit->isEnabled()) {
                        completed = true;
                        if (choice == Choice::Demand)
                            submit->click();
                        else
                            dialog->reject();
                    }
                    return;
                }
                auto* start = dialog->findChild<QPushButton*>(QStringLiteral("review.start"));
                auto* apply = dialog->findChild<QPushButton*>(QStringLiteral("review.apply"));
                auto* folder = dialog->findChild<QLineEdit*>(QStringLiteral("review.folder"));
                auto* timeout = dialog->findChild<QTimer*>(QStringLiteral("review.timeout"));
                if (!start || !apply || !folder || !timeout)
                    return;
                if (!started) {
                    started = true;
                    if (load) {
                        auto* box = dialog->findChild<QComboBox*>(QStringLiteral("review.target"));
                        if (!box || box->count() < 2)
                            return;
                        box->setCurrentIndex(1);
                    }
                    start->click();
                    directory = folder->text();
                    if (directory.isEmpty() || apply->isEnabled())
                        return;
                    QFile context{directory + QStringLiteral("/context.json")};
                    if (!context.open(QIODevice::ReadOnly))
                        return;
                    const auto row = QJsonDocument::fromJson(context.readAll()).array();
                    context.close();
                    if (row.at(2).toString() != window.semanticRevision())
                        return;
                    if (choice == Choice::Expire) {
                        timeout->start(1);
                        completed = true;
                        return;
                    }
                    const auto helper = qEnvironmentVariable("AIMORA_TEST_PROPOSAL");
                    if (!helper.isEmpty()) {
#ifdef Q_OS_WIN
                        const auto python = QStringLiteral("python");
#else
                        const auto python = QStringLiteral("python3");
#endif
                        QStringList args{QStringLiteral("-I"), helper, directory};
                        if (load)
                            args << QStringLiteral("demand") << QStringLiteral("45")
                                 << QStringLiteral("18");
                        else
                            args << QStringLiteral("line") << QStringLiteral("0")
                                 << QStringLiteral("0") << QStringLiteral("40")
                                 << QStringLiteral("0");
                        if (QProcess::execute(python, args) != 0)
                            dialog->reject();
                        return;
                    }
                    QJsonArray reply{row.at(0), row.at(1), QStringLiteral("line"), 0, 0, 40, 0};
                    if (load)
                        reply = {row.at(0), row.at(1), QStringLiteral("demand"),
                                 QStringLiteral("45"), QStringLiteral("18")};
                    QFile file{directory + QStringLiteral("/proposal.json")};
                    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
                        return;
                    file.write(QJsonDocument(reply).toJson());
                    return;
                }
                if (!apply->isEnabled())
                    return;
                if (timeout->isActive() || !folder->text().isEmpty())
                    return;
                completed = !load;
                if (choice == Choice::Cancel) {
                    dialog->reject();
                    return;
                }
                if (choice == Choice::Stale)
                    window.bindSemanticEditService(client, QStringLiteral("project.drafting"),
                                                   QStringLiteral("changed"));
                apply->click();
            });
            driver.start(40);
            window.reviewAssistantProposal();
            driver.stop();
            QVERIFY(started);
            QVERIFY(completed);
            QVERIFY(!QFileInfo::exists(directory));
        };
        const auto original = window.semanticRevision();
        run(Choice::Cancel);
        run(Choice::Expire);
        run(Choice::DeclineLoad);
        QCOMPARE(window.semanticRevision(), original);
        QVERIFY(!window.isWindowModified());
        run(Choice::Apply);
        QTRY_VERIFY_WITH_TIMEOUT(window.isWindowModified(), 10000);
        QVERIFY(window.semanticRevision() != original);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified(), 10000);
        run(Choice::Demand);
        QTRY_VERIFY_WITH_TIMEOUT(window.isWindowModified(), 10000);
        QVERIFY(window.saveDrawingProject());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isWindowModified(), 10000);
        run(Choice::Stale);
        QVERIFY(!window.isWindowModified());
        QVERIFY(window.statusBar()->currentMessage().contains(QStringLiteral("changed")));
    }

    void interruptedSaveKeepsTheDrawingAndOffersTheOriginalPath() {
        using namespace aimora::studio::protocol;
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto projectPath = root.filePath(QStringLiteral("project.aimora.yaml"));
        QFile project{projectPath};
        QVERIFY(project.open(QIODevice::WriteOnly));
        project.close();
        QSettings settings{root.filePath(QStringLiteral("save-recovery.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController controller{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{controller, settings};
        ServiceLaunchConfiguration configuration;
        configuration.program = QCoreApplication::applicationDirPath() +
                                QStringLiteral("/aimora_studio_mock_service") +
#ifdef Q_OS_WIN
                                QStringLiteral(".exe");
#else
                                QString{};
#endif
        configuration.allowedRoots = {root.path()};
        configuration.maximumAutomaticRestarts = 0;
        ServiceProcess service{configuration};
        service.start();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Ready, 10000);
        auto* client = service.client();
        if (client == nullptr) {
            QFAIL("Missing ready project service client.");
        }
        window.bindProjectService(client);
        window.show();
        QVERIFY(window.openDrawingProject(projectPath));
        QTRY_VERIFY_WITH_TIMEOUT(!window.semanticRevision().isEmpty(), 10000);
        auto* workspace = window.drawingWorkspace();
        QVERIFY(workspace->executeCommandText(QStringView{u"draw.line"}));
        QVERIFY(workspace->executeCommandText(QStringView{u"0,0"}));
        QVERIFY(workspace->executeCommandText(QStringView{u"40,0"}));
        static_cast<void>(workspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.isWindowModified(), 10000);
        const auto scene = workspace->sceneSurface()->scene();

        QVERIFY(window.saveDrawingProject());
        client->close();

        auto* recovery = window.findChild<QMessageBox*>();
        if (recovery == nullptr) {
            QFAIL("Save recovery dialog was not shown.");
        }
        const auto canonicalPath = QFileInfo{projectPath}.canonicalFilePath();
        QVERIFY(recovery->informativeText().contains(canonicalPath));
        QVERIFY(recovery->informativeText().contains(QStringLiteral("separate Studio window")));
        QVERIFY(window.isWindowModified());
        QCOMPARE(workspace->sceneSurface()->scene(), scene);
        auto buttons = recovery->buttons();
        auto copyPath = std::find_if(buttons.begin(), buttons.end(), [](const auto* button) {
            return button->text() == QStringLiteral("Copy File Path");
        });
        if (copyPath == buttons.end()) {
            QFAIL("Save recovery is missing the Copy File Path action.");
        }
        (*copyPath)->click();
        QCOMPARE(QApplication::clipboard()->text(), canonicalPath);
        QVERIFY(window.isWindowModified());
        QCOMPARE(workspace->sceneSurface()->scene(), scene);
    }

    void quickPlacementHoldsAnchorAndRespectsCadInput() {
        using namespace aimora::studio;
        shell::DrawingWorkspace workspace;
        workspace.resize(640, 480);
        workspace.show();
        QCoreApplication::processEvents();
        auto* surface = workspace.interactionSurface();
        const auto id = QStringLiteral("breaker");
        QString seed;
        QString input;
        QVector<commands::CanonicalEditRequest> edits;
        workspace.setCanonicalEditHandler([&](const auto& edit) {
            edits.append(edit);
            return true;
        });
        workspace.setCanonicalEditConfirmationRequired(true);
        workspace.setCommandInputHandler([&](const QString& text) { input = text; });
        workspace.setQuickInsertHandler([&](const QPoint&, const QString& text) { seed = text; });
        workspace.setEquipmentContext({{id, QJsonObject{{QStringLiteral("available"), true}}}});
        const QPointF target{23, 37};
        workspace.setElectricalPortSnaps({{1,
                                           target,
                                           commands::SnapKind::ElectricalPort,
                                           QStringLiteral("pin.in"),
                                           QStringLiteral("Q1 · incoming"),
                                           true,
                                           false}});
        const auto anchor =
            workspace.precisionViewport().pixelPoint(target, surface->size()).toPoint();
        QTest::mouseMove(surface, anchor);
        QTest::keyClicks(surface, QStringLiteral("b"));
        QCOMPARE(seed, QStringLiteral("b"));
        QVERIFY(input.isEmpty());
        QTest::mouseMove(surface, anchor + QPoint{110, 70});
        workspace.closeQuickInsert();
        QVERIFY(workspace.placeQuickEquipment(id, false));
        QCOMPARE(edits.size(), 1);
        QCOMPARE(edits.first().points.first(), target);
        QVERIFY(edits.first().attributes.value(QStringLiteral("snap_terminal")).toBool());
        auto* repeat =
            surface->findChild<QPushButton*>(QStringLiteral("aimora.canvas.repeatEquipment"));
        QVERIFY(repeat && !repeat->isVisible());
        workspace.resolveCanonicalEdit(true);
        QVERIFY(repeat->isVisible());
        QTest::mouseClick(repeat, Qt::LeftButton);
        QTest::keyClick(surface, Qt::Key_Escape);
        QCOMPARE(edits.size(), 1);
        QTest::keyClick(surface, Qt::Key_Return, Qt::ShiftModifier);
        QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, anchor + QPoint{100, 0});
        QCOMPARE(edits.size(), 2);
        QCOMPARE(edits.last().attributes.value(QStringLiteral("catalog_id")).toString(), id);
        workspace.resolveCanonicalEdit(true);
        QVERIFY(workspace.executeCommandText(QStringView{u"draw.line"}));
        QTest::keyClicks(surface, QStringLiteral("x"));
        QCOMPARE(input, QStringLiteral("x"));
        QCOMPARE(seed, QStringLiteral("b"));
        QVERIFY(!workspace.quickInsert(anchor));
        workspace.setEquipmentContext({});
        QVERIFY(!repeat->isVisible());
    }

    void equipmentBrowserPreservesDesignatorsAndExposesModelIdentity() {
        QTreeWidget tree;
        tree.resize(256, 200);
        const auto row = [](const QString& id, const QString& model, const QString& name = {}) {
            return QJsonObject{{QStringLiteral("owner_id"), id},
                               {QStringLiteral("model"), model},
                               {QStringLiteral("name"), name.isEmpty() ? id : name}};
        };
        const QJsonArray rows{
            row(QStringLiteral("device.source"), QStringLiteral("asset.step_voltage_source")),
            row(QStringLiteral("device.series"), QStringLiteral("asset.series_rl_branch")),
            row(QStringLiteral("device.capacitor"), QStringLiteral("asset.shunt_capacitor")),
            row(QStringLiteral("device.cable"),
                QStringLiteral("asset.cable"),
                QStringLiteral("W1"))};
        aimora::studio::shell::populateEquipmentBrowser(tree, rows);
        tree.show();
        QCoreApplication::processEvents();
        const QStringList names{QStringLiteral("Step voltage source"),
                                QStringLiteral("Series R–L branch"),
                                QStringLiteral("Shunt capacitor"),
                                QStringLiteral("W1")};
        QCOMPARE(tree.topLevelItemCount(), 4);
        QCOMPARE(tree.columnCount(), 1);
        for (int i = 0; i < tree.topLevelItemCount(); ++i) {
            auto* item = tree.topLevelItem(i);
            QCOMPARE(item->text(0), names.at(i));
            QVERIFY(tree.fontMetrics().horizontalAdvance(item->text(0)) <
                    tree.visualItemRect(item).width());
            const auto source = rows.at(i).toObject();
            const auto id = source.value(QStringLiteral("owner_id")).toString();
            QCOMPARE(item->data(0, Qt::UserRole).toString(), id);
            QVERIFY(item->toolTip(0).contains(id));
            QVERIFY(item->toolTip(0).contains(source.value(QStringLiteral("model")).toString()));
        }
        tree.setCurrentItem(tree.topLevelItem(1));
        QSignalSpy changed{&tree, &QTreeWidget::currentItemChanged};
        aimora::studio::shell::populateEquipmentBrowser(tree, {});
        QCOMPARE(changed.count(), 0);
        QCOMPARE(tree.topLevelItemCount(), 0);
    }

    void dxfHelpDescribesEditableModelSpace() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QSettings settings{directory.filePath(QStringLiteral("exchange.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController controller{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{controller, settings};
        auto* action = window.commandAction(QStringView{u"file.export-dxf"});
        QVERIFY(action != nullptr);
        const auto tip = action->statusTip();
        for (auto term : {u"model-space",
                          u"lines",
                          u"polylines",
                          u"circles",
                          u"arcs",
                          u"ellipses",
                          u"single-line ASCII labels",
                          u"Electrical networks are excluded"}) {
            QVERIFY(tip.contains(QStringView{term}));
        }
    }

    void connectedPathIsThePrimaryDrawingAction() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QSettings settings{directory.filePath(QStringLiteral("connected-path.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController controller{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{controller, settings};
        auto* path = window.commandAction(QStringView{u"draw.polyline"});
        auto* segment = window.commandAction(QStringView{u"draw.line"});
        auto* join = window.commandAction(QStringView{u"modify.join_lines"});
        QVERIFY(path != nullptr);
        QVERIFY(segment != nullptr);
        if (join == nullptr) {
            QFAIL("Missing required test object: join");
        }
        QVERIFY(path != segment);
        QMenu* drawingMenu = nullptr;
        for (auto* object : path->associatedObjects()) {
            if (auto* candidate = qobject_cast<QMenu*>(object)) {
                drawingMenu = candidate;
                break;
            }
        }
        if (drawingMenu == nullptr) {
            QFAIL("Missing required test object: drawingMenu");
        }
        const auto actions = drawingMenu->actions();
        QVERIFY(actions.contains(segment));
        QVERIFY(actions.indexOf(path) < actions.indexOf(segment));
        QVERIFY(path->text().contains(QStringLiteral("Connected")));
        QVERIFY(segment->text().contains(QStringLiteral("Independent")));
        QVERIFY(!join->statusTip().isEmpty());
    }
    void commandCompletionPreservesTypingAndCoordinates() {
        QLineEdit editor;
        QSignalSpy submitted{&editor, &QLineEdit::returnPressed};
        aimora::studio::shell::CommandCompletion completion{editor, []() {
                                                                return QStringList{
                                                                    QStringLiteral("move"),
                                                                    QStringLiteral("modify.move"),
                                                                    QStringLiteral("line"),
                                                                    QStringLiteral("copy")};
                                                            }};
        editor.show();
        editor.setFocus();
        QTest::keyClicks(&editor, QStringLiteral("mo"));
        QCOMPARE(editor.text().left(2), QStringLiteral("mo"));
        QCOMPARE(editor.selectionStart(), 2);
        auto* completer = editor.findChild<QCompleter*>(QStringLiteral("aimora.command-completer"));
        QVERIFY(completer != nullptr);
        QCOMPARE(completer->completionCount(), 2);
        QCOMPARE(completer->completionMode(), QCompleter::InlineCompletion);
        QVERIFY(completer->popup() == nullptr || !completer->popup()->isVisible());
        const QString firstSuggestion = editor.text();
        QTest::keyClick(&editor, Qt::Key_Tab);
        QVERIFY(editor.text() != firstSuggestion);
        QCOMPARE(editor.text().left(2), QStringLiteral("mo"));
        QTest::keyClick(&editor, Qt::Key_Backtab);
        QCOMPARE(editor.text(), firstSuggestion);
        QTest::keyClick(&editor, Qt::Key_Escape);
        QCOMPARE(editor.text(), QStringLiteral("mo"));
        QTest::keyClicks(&editor, QStringLiteral("ve"));
        QCOMPARE(editor.text(), QStringLiteral("move"));
        QCOMPARE(submitted.size(), qsizetype{0});
        QTest::keyClick(&editor, Qt::Key_Return);
        QCOMPARE(submitted.size(), qsizetype{1});
        editor.clear();
        QTest::keyClicks(&editor, QStringLiteral("@12.5,-3"));
        QCOMPARE(editor.text(), QStringLiteral("@12.5,-3"));
        QVERIFY(completer->popup() == nullptr || !completer->popup()->isVisible());
        editor.clear();
        QTest::keyClicks(&editor, QStringLiteral("12<45"));
        QCOMPARE(editor.text(), QStringLiteral("12<45"));
        QVERIFY(completer->popup() == nullptr || !completer->popup()->isVisible());
        editor.clear();
        QTest::keyClicks(&editor, QStringLiteral("MO"));
        QCOMPARE(editor.text().left(2), QStringLiteral("MO"));
        QCOMPARE(editor.selectionStart(), 2);
        QTest::keyClick(&editor, Qt::Key_Backspace);
        QCOMPARE(editor.text().left(1), QStringLiteral("M"));
        QCOMPARE(editor.selectionStart(), 1);
        QTest::keyClick(&editor, Qt::Key_Backspace);
        QVERIFY(editor.text().isEmpty());
        editor.setText(QStringLiteral("@12.5,-3"));
        editor.setSelection(6, 2);
        QTest::keyClick(&editor, Qt::Key_Escape);
        QCOMPARE(editor.text(), QStringLiteral("@12.5,-3"));
    }

    void commandCompletionPreservesInputMethodComposition() {
        QLineEdit editor;
        QSignalSpy submitted{&editor, &QLineEdit::returnPressed};
        aimora::studio::shell::CommandCompletion completion{
            editor,
            []() { return QStringList{QStringLiteral("move"), QStringLiteral("modify.move")}; }};
        editor.show();
        editor.setFocus();
        QTest::keyClicks(&editor, QStringLiteral("m"));
        QCOMPARE(editor.selectionStart(), 1);
        QInputMethodEvent preedit{QStringLiteral("ov"), {}};
        QApplication::sendEvent(&editor, &preedit);
        QCOMPARE(editor.text(), QStringLiteral("m"));
        QVERIFY(!editor.hasSelectedText());
        QInputMethodEvent commit;
        commit.setCommitString(QStringLiteral("ov"));
        QApplication::sendEvent(&editor, &commit);
        QCOMPARE(editor.text(), QStringLiteral("move"));
        QCOMPARE(editor.selectionStart(), 3);
        QTest::keyClicks(&editor, QStringLiteral("e"));
        QCOMPARE(editor.text(), QStringLiteral("move"));
        QVERIFY(!editor.hasSelectedText());
        QCOMPARE(submitted.size(), qsizetype{0});
        QTest::keyClick(&editor, Qt::Key_Return);
        QCOMPARE(submitted.size(), qsizetype{1});
    }

    void commandCompletionPrefersReadableConfiguredAliasExpansion() {
        QLineEdit editor;
        QString preferred = QStringLiteral("move");
        aimora::studio::shell::CommandCompletion completion{
            editor,
            []() {
                return QStringList{QStringLiteral("m"),
                                   QStringLiteral("measure"),
                                   QStringLiteral("move"),
                                   QStringLiteral("modify.move")};
            },
            [&preferred](const QString&) { return preferred; }};
        editor.show();
        editor.setFocus();
        QTest::keyClicks(&editor, QStringLiteral("M"));
        QCOMPARE(editor.text(), QStringLiteral("Move"));
        QCOMPARE(editor.selectionStart(), 1);
        QTest::keyClick(&editor, Qt::Key_Escape);
        QCOMPARE(editor.text(), QStringLiteral("M"));
        editor.clear();
        preferred = QStringLiteral("measure");
        QTest::keyClicks(&editor, QStringLiteral("m"));
        QCOMPARE(editor.text(), QStringLiteral("measure"));
        QCOMPARE(editor.selectionStart(), 1);
        editor.clear();
        QTest::keyClicks(&editor, QStringLiteral("mo"));
        QCOMPARE(editor.text(), QStringLiteral("move"));
        QCOMPARE(editor.selectionStart(), 2);
    }

    void interactionAccentsRemainVisibleInBothThemes() {
        using namespace aimora::studio::themes;
        for (const auto& tokens : {lightThemeTokens(), darkThemeTokens()}) {
            QVERIFY(contrastRatio(tokens.accent, tokens.canvas) >= 3.0);
            QVERIFY(contrastRatio(tokens.focus, tokens.canvas) >= 3.0);
            QVERIFY(contrastRatio(tokens.textPrimary, tokens.canvas) >= 4.5);
        }
    }

    void directObjectDragPreservesSelectionAndCommitsOnRelease() {
        using namespace aimora::studio::canvas;
        SceneDocument document;
        document.styles.append(SceneStyle{});
        for (quint64 id : {quint64{17}, quint64{18}}) {
            PrimitiveVector line;
            line.id = id;
            line.kind = PrimitiveKind::Line;
            const qreal y = id == 17 ? -10.0 : 50.0;
            line.points = {{-40.0, y}, {40.0, y}};
            document.primitives.append(line);
        }
        const auto compiled = RetainedSceneCompiler{}.compile(document);
        QVERIFY(compiled.succeeded());
        aimora::studio::shell::DrawingWorkspace workspace;
        workspace.resize(640, 400);
        workspace.setScene(compiled.scene);
        workspace.setGridSnapEnabled(false);
        workspace.setObjectSnapEnabled(false);
        QVector<aimora::studio::commands::CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&](const auto& request) {
            requests.append(request);
            return true;
        });
        workspace.show();
        QCoreApplication::processEvents();
        QVERIFY(workspace.selectAllDrawingItems());
        QCOMPARE(workspace.selection().size(), qsizetype{2});
        QWidget* surface = workspace.interactionSurface();
        const auto pixel = [&](QPointF point) {
            const auto& viewport = workspace.precisionViewport();
            return (QPointF{surface->width() / 2.0, surface->height() / 2.0} +
                    (point - viewport.center) * viewport.zoom)
                .toPoint();
        };
        const QPoint start = pixel({-20.0, -10.0});
        const QPoint finish = pixel({0.0, 20.0});
        QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, start);
        QVERIFY(requests.isEmpty());
        QCOMPARE(workspace.selection().size(), qsizetype{2});
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(surface, finish);
        QVERIFY(requests.isEmpty());
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, finish);
        QCOMPARE(requests.size(), qsizetype{1});
        document.primitives.removeLast();
        const auto singleLine = RetainedSceneCompiler{}.compile(document);
        QVERIFY(singleLine.succeeded());
        workspace.setScene(singleLine.scene);
        QVERIFY(workspace.selectAllDrawingItems());
        const QPoint endpoint = pixel({-40.0, -10.0});
        const QPoint reshaped = pixel({-60.0, -30.0});
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, endpoint);
        QTest::mouseMove(surface, reshaped);
        QCOMPARE(requests.size(), qsizetype{1});
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, reshaped);
        QCOMPARE(requests.size(), qsizetype{2});
        QCOMPARE(requests.back().attributes.value(QStringLiteral("endpoint_index")).toString(),
                 QStringLiteral("1"));
        QCOMPARE(requests.back().selectedItemIds.size(), qsizetype{1});
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, finish);
        QCOMPARE(requests.size(), qsizetype{3});
        QVERIFY(!requests.back().attributes.contains(QStringLiteral("endpoint_index")));
        QCOMPARE(requests.front().commandId, QStringLiteral("modify.move"));
        QCOMPARE(requests.front().selectedItemIds.size(), qsizetype{2});
        QCOMPARE(requests.front().points.size(), qsizetype{2});
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(surface, finish);
        QTest::keyClick(surface, Qt::Key_Escape);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, finish);
        QCOMPARE(requests.size(), qsizetype{3});
    }

    void compactWindowButtonsChangeWindowState() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QSettings settings{root.filePath(QStringLiteral("window.ini")), QSettings::IniFormat};
        QMainWindow window;
        aimora::studio::shell::CompactWindowChrome chrome{window, settings};
        window.resize(800, 500);
        window.menuBar()->addMenu(QStringLiteral("File"));
        window.show();
        QCoreApplication::processEvents();
        auto* maximize = window.findChild<QToolButton*>(QStringLiteral("window.maximize"));
        auto* minimize = window.findChild<QToolButton*>(QStringLiteral("window.minimize"));
        auto* close = window.findChild<QToolButton*>(QStringLiteral("window.close"));
        QVERIFY(maximize != nullptr && minimize != nullptr && close != nullptr);
        QTest::mouseClick(maximize, Qt::LeftButton);
        QTRY_VERIFY(window.isMaximized());
        QTest::mouseClick(maximize, Qt::LeftButton);
        QTRY_VERIFY(!window.isMaximized());
        QTest::mouseClick(minimize, Qt::LeftButton);
        QTRY_VERIFY(window.isMinimized());
        window.showNormal();
        QTRY_VERIFY(!window.isMinimized());
        QTest::mouseClick(close, Qt::LeftButton);
        QTRY_VERIFY(!window.isVisible());
    }

    void compactChromeKeepsMenusAndControlsTogether() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QSettings settings{root.filePath(QStringLiteral("chrome.ini")), QSettings::IniFormat};
        QMainWindow window;
        aimora::studio::shell::CompactWindowChrome chrome{window, settings};
        window.menuBar()->addMenu(QStringLiteral("File"));
        QVERIFY(window.windowFlags().testFlag(Qt::FramelessWindowHint));
        QWidget* controls = window.findChild<QWidget*>(QStringLiteral("aimora.window-controls"));
        QVERIFY(controls != nullptr);
        const bool defaultLeft =
            aimora::studio::shell::CompactWindowChrome::defaultControlsSide() == QStringLiteral(
                "left");
        QCOMPARE(window.menuBar()->cornerWidget(defaultLeft ? Qt::TopLeftCorner :
            Qt::TopRightCorner),
                 controls);
        chrome.applySide(QStringLiteral("left"));
        QCOMPARE(window.menuBar()->cornerWidget(Qt::TopLeftCorner), controls);
        QCOMPARE(settings.value(QStringLiteral("interface/windowControlsSide")).toString(),
                 QStringLiteral("left"));
        for (const auto* button : controls->findChildren<QToolButton*>()) {
            QVERIFY(!button->accessibleName().isEmpty());
            QCOMPARE(button->focusPolicy(), Qt::StrongFocus);
        }
        QCOMPARE(controls->findChildren<QToolButton*>().size(), qsizetype{3});
    }

    void interfaceScaleChangesWidgetTextWithoutChangingDrawingCoordinates() {
        const QFont originalFont = qApp->font();
        const QString originalStyle = qApp->styleSheet();
        const QVariant originalBase = qApp->property("aimoraInterfaceBaseFont");
        const QVariant originalScale = qApp->property("aimoraInterfaceScale");
        const auto restore = qScopeGuard([=]() {
            qApp->setFont(originalFont);
            qApp->setStyleSheet(originalStyle);
            qApp->setProperty("aimoraInterfaceBaseFont", originalBase);
            qApp->setProperty("aimoraInterfaceScale", originalScale);
        });
        qApp->setProperty("aimoraInterfaceBaseFont", QVariant{});
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QSettings settings{root.filePath(QStringLiteral("widget-scale.ini")), QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController themeController{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{themeController, settings};
        window.show();
        auto* editor = window.findChild<QLineEdit*>(QStringLiteral("aimora.command-line"));
        QVERIFY(editor != nullptr);
        auto* workspace = window.drawingWorkspace();
        QVERIFY(workspace != nullptr);
        aimora::studio::shell::setInterfaceScale(*qApp, settings, 100);
        QCoreApplication::processEvents();
        const QPointF center = workspace->precisionViewport().center;
        const qreal zoom = workspace->precisionViewport().zoom;
        const QString label = QStringLiteral("Drawing command");
        const int menuWidth = QFontMetrics{window.menuBar()->font()}.horizontalAdvance(label);
        const int inputWidth = QFontMetrics{editor->font()}.horizontalAdvance(label);
        for (int scale : {150, 75, 100}) {
            aimora::studio::shell::setInterfaceScale(*qApp, settings, scale);
            QCoreApplication::processEvents();
            const int scaledMenu = QFontMetrics{window.menuBar()->font()}.horizontalAdvance(label);
            const int scaledInput = QFontMetrics{editor->font()}.horizontalAdvance(label);
            if (scale > 100) {
                QVERIFY(scaledMenu > menuWidth);
                QVERIFY(scaledInput > inputWidth);
            } else if (scale < 100) {
                QVERIFY(scaledMenu < menuWidth);
                QVERIFY(scaledInput < inputWidth);
            } else {
                QCOMPARE(scaledMenu, menuWidth);
                QCOMPARE(scaledInput, inputWidth);
            }
            QCOMPARE(workspace->precisionViewport().center, center);
            QCOMPARE(workspace->precisionViewport().zoom, zoom);
            QCOMPARE(settings.value(QStringLiteral("interface/scalePercent")).toInt(), scale);
            themeController.setRequestedMode(scale == 75 ? aimora::studio::themes::ThemeMode::Light
                                                         : aimora::studio::themes::ThemeMode::Dark);
            QCoreApplication::processEvents();
            QCOMPARE(QFontMetrics{window.menuBar()->font()}.horizontalAdvance(label), scaledMenu);
            QCOMPARE(QFontMetrics{editor->font()}.horizontalAdvance(label), scaledInput);
            QCOMPARE(workspace->precisionViewport().center, center);
            QCOMPARE(workspace->precisionViewport().zoom, zoom);
        }
    }

    void interfaceScaleIsBoundedPersistentAndNonCumulative() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QSettings settings{root.filePath(QStringLiteral("scale.ini")), QSettings::IniFormat};
        const QFont original = qApp->font();
        const QVariant originalBase = qApp->property("aimoraInterfaceBaseFont");
        const QVariant originalScale = qApp->property("aimoraInterfaceScale");
        const auto restore = qScopeGuard([&]() {
            qApp->setFont(original);
            qApp->setProperty("aimoraInterfaceBaseFont", originalBase);
            qApp->setProperty("aimoraInterfaceScale", originalScale);
        });
        qApp->setProperty("aimoraInterfaceBaseFont", original);
        aimora::studio::shell::setInterfaceScale(*qApp, settings, 150);
        const QFont enlarged = qApp->font();
        aimora::studio::shell::setInterfaceScale(*qApp, settings, 150);
        QCOMPARE(qApp->font(), enlarged);
        QCOMPARE(settings.value(QStringLiteral("interface/scalePercent")).toInt(), 150);
        aimora::studio::shell::setInterfaceScale(*qApp, settings, 500);
        QCOMPARE(qApp->property("aimoraInterfaceScale").toInt(), 200);
        aimora::studio::shell::setInterfaceScale(*qApp, settings, 10);
        QCOMPARE(qApp->property("aimoraInterfaceScale").toInt(), 75);
        aimora::studio::shell::setInterfaceScale(*qApp, settings, 100);
        QCOMPARE(qApp->font(), original);
    }

    void shortcutFocusPreservesFirstCharacterAndExplicitSelection() {
        QLineEdit editor;
        aimora::studio::shell::CommandInputFocus focus{editor};
        editor.setText(QStringLiteral("m"));
        editor.selectAll();
        QFocusEvent focusEvent{QEvent::FocusIn, Qt::ShortcutFocusReason};
        QCoreApplication::sendEvent(&editor, &focusEvent);
        QTest::keyClicks(&editor, QStringLiteral("ove"));
        QCOMPARE(editor.text(), QStringLiteral("move"));
        editor.selectAll();
        QTest::keyClicks(&editor, QStringLiteral("line"));
        QCOMPARE(editor.text(), QStringLiteral("line"));
        editor.setProperty("aimoraInputRejected", true);
        editor.selectAll();
        QCoreApplication::sendEvent(&editor, &focusEvent);
        QCoreApplication::processEvents();
        QCOMPARE(editor.selectedText(), QStringLiteral("line"));
    }

    void appearanceKeyboardErrorsRemainAccessibleAndEditable() {
        bool controlsNamed = false;
        bool tabNavigation = false;
        bool errorAnnounced = false;
        bool rejectedInputRetained = false;
        QTimer::singleShot(0, [&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (dialog == nullptr) {
                return;
            }
            auto* color = dialog->findChild<QLineEdit*>(QStringLiteral("strokeColor"));
            auto* size = dialog->findChild<QLineEdit*>(QStringLiteral("fontPointSize"));
            auto* error = dialog->findChild<QLabel*>(QStringLiteral("appearanceInputError"));
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (color == nullptr || size == nullptr || error == nullptr || buttons == nullptr) {
                dialog->reject();
                return;
            }
            controlsNamed = !dialog->accessibleName().isEmpty();
            controlsNamed = controlsNamed && !color->accessibleName().isEmpty() &&
                            !size->accessibleName().isEmpty();
            dialog->activateWindow();
            QCoreApplication::processEvents();
            color->setFocus();
            QTest::keyClick(color, Qt::Key_Tab);
            auto* nextField = dialog->focusWidget();
            tabNavigation = nextField != nullptr && nextField != color;
            if (nextField != nullptr) {
                QTest::keyClick(nextField, Qt::Key_Tab, Qt::ShiftModifier);
            }
            tabNavigation = tabNavigation && color->hasFocus();
            size->setFocus();
            QTest::keyClicks(size, QStringLiteral("-1"));
            QTest::keyClick(size, Qt::Key_Return);
            auto* accessibleError = QAccessible::queryAccessibleInterface(error);
            errorAnnounced = error->isVisible() && accessibleError != nullptr &&
                             !accessibleError->text(QAccessible::Description).isEmpty();
            rejectedInputRetained = size->hasFocus() && size->text() == QStringLiteral("-1") &&
                                    size->selectedText() == QStringLiteral("-1");
            QTest::keyClicks(size, QStringLiteral("22"));
            QTest::keyClick(size, Qt::Key_Return);
        });
        const auto result = aimora::studio::shell::promptDrawingAppearance(nullptr);
        QVERIFY(controlsNamed);
        QVERIFY(tabNavigation);
        QVERIFY(errorAnnounced);
        QVERIFY(rejectedInputRetained);
        QVERIFY(result.has_value());
        QCOMPARE(result->value(QStringLiteral("font_point_size")).toString(), QStringLiteral("22"));
    }

    void decodesHashPinnedSemanticSymbolInstances() {
        const QJsonObject line{
            {QStringLiteral("id"), QStringLiteral("9001")},
            {QStringLiteral("kind"), QStringLiteral("line")},
            {QStringLiteral("points"), QJsonArray{QJsonArray{-10, 0}, QJsonArray{10, 0}}},
            {QStringLiteral("radii"), QJsonArray{}},
            {QStringLiteral("angles"), QJsonArray{}},
            {QStringLiteral("stroke_color"), QStringLiteral("#1b2630")},
            {QStringLiteral("fill_color"), QStringLiteral("#00000000")},
            {QStringLiteral("stroke_width"), 1.0}};
        const QJsonObject circle{
            {QStringLiteral("id"), QStringLiteral("9002")},
            {QStringLiteral("kind"), QStringLiteral("circle")},
            {QStringLiteral("points"), QJsonArray{QJsonValue{QJsonArray{-3, 0}}}},
            {QStringLiteral("radii"), QJsonArray{5}},
            {QStringLiteral("angles"), QJsonArray{}},
            {QStringLiteral("stroke_color"), QStringLiteral("#1b2630")},
            {QStringLiteral("fill_color"), QStringLiteral("#00000000")},
            {QStringLiteral("stroke_width"), 1.0}};
        const QJsonObject geometry{
            {QStringLiteral("geometry_id"), QStringLiteral("456")},
            {QStringLiteral("symbol_id"), QStringLiteral("transformer.two_winding")},
            {QStringLiteral("content_sha256"),
             QStringLiteral("d194ded22c53647033bf236493c41908e554ae404ecf09784233225c59f49552")},
            {QStringLiteral("primitives"), QJsonArray{line, circle}}};
        const QJsonObject instance{
            {QStringLiteral("item_id"), QStringLiteral("123")},
            {QStringLiteral("owner_id"), QStringLiteral("asset.transformer")},
            {QStringLiteral("projection_id"), QStringLiteral("drawing.projection.transformer")},
            {QStringLiteral("geometry_id"), QStringLiteral("456")},
            {QStringLiteral("transform"), QJsonArray{0, 1.5, -1.5, 0, 25, 40}}};
        const QJsonObject payload{{QStringLiteral("items"), QJsonArray{}},
                                  {QStringLiteral("unsupported_owner_ids"), QJsonArray{}},
                                  {QStringLiteral("symbol_geometries"), QJsonArray{geometry}},
                                  {QStringLiteral("symbol_instances"), QJsonArray{instance}}};
        const QJsonObject legend{
            {QStringLiteral("rules"), oneRow(QJsonArray{0, 10, 90, 10, 0.35})},
            {QStringLiteral("cells"),
             QJsonArray{QJsonObject{{QStringLiteral("rect"), QJsonArray{0, 10, 90, 70}},
                                    {QStringLiteral("text"), QString{}}}}},
            {QStringLiteral("key"), payload}};
        const QJsonObject paper{{QStringLiteral("item_id"), QStringLiteral("12")},
                                {QStringLiteral("width"), 100},
                                {QStringLiteral("height"), 100},
                                {QStringLiteral("viewports"), QJsonArray{}},
                                {QStringLiteral("index"), legend}};
        const auto illustrated = aimora::studio::shell::decodeDrawingScene(
            {{QStringLiteral("items"), QJsonArray{}},
             {QStringLiteral("unsupported_owner_ids"), QJsonArray{}},
             {QStringLiteral("paper"), paper}},
            Qt::black);
        QVERIFY2(illustrated.scene, qPrintable(illustrated.error));
        QVERIFY(illustrated.indexWarning.isEmpty());
        QVERIFY(illustrated.ownerIds.isEmpty());
        QCOMPARE(illustrated.scene->spatialIndex().recordCount(), 0);
        const auto& sample = illustrated.scene->page()->viewports.first().model;
        QCOMPARE(sample->symbolInstances().size(), 1);
        QCOMPARE(sample->symbolGeometries().first().key, quint64{456});
        for (const double x : {89.0, 150.0}) {
            auto moved = instance;
            moved.insert(QStringLiteral("transform"), QJsonArray{0, 1.5, -1.5, 0, x, 40});
            auto key = payload;
            key.insert(QStringLiteral("symbol_instances"), QJsonArray{moved});
            auto index = legend;
            index.insert(QStringLiteral("key"), key);
            auto sheet = paper;
            sheet.insert(QStringLiteral("index"), index);
            const auto clipped = aimora::studio::shell::decodePlotScene(
                {{QStringLiteral("items"), QJsonArray{}},
                 {QStringLiteral("unsupported_owner_ids"), QJsonArray{}},
                 {QStringLiteral("paper"), sheet}});
            QVERIFY2(clipped.scene, qPrintable(clipped.error));
            QVERIFY(!clipped.indexWarning.isEmpty());
            QVERIFY(clipped.ownerIds.isEmpty());
        }
        using namespace aimora::studio::themes;
        for (const auto& theme : {lightThemeTokens(), darkThemeTokens()}) {
            const auto themed = aimora::studio::shell::decodeDrawingScene(
                payload, theme.textPrimary, false, theme.canvas);
            QVERIFY2(themed.scene != nullptr, qPrintable(themed.error));
            const auto& segments = themed.scene->symbolGeometries().first().detail;
            const auto& stroke = themed.scene->styles()[segments.styleIndices.first()].stroke;
            QVERIFY(contrastRatio(stroke, theme.canvas) >= 3.0);
            const QColor original{QStringLiteral("#1b2630")};
            QCOMPARE(stroke,
                     contrastRatio(original, theme.canvas) >= 3.0 ? original : theme.textPrimary);
        }
        const auto decoded = aimora::studio::shell::decodeDrawingScene(payload, Qt::black);
        QVERIFY2(decoded.scene != nullptr, qPrintable(decoded.error));
        QCOMPARE(decoded.scene->symbolGeometries().size(), 1);
        QCOMPARE(decoded.scene->symbolInstances().size(), 1);
        QCOMPARE(decoded.scene->symbolGeometries().first().detailIndex.recordCount(), 129);
        QCOMPARE(decoded.ownerIds.value(123), QStringLiteral("asset.transformer"));
        QCOMPARE(decoded.unsupportedOwnerIds.size(), 0);
        QVERIFY(decoded.scene->symbolInstances().first().transform.isInvertible());
        QCOMPARE(decoded.scene->symbolInstances().first().transform.map(QPointF{0, 0}),
                 (QPointF{25, 40}));

        using namespace aimora::studio;
        for (const int route : {41, 234}) {
            auto overlap = payload;
            overlap.insert(
                QStringLiteral("items"),
                QJsonArray{QJsonObject{{QStringLiteral("item_id"), QString::number(route)},
                                       {QStringLiteral("owner_id"), QStringLiteral("route.first")},
                                       {QStringLiteral("kind"), QStringLiteral("line")},
                                       {QStringLiteral("points"),
                                        QJsonArray{QJsonArray{-80, 40}, QJsonArray{80, 40}}}}});
            const auto joined = shell::decodeDrawingScene(overlap, Qt::black);
            QVERIFY2(joined.scene, qPrintable(joined.error));
            shell::DrawingWorkspace workspace;
            workspace.resize(640, 480);
            workspace.show();
            QCoreApplication::processEvents();
            workspace.setScene(joined.scene);
            workspace.setSemanticItemIds(joined.ownerIds);
            const QPointF terminal{25, 55};
            workspace.setElectricalPortSnaps({{123,
                                               terminal,
                                               commands::SnapKind::ElectricalPort,
                                               QStringLiteral("pin.in"),
                                               QStringLiteral("T1 · incoming"),
                                               true,
                                               false}});
            auto* surface = workspace.interactionSurface();
            QVector<commands::CanonicalEditRequest> edits;
            workspace.setCanonicalEditHandler([&](const auto& edit) {
                edits.append(edit);
                return true;
            });
            workspace.setCanonicalEditConfirmationRequired(false);
            workspace.setGridSnapEnabled(false);
            const auto pixel = [&](QPointF world) {
                return workspace.precisionViewport().pixelPoint(world, surface->size()).toPoint();
            };
            for (const bool fit : {false, true}) {
                if (fit)
                    QVERIFY(workspace.zoomToExtents());
                const auto center = pixel({25, 40});
                QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, QPoint{30, 80});
                QCOMPARE(workspace.selection().size(), 0);
                QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, pixel({-10, 40}));
                QVERIFY(workspace.selection().contains(static_cast<quint64>(route)));
                QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, center);
                QVERIFY(workspace.selection().contains(123));
                const auto zoom = workspace.precisionViewport().zoom;
                QTest::mouseMove(surface, center + QPoint(48, 0));
                QTest::mouseRelease(
                    surface, Qt::LeftButton, Qt::NoModifier, center + QPoint(48, 0));
                QCOMPARE(workspace.selection().size(), 1);
                QVERIFY(workspace.selection().contains(123));
                QCOMPARE(edits.size(), 1);
                QCOMPARE(edits.last().commandId, QStringLiteral("modify.move"));
                QCOMPARE(edits.takeLast().semanticIds,
                         QStringList{QStringLiteral("asset.transformer")});
                const auto corner =
                    pixel(joined.scene->symbolInstances().first().bounds.topRight());
                const QPoint grip{std::max(center.x() + 16, corner.x() + 8),
                                  std::min(center.y() - 16, corner.y() - 8)};
                QTest::mouseMove(surface, grip);
                QCOMPARE(surface->cursor().shape(), Qt::SizeBDiagCursor);
                QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, grip);
                const auto release = grip + (grip - center) / 2;
                QTest::mouseMove(surface, release);
                QVERIFY(edits.isEmpty());
                QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, release);
                QCOMPARE(edits.size(), 1);
                const auto resize = edits.takeLast();
                QCOMPARE(resize.commandId, QStringLiteral("modify.scale"));
                QCOMPARE(resize.semanticIds, QStringList{QStringLiteral("asset.transformer")});
                QCOMPARE(resize.points.size(), 1);
                QCOMPARE(resize.points.first(), QPointF(25, 40));
                const auto origin =
                    workspace.precisionViewport().pixelPoint({25, 40}, surface->size());
                const auto ratio = QLineF(origin, release).length() / QLineF(origin, grip).length();
                QVERIFY(
                    std::abs(
                        resize.attributes.value(QStringLiteral("factor")).toString().toDouble() -
                        ratio) < 1e-7);
                QVERIFY(std::abs(ratio - 1.5) < 0.05);
                QCOMPARE(workspace.precisionViewport().zoom, zoom);
                QCOMPARE(workspace.selection().size(), 1);
                QVERIFY(workspace.selection().contains(123));
                QTest::mouseClick(
                    surface, Qt::LeftButton, Qt::ControlModifier | Qt::ShiftModifier, center);
                QVERIFY(workspace.selection().contains(static_cast<quint64>(route)));
                workspace.setEquipmentContext({{QStringLiteral("breaker"),
                                                QJsonObject{{QStringLiteral("available"), true}}}});
                QTest::mouseMove(surface, pixel(terminal));
                QVERIFY(workspace.placeQuickEquipment(QStringLiteral("breaker"), false));
                QVERIFY(!edits.isEmpty());
                QCOMPARE(edits.last().points.first(), terminal);
                QVERIFY(
                    edits.takeLast().attributes.value(QStringLiteral("snap_terminal")).toBool());
            }
        }
    }

    void blockContentsEditsSharedMembersWithoutTargetingInstances() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QSettings settings{directory.filePath(QStringLiteral("workspace.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController controller{
            *qobject_cast<QApplication*>(QCoreApplication::instance()), themeSettings};
        aimora::studio::shell::StudioMainWindow window{controller, settings};
        auto* workspace = window.drawingWorkspace();
        QJsonObject line{
            {QStringLiteral("item_id"), QStringLiteral("41")},
            {QStringLiteral("owner_id"), QStringLiteral("instance.first")},
            {QStringLiteral("member_id"), QStringLiteral("member.line")},
            {QStringLiteral("kind"), QStringLiteral("line")},
            {QStringLiteral("points"), QJsonArray{QJsonArray{0, 0}, QJsonArray{10, 0}}}};
        QJsonObject secondLine = line;
        secondLine.insert(QStringLiteral("item_id"), QStringLiteral("42"));
        secondLine.insert(QStringLiteral("owner_id"), QStringLiteral("instance.second"));
        QJsonObject label{{QStringLiteral("item_id"), QStringLiteral("43")},
                          {QStringLiteral("owner_id"), QStringLiteral("instance.first")},
                          {QStringLiteral("member_id"), QStringLiteral("member.text")},
                          {QStringLiteral("kind"), QStringLiteral("text")},
                          {QStringLiteral("text"), QStringLiteral("Motor")},
                          {QStringLiteral("points"), QJsonArray{QJsonValue{QJsonArray{1, 1}}}}};
        const auto decoded = aimora::studio::shell::decodeDrawingScene(
            QJsonObject{{QStringLiteral("items"), QJsonArray{line, secondLine, label}},
                        {QStringLiteral("unsupported_owner_ids"), QJsonArray{}}},
            Qt::black);
        QVERIFY(decoded.scene != nullptr);
        workspace->setScene(decoded.scene);
        workspace->setSemanticItemIds(decoded.ownerIds);
        workspace->setSemanticMemberIds({{41, QStringLiteral("member.line")},
                                         {42, QStringLiteral("member.line")},
                                         {43, QStringLiteral("member.text")}});
        QVector<aimora::studio::commands::CanonicalEditRequest> edits;
        workspace->setCanonicalEditHandler([&edits](const auto& request) {
            edits.append(request);
            return true;
        });
        workspace->setCanonicalEditConfirmationRequired(false);
        const QJsonArray members{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("member.line")},
                        {QStringLiteral("kind"), QStringLiteral("entity.line")}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("member.text")},
                        {QStringLiteral("kind"), QStringLiteral("text")},
                        {QStringLiteral("text"), QStringLiteral("Motor")}}};
        const QJsonArray blocks{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("definition.motor")},
                        {QStringLiteral("name"), QStringLiteral("Motor")},
                        {QStringLiteral("member_count"), 2},
                        {QStringLiteral("member_details"), members}}};
        window.setProperty("aimoraDrawingBlocks", blocks.toVariantList());
        auto* tree = window.findChild<QTreeWidget*>(QStringLiteral("aimora.block-contents"));
        auto* appearance =
            window.findChild<QAction*>(QStringLiteral("block-contents.edit-appearance"));
        auto* text = window.findChild<QAction*>(QStringLiteral("block-contents.edit-text"));
        auto* move = window.findChild<QAction*>(QStringLiteral("block-contents.move"));
        auto* rotate = window.findChild<QAction*>(QStringLiteral("block-contents.rotate"));
        auto* scale = window.findChild<QAction*>(QStringLiteral("block-contents.scale"));
        auto* quarterTurn =
            window.findChild<QAction*>(QStringLiteral("block-contents.quarter-turn"));
        auto* mirrorHorizontal =
            window.findChild<QAction*>(QStringLiteral("block-contents.mirror-horizontal"));
        auto* mirrorVertical =
            window.findChild<QAction*>(QStringLiteral("block-contents.mirror-vertical"));
        QVERIFY(tree != nullptr);
        QCOMPARE(tree->accessibleName(), QStringLiteral("Shared Block Contents"));
        QVERIFY(!tree->accessibleDescription().isEmpty());
        QVERIFY(appearance != nullptr);
        QVERIFY(text != nullptr);
        QVERIFY(move != nullptr);
        QVERIFY(rotate != nullptr);
        QVERIFY(scale != nullptr);
        QVERIFY(quarterTurn != nullptr);
        QVERIFY(mirrorHorizontal != nullptr);
        QVERIFY(mirrorVertical != nullptr);
        QCOMPARE(tree->topLevelItemCount(), 1);
        auto* block = tree->topLevelItem(0);
        QCOMPARE(block->childCount(), 2);
        tree->setCurrentItem(block);
        QVERIFY(!appearance->isEnabled());
        QVERIFY(!move->isEnabled());
        QVERIFY(!rotate->isEnabled());
        QVERIFY(!scale->isEnabled());
        QVERIFY(!quarterTurn->isEnabled());
        QVERIFY(!mirrorHorizontal->isEnabled());
        QVERIFY(!mirrorVertical->isEnabled());
        tree->setCurrentItem(block->child(0));
        QVERIFY(appearance->isEnabled());
        QVERIFY(move->isEnabled());
        QVERIFY(rotate->isEnabled());
        QVERIFY(scale->isEnabled());
        QVERIFY(quarterTurn->isEnabled());
        QVERIFY(mirrorHorizontal->isEnabled());
        QVERIFY(mirrorVertical->isEnabled());
        QVERIFY(!text->isEnabled());
        appearance->trigger();
        QCOMPARE(edits.size(), qsizetype{1});
        QCOMPARE(edits.last().commandId, QStringLiteral("modify.appearance"));
        QCOMPARE(edits.last().semanticIds, QStringList{QStringLiteral("member.line")});
        QCOMPARE(edits.last().selectedItemIds.size(), qsizetype{2});
        tree->setCurrentItem(block->child(1));
        QVERIFY(text->isEnabled());
        QVERIFY(rotate->isEnabled());
        QVERIFY(scale->isEnabled());
        text->trigger();
        QCOMPARE(edits.size(), qsizetype{2});
        QCOMPARE(edits.last().commandId, QStringLiteral("modify.text"));
        QCOMPARE(edits.last().semanticIds, QStringList{QStringLiteral("member.text")});
        QCOMPARE(edits.last().selectedItemIds.size(), qsizetype{1});
        tree->setCurrentItem(block->child(0));
        move->trigger();
        auto* commandLine = window.findChild<QLineEdit*>(QStringLiteral("aimora.command-line"));
        QVERIFY(commandLine != nullptr);
        QVERIFY(commandLine->accessibleDescription().contains(QStringLiteral("base point")));
        QVERIFY(workspace->executeCommandText(QStringView{u"0,0"}));
        QVERIFY(workspace->executeCommandText(QStringView{u"3,4"}));
        QVERIFY(workspace->executeCommandText(QStringView{}));
        QCOMPARE(edits.size(), qsizetype{3});
        QCOMPARE(edits.last().commandId, QStringLiteral("modify.move"));
        QCOMPARE(edits.last().semanticIds, QStringList{QStringLiteral("member.line")});
        QCOMPARE(edits.last().selectedItemIds.size(), qsizetype{0});
        rotate->trigger();
        QVERIFY(workspace->executeCommandText(QStringView{u"0,0"}));
        QVERIFY(workspace->executeCommandText(QStringView{u"90"}));
        QCOMPARE(edits.size(), qsizetype{4});
        QCOMPARE(edits.last().commandId, QStringLiteral("modify.rotate"));
        QCOMPARE(edits.last().semanticIds, QStringList{QStringLiteral("member.line")});
        QCOMPARE(edits.last().attributes.value(QStringLiteral("angle_degrees")).toString(),
                 QStringLiteral("90"));
        scale->trigger();
        QVERIFY(workspace->executeCommandText(QStringView{u"0,0"}));
        QVERIFY(workspace->executeCommandText(QStringView{u"2"}));
        QCOMPARE(edits.size(), qsizetype{5});
        QCOMPARE(edits.last().commandId, QStringLiteral("modify.scale"));
        QCOMPARE(edits.last().semanticIds, QStringList{QStringLiteral("member.line")});
        QCOMPARE(edits.last().attributes.value(QStringLiteral("factor")).toString(),
                 QStringLiteral("2"));
        for (const auto& pair :
             {qMakePair(quarterTurn, QStringLiteral("modify.rotate_quarter")),
              qMakePair(mirrorHorizontal, QStringLiteral("modify.mirror_horizontal")),
              qMakePair(mirrorVertical, QStringLiteral("modify.mirror_vertical"))}) {
            pair.first->trigger();
            QVERIFY(workspace->executeCommandText(QStringView{u"0,0"}));
            QVERIFY(workspace->executeCommandText(QStringView{}));
            QCOMPARE(edits.last().commandId, pair.second);
            QCOMPARE(edits.last().semanticIds, QStringList{QStringLiteral("member.line")});
        }
        QCOMPARE(edits.size(), qsizetype{8});
        QVERIFY(!workspace->replaceSelectionForSemanticIds({QStringLiteral("member.line")}));
    }

    void cancelingLocalServiceSetupLeavesSettingsUntouched_data() {
        QTest::addColumn<bool>("chooseAgain");
        QTest::newRow("first-use") << false;
        QTest::newRow("replace-saved-installation") << true;
    }

    void cancelingLocalServiceSetupLeavesSettingsUntouched() {
        QFETCH(bool, chooseAgain);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QSettings settings{root.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat};
        settings.setValue(QStringLiteral("workspace/retainedPreference"),
                          QStringLiteral("unchanged"));
        const QString program = root.filePath(QStringLiteral("julia.exe"));
        const QString project = root.filePath(QStringLiteral("service"));
        if (chooseAgain) {
            QVERIFY(QDir{}.mkpath(QDir{project}.filePath(QStringLiteral("bin"))));
            for (const QString& path :
                 QStringList{program,
                             QDir{project}.filePath(QStringLiteral("Project.toml")),
                             QDir{project}.filePath(QStringLiteral("bin/aimora-service.jl"))}) {
                QFile file{path};
                QVERIFY(file.open(QIODevice::WriteOnly));
            }
            settings.setValue(QStringLiteral("service/juliaExecutable"), program);
            settings.setValue(QStringLiteral("service/projectDirectory"), project);
        }
        const QStringList previousKeys = settings.allKeys();
        QWidget parent;
        int explanations = 0;
        int fileChoosers = 0;
        QTimer dismiss;
        dismiss.setInterval(10);
        QObject::connect(&dismiss, &QTimer::timeout, &parent, [&]() {
            if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                ++explanations;
                message->accept();
            } else if (auto* chooser =
                           qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
                ++fileChoosers;
                chooser->reject();
            }
        });
        const bool nativeDialogsDisabled = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
        dismiss.start();
        const auto configuration =
            aimora::studio::shell::configureLocalDrawingService(parent, settings, chooseAgain);
        dismiss.stop();
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDialogsDisabled);
        QVERIFY(!configuration.has_value());
        QCOMPARE(explanations, 1);
        QCOMPARE(fileChoosers, 1);
        QCOMPARE(settings.allKeys(), previousKeys);
        if (chooseAgain) {
            QCOMPARE(settings.value(QStringLiteral("service/juliaExecutable")).toString(), program);
            QCOMPARE(settings.value(QStringLiteral("service/projectDirectory")).toString(),
                     project);
        }
        QCOMPARE(settings.value(QStringLiteral("workspace/retainedPreference")).toString(),
                 QStringLiteral("unchanged"));
    }

    void localServiceConfigurationKeepsPathsAsSeparateArguments() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString project = root.filePath(QStringLiteral("service project"));
        QVERIFY(QDir{}.mkpath(QDir{project}.filePath(QStringLiteral("bin"))));
        const QString program = root.filePath(QStringLiteral("julia executable.exe"));
        const QString entrypoint = QDir{project}.filePath(QStringLiteral("bin/aimora-service.jl"));
        for (const QString& path : QStringList{
                 program, QDir{project}.filePath(QStringLiteral("Project.toml")), entrypoint}) {
            QFile file{path};
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        const auto configuration =
            aimora::studio::shell::localDrawingServiceConfiguration(program, project);
        QVERIFY(configuration.has_value());
        QCOMPARE(configuration->program, program);
        QCOMPARE(configuration->programArguments,
                 (QStringList{QStringLiteral("--startup-file=no"),
                              QStringLiteral("--threads=1"),
                              QStringLiteral("--project=%1").arg(project),
                              entrypoint}));
        QVERIFY(configuration->allowedRoots.isEmpty());
        QSettings settings{root.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat};
        settings.setValue(QStringLiteral("service/juliaExecutable"), program);
        settings.setValue(QStringLiteral("service/projectDirectory"), project);
        QWidget parent;
        const auto restored = aimora::studio::shell::configureLocalDrawingService(parent, settings);
        QVERIFY(restored.has_value());
        QCOMPARE(restored->programArguments, configuration->programArguments);
        QVERIFY(!aimora::studio::shell::localDrawingServiceConfiguration(
            QStringLiteral("julia.exe"), project));
        QVERIFY(!aimora::studio::shell::localDrawingServiceConfiguration(
            program, QStringLiteral("relative/service")));
        QVERIFY(!aimora::studio::shell::localDrawingServiceConfiguration(root.path(), project));
        QVERIFY(QFile::remove(entrypoint));
        QVERIFY(!aimora::studio::shell::localDrawingServiceConfiguration(program, project));
    }

    void themeTokensMatchCommittedFixtures();
    void themePreferencePersists();
    void shellDefaultsToMenuAndCanvasOnly();
    void panelsShowPinFloatAndHide();
    void workspaceStateRoundTripsAndRejectsCorruption();
    void lightAndDarkCanvasFixturesRenderDifferently();
};

void ShellTests::themeTokensMatchCommittedFixtures() {
    using aimora::studio::themes::contrastRatio;
    using aimora::studio::themes::darkThemeTokens;
    using aimora::studio::themes::lightThemeTokens;
    using aimora::studio::themes::ThemeTokens;

    const QList<QPair<QString, ThemeTokens>> themes{
        {QStringLiteral("light"), lightThemeTokens()},
        {QStringLiteral("dark"), darkThemeTokens()},
    };

    for (const auto& [mode, tokens] : themes) {
        QVERIFY2(tokens.isValid(), qPrintable(mode + QStringLiteral(" theme is invalid")));

        const QJsonObject fixture = loadFixture(mode);
        QVERIFY2(!fixture.isEmpty(), qPrintable(mode + QStringLiteral(" fixture missing")));
        QCOMPARE(fixture.value(QStringLiteral("schema")).toString(),
                 QStringLiteral("aimora.theme.tokens.v1"));
        QCOMPARE(fixture.value(QStringLiteral("mode")).toString(), mode);
        QVERIFY(tokenObject(tokens) == fixture.value(QStringLiteral("tokens")).toObject());

        QVERIFY(contrastRatio(tokens.textPrimary, tokens.window) >= 4.5);
        QVERIFY(contrastRatio(tokens.textPrimary, tokens.panel) >= 4.5);
        QVERIFY(contrastRatio(tokens.textPrimary, tokens.canvas) >= 4.5);
        QVERIFY(contrastRatio(tokens.textSecondary, tokens.window) >= 4.5);
        QVERIFY(contrastRatio(tokens.accentText, tokens.accent) >= 4.5);
    }
}

void ShellTests::themePreferencePersists() {
    using aimora::studio::themes::ThemeController;
    using aimora::studio::themes::ThemeMode;
    using aimora::studio::themes::ThemeSettings;

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString settingsPath = directory.filePath(QStringLiteral("settings.ini"));

    {
        QSettings settings{settingsPath, QSettings::IniFormat};
        ThemeSettings themeSettings{settings};
        ThemeController controller{*qApp, themeSettings};
        controller.setRequestedMode(ThemeMode::Dark);
        QCOMPARE(static_cast<int>(controller.requestedMode()), static_cast<int>(ThemeMode::Dark));
        QCOMPARE(static_cast<int>(controller.effectiveMode()), static_cast<int>(ThemeMode::Dark));
    }

    {
        QSettings settings{settingsPath, QSettings::IniFormat};
        ThemeSettings themeSettings{settings};
        ThemeController controller{*qApp, themeSettings};
        QCOMPARE(static_cast<int>(controller.requestedMode()), static_cast<int>(ThemeMode::Dark));
        QCOMPARE(static_cast<int>(controller.effectiveMode()), static_cast<int>(ThemeMode::Dark));
    }
}

void ShellTests::shellDefaultsToMenuAndCanvasOnly() {
    using aimora::studio::shell::StudioMainWindow;
    using aimora::studio::themes::ThemeController;
    using aimora::studio::themes::ThemeSettings;

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QSettings settings{directory.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat};
    ThemeSettings themeSettings{settings};
    ThemeController controller{*qApp, themeSettings};
    StudioMainWindow window{controller, settings};

    window.resetWorkspace();
    window.resize(1280, 800);
    window.show();
    QCoreApplication::processEvents();

    const QStringList expectedMenus{
        QStringLiteral("File"),
        QStringLiteral("Edit"),
        QStringLiteral("View"),
        QStringLiteral("Draw"),
        QStringLiteral("Modify"),
        QStringLiteral("Electrical"),
        QStringLiteral("Studies"),
        QStringLiteral("Results"),
        QStringLiteral("Output"),
        QStringLiteral("Tools"),
#ifdef Q_OS_MACOS
        QStringLiteral("Window"),
#endif
        QStringLiteral("Help"),
    };
    QCOMPARE(window.menuTitles(), expectedMenus);
    const auto* associativeAnnotation =
        window.commandAction(QStringView{u"cross_reference.update"});
    QVERIFY(associativeAnnotation != nullptr);
    QCOMPARE(associativeAnnotation->text(), QStringLiteral("Associative Annotation (XREF)"));
    const auto* detachAnnotation = window.commandAction(QStringView{u"cross_reference.detach"});
    QVERIFY(detachAnnotation != nullptr);
    QCOMPARE(detachAnnotation->text(), QStringLiteral("Detach Annotation Association"));
    QCOMPARE(window.drawingWorkspace()->commandAliases().value(QStringLiteral("xref")),
             QStringLiteral("cross_reference.update"));
    QAction* plotLineweightPreview = window.commandAction(QStringView{u"view.plot-lineweights"});
    if (plotLineweightPreview == nullptr) {
        QFAIL("Missing required test object: plotLineweightPreview");
    }
    QVERIFY(plotLineweightPreview->isCheckable());
    plotLineweightPreview->trigger();
    QVERIFY(plotLineweightPreview->isChecked());
    QVERIFY(!window.menuBar()->actions().isEmpty());
    QVERIFY(window.centralWidget() == window.drawingWorkspace());
    QVERIFY(window.drawingWorkspace()->isVisible());
    QVERIFY(window.findChildren<QToolBar*>().isEmpty());
    QVERIFY(window.findChildren<QStatusBar*>().isEmpty());

    for (const auto* panel : window.panels()) {
        QVERIFY(!panel->isVisible());
        QVERIFY(!panel->isPinned());
    }
}

void ShellTests::panelsShowPinFloatAndHide() {
    using aimora::studio::shell::StudioMainWindow;
    using aimora::studio::themes::ThemeController;
    using aimora::studio::themes::ThemeSettings;

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QSettings settings{directory.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat};
    ThemeSettings themeSettings{settings};
    ThemeController controller{*qApp, themeSettings};
    StudioMainWindow window{controller, settings};
    window.resetWorkspace();
    window.show();
    QCoreApplication::processEvents();

    QAction* inspectorAction = window.commandAction(QStringView{u"view.inspector"});
    auto* inspectorPanel = window.panel(QStringView{u"panel.inspector"});
    QVERIFY(inspectorAction != nullptr);
    if (inspectorPanel == nullptr) {
        QFAIL("Missing required test object: inspectorPanel");
    }
    QCOMPARE(inspectorAction->shortcut(), QKeySequence{QStringLiteral("F4")});

    inspectorAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(inspectorPanel->isVisible());

    inspectorPanel->setPinned(true);
    QVERIFY(inspectorPanel->isPinned());
    QVERIFY(!inspectorPanel->features().testFlag(QDockWidget::DockWidgetClosable));

    inspectorPanel->setFloating(true);
    QCoreApplication::processEvents();
    QVERIFY(inspectorPanel->isFloating());

    inspectorAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(inspectorPanel->isVisible());
    QVERIFY(inspectorAction->isChecked());

    inspectorPanel->setPinned(false);
    QVERIFY(inspectorPanel->features().testFlag(QDockWidget::DockWidgetClosable));
    inspectorAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(!inspectorPanel->isVisible());
}

void ShellTests::workspaceStateRoundTripsAndRejectsCorruption() {
    using aimora::studio::shell::StudioMainWindow;
    using aimora::studio::shell::WorkspaceRestoreStatus;
    using aimora::studio::themes::ThemeController;
    using aimora::studio::themes::ThemeSettings;

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QSettings settings{directory.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat};
    ThemeSettings themeSettings{settings};
    ThemeController controller{*qApp, themeSettings};

    {
        StudioMainWindow first{controller, settings};
        first.resetWorkspace();
        first.show();
        QCoreApplication::processEvents();

        auto* inspector = first.panel(QStringView{u"panel.inspector"});
        QVERIFY(inspector != nullptr);
        inspector->show();
        inspector->setPinned(true);
        first.saveWorkspace();
    }

    {
        StudioMainWindow restored{controller, settings};
        restored.show();
        QCoreApplication::processEvents();
        QCOMPARE(static_cast<int>(restored.restoreStatus()),
                 static_cast<int>(WorkspaceRestoreStatus::Restored));
        auto* inspector = restored.panel(QStringView{u"panel.inspector"});
        QVERIFY(inspector != nullptr);
        QVERIFY(inspector->isVisible());
        QVERIFY(inspector->isPinned());
        QVERIFY(!restored.shouldStartMaximized());
    }

    settings.setValue(QStringLiteral("workspace/geometry"), QByteArray{"invalid geometry"});
    settings.setValue(QStringLiteral("workspace/mainWindowState"), QByteArray{"invalid state"});
    settings.sync();

    StudioMainWindow recovered{controller, settings};
    QCOMPARE(static_cast<int>(recovered.restoreStatus()),
             static_cast<int>(WorkspaceRestoreStatus::InvalidState));
    for (const auto* panel : recovered.panels()) {
        QVERIFY(!panel->isVisible());
        QVERIFY(!panel->isPinned());
    }
    QVERIFY(recovered.shouldStartMaximized());
}

void ShellTests::lightAndDarkCanvasFixturesRenderDifferently() {
    using aimora::studio::shell::StudioMainWindow;
    using aimora::studio::themes::ThemeController;
    using aimora::studio::themes::ThemeMode;
    using aimora::studio::themes::ThemeSettings;

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QSettings settings{directory.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat};
    ThemeSettings themeSettings{settings};
    ThemeController controller{*qApp, themeSettings};
    StudioMainWindow window{controller, settings};
    window.resetWorkspace();
    window.resize(960, 640);
    window.show();
    QCoreApplication::processEvents();

    controller.setRequestedMode(ThemeMode::Light);
    QCoreApplication::processEvents();
    QImage lightImage = renderWidget(*window.drawingWorkspace());
    QCOMPARE(lightImage.pixelColor(QPoint{13, 13}), controller.tokens().canvas);

    controller.setRequestedMode(ThemeMode::Dark);
    QCoreApplication::processEvents();
    QImage darkImage = renderWidget(*window.drawingWorkspace());
    QCOMPARE(darkImage.pixelColor(QPoint{13, 13}), controller.tokens().canvas);

    QVERIFY(lightImage != darkImage);
}

QTEST_MAIN(ShellTests)

#include "shell_tests.moc"
