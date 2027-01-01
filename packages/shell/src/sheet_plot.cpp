// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/shell/sheet_plot.hpp"

#include "aimora/studio/canvas/math_annotation.hpp"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPdfWriter>
#include <QPrinter>
#include <QRawFont>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <iterator>
#include <map>
#include <tuple>
#include <vector>

static void initializePrintResources() {
    Q_INIT_RESOURCE(print_fonts);
}

namespace aimora::studio::shell {
namespace {
constexpr qreal pointsPerMm = 72.0 / 25.4;
const auto family = QStringLiteral("DejaVu Sans");
// Register before measuring glyphs, including when a preview precedes printing.
bool printFontsReady() {
    static const bool ready = [] {
        initializePrintResources();
        for (const auto& face : {QStringLiteral("DejaVuSans"),
                                 QStringLiteral("DejaVuSans-Bold"),
                                 QStringLiteral("DejaVuSans-Oblique"),
                                 QStringLiteral("DejaVuSans-BoldOblique")}) {
            const int id = QFontDatabase::addApplicationFont(
                QStringLiteral(":/print/dejavu/%1.ttf").arg(face));
            if (id < 0 || !QFontDatabase::applicationFontFamilies(id).contains(family))
                return false;
        }
        return true;
    }();
    return ready;
}

QString message(const char* label) {
    return QCoreApplication::translate("DrawingSheet", label);
}

bool supported(const QString& text, const QFont& font) {
    const auto raw = QRawFont::fromFont(font);
    if (!raw.isValid() || raw.familyName() != family)
        return false;
    for (const auto cp : text.toUcs4()) {
        if (cp != '\n' && !raw.supportsCharacter(cp))
            return false;
    }
    return true;
}
bool printable(const canvas::RetainedScene& scene) {
    if (!printFontsReady())
        return false;
    for (const auto& text : scene.texts()) {
        QFont font{family};
        font.setBold(text.bold);
        font.setItalic(text.italic);
        if (!supported(canvas::parseMathAnnotation(text.text, font).display, font))
            return false;
    }
    if (scene.page()) {
        for (const auto& cell : scene.page()->artwork.cells)
            if (!supported(cell.text, QFont{family}))
                return false;
        for (const auto& view : scene.page()->viewports)
            if (!printable(*view.model))
                return false;
    }
    return true;
}

// Only process Qt's own in-memory output. Use its object offsets so text and
// compressed streams cannot be mistaken for page dictionaries. Keep every
// object length fixed to preserve the original cross-reference table.
bool finalizeQtPages(QByteArray& data, const QList<QSizeF>& sizes) {
    const auto start = data.lastIndexOf("\nstartxref\n");
    if (start < 0)
        return false;
    const auto offset = data.mid(start + 11).split('\n').first().trimmed().toLongLong();
    if (offset <= 0 || offset >= start)
        return false;
    const auto rows = data.mid(offset, start - offset).split('\n');
    if (rows.size() < 5 || rows.first() != "xref" || !rows[1].startsWith("0 "))
        return false;
    const auto count = rows[1].mid(2).toInt();
    if (count < 2 || count > rows.size() - 3 || rows[count + 2] != "trailer")
        return false;
    qsizetype page = 0;
    for (int i = 1; i < count; ++i) {
        const auto at = rows[i + 2].left(10).toLongLong();
        const auto prefix = QByteArray::number(i) + " 0 obj\n<<\n";
        if (at <= 0 || at >= offset)
            return false;
        if (i != 1 && !data.mid(at, prefix.size() + 12).startsWith(prefix + "/Type /Page\n"))
            continue;
        const auto end = data.indexOf("\nendobj", at);
        if (end < at || end >= offset)
            return false;
        auto dict = data.mid(at, end - at);
        if (!dict.startsWith(prefix))
            return false;
        for (const auto& key : i == 1 ? QList<QByteArray>{"/CreationDate ", "/ModDate "}
                                      : QList<QByteArray>{"/MediaBox ", "/TrimBox "}) {
            const auto pos = dict.indexOf(key);
            const auto newline = dict.indexOf('\n', pos);
            if (pos < 0 || newline < pos)
                return false;
            const auto length = newline - pos;
            QByteArray replacement;
            if (i != 1) {
                if (page >= sizes.size())
                    return false;
                const auto points = sizes[page];
                replacement = key + "[0 0 " + QByteArray::number(points.width(), 'f', 6) + " " +
                              QByteArray::number(points.height(), 'f', 6) + "]";
            }
            if (replacement.size() > length)
                return false;
            dict.replace(pos, length, replacement.leftJustified(length, ' '));
        }
        data.replace(at, dict.size(), dict);
        if (i != 1) {
            ++page;
        }
    }
    if (page != sizes.size())
        return false;
    const auto index = data.indexOf("/ID [ <", offset);
    const auto endId = data.indexOf(" ]", index);
    if (index < offset || endId <= index)
        return false;
    const auto hash = QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
    const auto id = "/ID [ <" + hash + "> <" + hash + ">";
    if (id.size() > endId - index)
        return false;
    data.replace(index, endId - index, id.leftJustified(endId - index, ' '));
    return true;
}
constexpr char metadata[] = R"xmp(<?xpacket begin="" id="W5M0MpCehiHzreSzNTczkc9d"?>
<x:xmpmeta xmlns:x="adobe:ns:meta/">)xmp"
R"xmp(<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">
<rdf:Description rdf:about="" xmlns:dc="http://purl.org/dc/elements/1.1/">
<dc:rights><rdf:Alt><rdf:li xml:lang="x-default">DejaVu Sans font notices only.
Fonts are (c) Bitstream (see below). DejaVu changes are in public domain.
Glyphs imported from Arev fonts are (c) Tavmjong Bah (see below)


Bitstream Vera Fonts Copyright
------------------------------

Copyright (c) 2003 by Bitstream, Inc. All Rights Reserved. Bitstream Vera is
a trademark of Bitstream, Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy
of the fonts accompanying this license ("Fonts") and associated
documentation files (the "Font Software"), to reproduce and distribute the
Font Software, including without limitation the rights to use, copy, merge,
publish, distribute, and/or sell copies of the Font Software, and to permit
persons to whom the Font Software is furnished to do so, subject to the
following conditions:

The above copyright and trademark notices and this permission notice shall
be included in all copies of one or more of the Font Software typefaces.

The Font Software may be modified, altered, or added to, and in particular
the designs of glyphs or characters in the Fonts may be modified and
additional glyphs or characters may be added to the Fonts, only if the fonts
are renamed to names not containing either the words "Bitstream" or the word
"Vera".

This License becomes null and void to the extent applicable to Fonts or Font
Software that has been modified and is distributed under the "Bitstream
Vera" names.

The Font Software may be sold as part of a larger software package but no
copy of one or more of the Font Software typefaces may be sold by itself.

THE FONT SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
OR IMPLIED, INCLUDING BUT NOT LIMITED TO ANY WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT OF COPYRIGHT, PATENT,
TRADEMARK, OR OTHER RIGHT. IN NO EVENT SHALL BITSTREAM OR THE GNOME
FOUNDATION BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, INCLUDING
ANY GENERAL, SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL DAMAGES,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF
THE USE OR INABILITY TO USE THE FONT SOFTWARE OR FROM OTHER DEALINGS IN THE
FONT SOFTWARE.

Except as contained in this notice, the names of Gnome, the Gnome
Foundation, and Bitstream Inc., shall not be used in advertising or
otherwise to promote the sale, use or other dealings in this Font Software
without prior written authorization from the Gnome Foundation or Bitstream
Inc., respectively. For further information, contact: fonts at gnome dot
org.

Arev Fonts Copyright
------------------------------

Copyright (c) 2006 by Tavmjong Bah. All Rights Reserved.

Permission is hereby granted, free of charge, to any person obtaining
a copy of the fonts accompanying this license ("Fonts") and
associated documentation files (the "Font Software"), to reproduce
and distribute the modifications to the Bitstream Vera Font Software,
including without limitation the rights to use, copy, merge, publish,
distribute, and/or sell copies of the Font Software, and to permit
persons to whom the Font Software is furnished to do so, subject to
the following conditions:

The above copyright and trademark notices and this permission notice
shall be included in all copies of one or more of the Font Software
typefaces.

The Font Software may be modified, altered, or added to, and in
particular the designs of glyphs or characters in the Fonts may be
modified and additional glyphs or characters may be added to the
Fonts, only if the fonts are renamed to names not containing either
the words "Tavmjong Bah" or the word "Arev".

This License becomes null and void to the extent applicable to Fonts
or Font Software that has been modified and is distributed under the
"Tavmjong Bah Arev" names.

The Font Software may be sold as part of a larger software package but
no copy of one or more of the Font Software typefaces may be sold by
itself.

THE FONT SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO ANY WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT
OF COPYRIGHT, PATENT, TRADEMARK, OR OTHER RIGHT. IN NO EVENT SHALL
TAVMJONG BAH BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
INCLUDING ANY GENERAL, SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL
DAMAGES, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF THE USE OR INABILITY TO USE THE FONT SOFTWARE OR FROM
OTHER DEALINGS IN THE FONT SOFTWARE.

Except as contained in this notice, the name of Tavmjong Bah shall not
be used in advertising or otherwise to promote the sale, use or other
dealings in this Font Software without prior written authorization
from Tavmjong Bah. For further information, contact: tavmjong @ free
. fr.
</rdf:li></rdf:Alt></dc:rights></rdf:Description></rdf:RDF></x:xmpmeta>
<?xpacket end="w"?>)xmp";
} // namespace
DrawingSceneDecodeResult decodePlotScene(const QJsonObject& payload, PlotStyle style) {
    if (!printFontsReady()) {
        DrawingSceneDecodeResult failure;
        failure.error = message("Could not load the bundled DejaVu Sans print fonts.");
        return failure;
    }
    return decodeDrawingScene(payload, Qt::black, style.lineweights, Qt::white, style.ink, family);
}
void paintSheet(QPainter& painter, const canvas::RetainedScene& scene, QSizeF area) {
    if (!scene.page())
        return;
    const auto bounds = scene.page()->bounds;
    const auto factor = std::min(area.width() / bounds.width(), area.height() / bounds.height());
    painter.save();
    painter.setClipRect(QRectF{(area.width() - factor * bounds.width()) / 2,
                               (area.height() - factor * bounds.height()) / 2,
                               factor * bounds.width(),
                               factor * bounds.height()},
                        Qt::IntersectClip);
    canvas::RenderPalette palette;
    palette.canvas = Qt::white;
    palette.text = Qt::black;
    palette.gridVisible = false;
    palette.gridMajor = Qt::transparent;
    palette.plotFont = family;
    static_cast<void>(canvas::PainterSceneRenderer{}.render(
        painter, scene, {bounds.center(), factor}, area, palette));
    painter.restore();
}
PrintPlan planPrint(QSizeF sheetMm, QSizeF printableMm, PrintSizing sizing) {
    PrintPlan plan;
    plan.sheetMm = sheetMm;
    plan.printableMm = printableMm;
    const auto valid = [](QSizeF mm) {
        return mm.width() > 0 && mm.height() > 0 && std::isfinite(mm.width()) &&
               std::isfinite(mm.height());
    };
    if (!valid(sheetMm) || !valid(printableMm)) {
        plan.error = message("No printable area is available.");
        return plan;
    }
    const auto across = sheetMm.width() / printableMm.width();
    const auto down = sheetMm.height() / printableMm.height();
    const auto factor = std::max(across, down);
    if (!std::isfinite(factor) || factor <= 0 || !std::isfinite(1 / factor)) {
        plan.error = message("Invalid print scale.");
        return plan;
    }
    if (sizing == PrintSizing::Fit)
        plan.scale = 1 / factor;
    else if (sizing == PrintSizing::Actual && factor > 1.0) {
        plan.error =
            message("The sheet would be clipped at 1:1. Select larger paper, fit or tile.");
        return plan;
    } else if (sizing == PrintSizing::Tile) {
        if (std::ceil(across) * std::ceil(down) > 256) {
            plan.error = message("More than 256 tiles. Choose larger paper.");
            return plan;
        }
        plan.columns = std::max(1, qCeil(across));
        plan.rows = std::max(1, qCeil(down));
    }
    return plan;
}

bool mayClipLabel(const canvas::RetainedScene& scene) {
    if (!scene.page())
        return false;
    const auto paper = scene.page()->bounds;
    const auto partial = [](const QRectF& box, const QRectF& clip) {
        // Model and paper coordinates may differ by a rounding unit after projection.
        constexpr qreal toleranceMm = 1e-7;
        return clip.intersects(box) &&
               !clip.adjusted(-toleranceMm, -toleranceMm, toleranceMm, toleranceMm).contains(box);
    };
    for (const auto& text : scene.texts())
        if (!paper.contains(text.bounds))
            return true;
    for (const auto& viewport : scene.page()->viewports) {
        const auto clip = paper.intersected(viewport.clip);
        for (const auto& text : viewport.model->texts())
            if (partial(viewport.modelToPaper.mapRect(text.bounds), clip))
                return true;
    }
    return false;
}

bool mayOverlapLabels(const canvas::RetainedScene& scene) {
    if (!scene.page())
        return false;
    const auto paper = scene.page()->bounds;
    // Sweep visible bounds in paper space. End edges precede starts at the same x
    // so two labels touching at a boundary do not trigger a warning.
    using Edge = std::tuple<qreal, bool, qreal, qreal>;
    std::vector<Edge> edges;
    const auto add = [&](const QRectF& box) {
        if (box.isEmpty())
            return;
        edges.emplace_back(box.left(), true, box.top(), box.bottom());
        edges.emplace_back(box.right(), false, box.top(), box.bottom());
    };
    for (const auto& text : scene.texts())
        add(paper.intersected(text.bounds));
    for (const auto& viewport : scene.page()->viewports) {
        const auto clip = paper.intersected(viewport.clip);
        for (const auto& text : viewport.model->texts())
            add(clip.intersected(viewport.modelToPaper.mapRect(text.bounds)));
    }
    std::sort(edges.begin(), edges.end());
    // Until the first overlap, active intervals are disjoint.
    std::map<qreal, qreal> active;
    for (const auto& [x, start, top, bottom] : edges) {
        if (!start) {
            active.erase(top);
            continue;
        }
        const auto next = active.lower_bound(top);
        if ((next != active.end() && next->first < bottom) ||
            (next != active.begin() && std::prev(next)->second > top))
            return true;
        active.emplace_hint(next, top, bottom);
    }
    return false;
}

int printTileIndex(qint64 ordinal, int pages, int copies, bool collate, bool reverse) {
    if (ordinal < 0 || ordinal >= static_cast<qint64>(pages) * copies || pages <= 0 || copies <= 0)
        return -1;
    const int page = static_cast<int>(collate ? ordinal % pages : ordinal / copies);
    return reverse ? pages - 1 - page : page;
}

QString printSheet(QPrinter& device, const canvas::RetainedScene& scene, PrintSizing sizing) {
    if (!device.isValid() || !scene.isValid() || !scene.page() || device.fullPage())
        return message("Choose a valid printer, printable area and paper sheet.");
    if (!printable(scene))
        return message("DejaVu Sans is missing or cannot print every character on this sheet.");
    const auto plan = planPrint(scene.page()->bounds.size(),
                                device.pageLayout().paintRect(QPageLayout::Millimeter).size(),
                                sizing);
    if (!plan.error.isEmpty())
        return plan.error;
    QPainter painter;
    if (!painter.begin(&device))
        return message("The printer could not start the job.");
    const auto copies = device.supportsMultipleCopies() ? 1 : std::max(1, device.copyCount());
    const auto pixelsPerMm = device.resolution() / 25.4;
    const auto paper = plan.sheetMm * (plan.scale * pixelsPerMm);
    const auto clip = plan.printableMm * pixelsPerMm;
    const auto pages = plan.rows * plan.columns;
    bool started = false;
    for (qint64 ordinal = 0; ordinal < static_cast<qint64>(pages) * copies; ++ordinal) {
        const int index = printTileIndex(ordinal,
                                         pages,
                                         copies,
                                         device.collateCopies(),
                                         device.pageOrder() == QPrinter::LastPageFirst);
        if (started && !device.newPage()) {
            device.abort();
            return message("Printing stopped before all pages were sent. Check the printer queue.");
        }
        started = true;
        painter.save();
        painter.setClipRect(QRectF{QPointF{}, clip});
        if (sizing == PrintSizing::Tile)
            painter.translate(-(index % plan.columns) * clip.width(),
                              -(index / plan.columns) * clip.height());
        else
            painter.translate((clip.width() - paper.width()) / 2,
                              (clip.height() - paper.height()) / 2);
        paintSheet(painter, scene, paper);
        painter.restore();
    }
    if (!painter.end() || device.printerState() == QPrinter::Error ||
        device.printerState() == QPrinter::Aborted)
        return message("The printer did not confirm the job. Check the printer queue.");
    return {};
}

SheetPdf plotSheetPdf(const canvas::RetainedScene& scene,
                      const QString& revision,
                      const QString& view,
                      PlotStyle style) {
    return plotSheetSetPdf({{std::cref(scene), view}}, revision, style);
}
SheetPdf plotSheetSetPdf(const QList<PlotPage>& pages, const QString& revision, PlotStyle style) {
    if (pages.isEmpty())
        return {{}, message("Choose at least one paper sheet.")};
    QList<QSizeF> sizes;
    QJsonArray rows;
    QSet<QString> views;
    for (const auto& entry : pages) {
        const auto& scene = entry.scene.get();
        const auto& view = entry.view;
        if (views.contains(view))
            return {{}, message("Duplicate paper view.")};
        views.insert(view);
        if (revision.isEmpty() || view.isEmpty() || !scene.isValid() || !scene.page())
            return {{}, message("Choose a valid paper sheet.")};
        if (!printable(scene))
            return {
                {},
                message("DejaVu Sans is missing or cannot print every character on this sheet.")};
        const auto points = scene.page()->bounds.size() * pointsPerMm;
        if (!(points.width() >= 1 && points.height() >= 1 && points.width() <= 14400 &&
              points.height() <= 14400))
            return {
                {},
                message("The sheet exceeds the supported PDF page range of 1 to 14400 points.")};

        sizes.append(points);
        QJsonArray transforms;
        for (const auto& region : scene.page()->viewports) {
            const auto& t = region.modelToPaper;
            const auto& clip = region.clip;
            transforms.append(
                QJsonObject{{QStringLiteral("clip_mm"),
                             QJsonArray{clip.x(), clip.y(), clip.width(), clip.height()}},
                            {QStringLiteral("transform"),
                             QJsonArray{t.m11(), t.m12(), t.m21(), t.m22(), t.dx(), t.dy()}}});
        }
        rows.append(
            QJsonObject{{QStringLiteral("view"), view},
                        {QStringLiteral("regions"), transforms},
                        {QStringLiteral("paper_width_mm"), scene.page()->bounds.width()},
                        {QStringLiteral("paper_height_mm"), scene.page()->bounds.height()}});
    }
    QByteArray bytes;
    QBuffer buffer{&bytes};
    const auto failure = message("Could not produce exact vector PDF output with this Qt build.");
    if (!buffer.open(QIODevice::WriteOnly))
        return {{}, failure};
    {
        QPdfWriter writer{&buffer};
        writer.setDocumentId(QUuid{QStringLiteral("8bbff543-822a-4a80-8117-d8bb93de577a")});
        QJsonObject manifest{
            {QStringLiteral("revision"), revision},
            {QStringLiteral("paper_scale"), 1},
            {QStringLiteral("font"), family},
            {QStringLiteral("qt"), QString::fromLatin1(qVersion())},
            {QStringLiteral("ink"),
             style.ink == PlotInk::Monochrome  ? QStringLiteral("monochrome")
             : style.ink == PlotInk::Grayscale ? QStringLiteral("grayscale")
                                               : QStringLiteral("color")},
            {QStringLiteral("lineweights"),
             style.lineweights ? QStringLiteral("plot") : QStringLiteral("drawing")}};
        if (rows.size() == 1) {
            const auto row = rows.first().toObject();
            for (auto it = row.begin(); it != row.end(); ++it)
                manifest.insert(it.key(), it.value());
        } else
            manifest.insert(QStringLiteral("pages"), rows);
        const auto description =
            QString::fromUtf8(QJsonDocument(manifest).toJson(QJsonDocument::Compact))
                .toHtmlEscaped()
                .toUtf8();
        QByteArray xmp{metadata};
        xmp.replace("</dc:rights>",
                    "</dc:rights><dc:description><rdf:Alt><rdf:li xml:lang=\"x-default\">" +
                        description + "</rdf:li></rdf:Alt></dc:description>");
        writer.setDocumentXmpMetadata(xmp);
        writer.setCreator(QStringLiteral("AIMORA Studio"));
        writer.setTitle(QStringLiteral("Engineering drawing"));
        writer.setResolution(720);
        QPainter painter;
        for (qsizetype i = 0; i < pages.size(); ++i) {
            const auto points = sizes[i];
            const QSize backing{qCeil(points.width()), qCeil(points.height())};
            const QPageSize size{backing, QString{}, QPageSize::ExactMatch};
            const QPageLayout layout{size, QPageLayout::Portrait, QMarginsF{}, QPageLayout::Point};
            if (!writer.setPageLayout(layout) ||
                writer.pageLayout().fullRectPoints().size() != backing)
                return {{}, failure};
            if (i == 0 ? !painter.begin(&writer) : !writer.newPage())
                return {{}, failure};
            // Qt uses whole points. Align content to the lower left before narrowing both PDF
            // boxes.
            painter.save();
            painter.translate(0, (backing.height() - points.height()) * 10);
            paintSheet(painter, pages[i].scene.get(), points * 10);
            painter.restore();
        }
        if (!painter.end())
            return {{}, failure};
    }
    if (!finalizeQtPages(bytes, sizes))
        return {{}, failure};
    return {std::move(bytes), {}};
}
} // namespace aimora::studio::shell
