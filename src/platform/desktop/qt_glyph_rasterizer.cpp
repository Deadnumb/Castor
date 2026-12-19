#include "platform/desktop/qt_glyph_rasterizer.h"

#ifdef Q_OS_WIN
#include "platform/desktop/win_dwrite_rasterizer.h"
#endif

#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace {

void drawProceduralPowerlinePath(QPainter &painter, char32_t cp, qreal w, qreal h)
{
    painter.setRenderHint(QPainter::Antialiasing, true);
    QPainterPath path;
    const qreal midY = h * 0.5;
    const qreal strokeW = std::max<qreal>(1.0, w * 0.12);

    switch (cp) {
    case 0xE0B0: // Right solid triangle
        path.moveTo(0.0, 0.0);
        path.lineTo(w, midY);
        path.lineTo(0.0, h);
        path.closeSubpath();
        painter.fillPath(path, Qt::white);
        break;
    case 0xE0B1: // Right thin chevron
        path.moveTo(w * 0.12, 0.0);
        path.lineTo(w * 0.88, midY);
        path.lineTo(w * 0.12, h);
        painter.strokePath(path, QPen(Qt::white, strokeW, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        break;
    case 0xE0B2: // Left solid triangle
        path.moveTo(w, 0.0);
        path.lineTo(0.0, midY);
        path.lineTo(w, h);
        path.closeSubpath();
        painter.fillPath(path, Qt::white);
        break;
    case 0xE0B3: // Left thin chevron
        path.moveTo(w * 0.88, 0.0);
        path.lineTo(w * 0.12, midY);
        path.lineTo(w * 0.88, h);
        painter.strokePath(path, QPen(Qt::white, strokeW, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        break;
    case 0xE0B4: // Right half circle (pill cap)
        path.moveTo(0.0, 0.0);
        path.arcTo(QRectF(-w, 0.0, w * 2.0, h), 90.0, -180.0);
        path.closeSubpath();
        painter.fillPath(path, Qt::white);
        break;
    case 0xE0B5: // Right half circle outline
        path.arcMoveTo(QRectF(-w + strokeW, strokeW * 0.5, (w - strokeW) * 2.0, h - strokeW), 90.0);
        path.arcTo(QRectF(-w + strokeW, strokeW * 0.5, (w - strokeW) * 2.0, h - strokeW), 90.0, -180.0);
        painter.strokePath(path, QPen(Qt::white, strokeW));
        break;
    case 0xE0B6: // Left half circle (pill start)
        path.moveTo(w, 0.0);
        path.arcTo(QRectF(0.0, 0.0, w * 2.0, h), 90.0, 180.0);
        path.closeSubpath();
        painter.fillPath(path, Qt::white);
        break;
    case 0xE0B7: // Left half circle outline
        path.arcMoveTo(QRectF(strokeW * 0.5, strokeW * 0.5, (w - strokeW * 0.5) * 2.0, h - strokeW), 90.0);
        path.arcTo(QRectF(strokeW * 0.5, strokeW * 0.5, (w - strokeW * 0.5) * 2.0, h - strokeW), 90.0, 180.0);
        painter.strokePath(path, QPen(Qt::white, strokeW));
        break;
    default:
        break;
    }
}

} // namespace

GlyphRasterResult GlyphRasterizer::rasterizeProceduralPowerline(char32_t cp, qreal physW, qreal physH)
{
    const int gw = std::max(1, static_cast<int>(std::lround(physW)));
    const int gh = std::max(1, static_cast<int>(std::lround(physH)));

    QImage img(gw, gh, QImage::Format_RGBA8888_Premultiplied);
    img.fill(Qt::transparent);

    QPainter painter(&img);
    drawProceduralPowerlinePath(painter, cp, static_cast<qreal>(gw), static_cast<qreal>(gh));
    painter.end();

    GlyphRasterResult res;
    res.width = gw;
    res.height = gh;
    res.offsetX = 0;
    res.offsetY = 0;
    res.isSubpixelRgb = false;
    res.isColorBgra = false;
    res.image = std::move(img);
    return res;
}

std::unique_ptr<GlyphRasterizer> GlyphRasterizer::createPlatformRasterizer()
{
#ifdef Q_OS_WIN
    auto dwrite = std::make_unique<WinDWriteRasterizer>();
    if (dwrite->isValid()) {
        return dwrite;
    }
#endif
    return std::make_unique<QtGlyphRasterizer>();
}

QtGlyphRasterizer::QtGlyphRasterizer() = default;

void QtGlyphRasterizer::configure(const QString &family, int fontPx, int fontWeight,
                                  qreal dpr, qreal cellW, qreal cellH, qreal baseline)
{
    m_family = family;
    m_fontPx = fontPx;
    m_fontWeight = fontWeight;
    m_dpr = std::max<qreal>(1.0, dpr);
    m_cellW = cellW;
    m_cellH = cellH;
    m_baseline = baseline;
}

GlyphRasterResult QtGlyphRasterizer::rasterize(const QString &text, char32_t primaryCp,
                                               bool bold, bool italic, int cellSpan)
{
    if (text.isEmpty()) {
        return {};
    }

    const int span = std::max(1, cellSpan);
    const qreal cellPhysW = m_cellW * span * m_dpr;
    const qreal cellPhysH = m_cellH * m_dpr;

    if (text.size() == 1 && isProceduralPowerline(primaryCp)) {
        return rasterizeProceduralPowerline(primaryCp, cellPhysW, cellPhysH);
    }

    const bool nerdPua = isNerdFontPua(primaryCp);
    const int padLeft = 1;
    const int padRight = italic ? 4 : 2;
    const int canvasW = std::max(1, static_cast<int>(std::ceil(cellPhysW)) + padLeft + padRight);
    const int canvasH = std::max(1, static_cast<int>(std::ceil(cellPhysH)) + 2);

    QImage canvas(canvasW, canvasH, QImage::Format_RGBA8888_Premultiplied);
    canvas.fill(Qt::transparent);

    QFont font(m_family);
    const int targetPx = std::max(8, static_cast<int>(std::lround(m_fontPx * m_dpr)));
    font.setPixelSize(targetPx);
    const QFont::Weight baseWeight = static_cast<QFont::Weight>(m_fontWeight);
    font.setWeight(bold ? std::max(baseWeight, QFont::Bold) : baseWeight);
    font.setItalic(italic);
    font.setHintingPreference(QFont::PreferFullHinting);
    font.setStyleStrategy(static_cast<QFont::StyleStrategy>(
        QFont::PreferAntialias | QFont::NoSubpixelAntialias));

    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    if (nerdPua) {
        // Fit-scale non-mono Nerd Font icons so they center cleanly without bleeding across cells.
        QFontMetricsF nfm(font);
        const QRectF br = nfm.tightBoundingRect(text);
        qreal scale = 1.0;
        if (br.width() > cellPhysW * 0.94 && br.width() > 1.0) {
            scale = std::min(scale, (cellPhysW * 0.92) / br.width());
        }
        if (br.height() > cellPhysH * 0.92 && br.height() > 1.0) {
            scale = std::min(scale, (cellPhysH * 0.90) / br.height());
        }
        if (scale < 0.999) {
            font.setPixelSize(std::max(8, static_cast<int>(std::floor(targetPx * scale))));
        }
        painter.setFont(font);
        painter.setPen(Qt::white);
        painter.drawText(QRectF(static_cast<qreal>(padLeft), 0.0, cellPhysW, cellPhysH), Qt::AlignCenter, text);
    } else {
        painter.setFont(font);
        painter.setPen(Qt::white);
        const qreal baseY = std::round(m_baseline * m_dpr);
        painter.drawText(QPointF(static_cast<qreal>(padLeft), baseY), text);
    }
    painter.end();

    // Scan once to find the tight non-transparent bounding box and detect full-color emoji glyphs.
    int minX = canvasW;
    int minY = canvasH;
    int maxX = -1;
    int maxY = -1;
    bool hasColorPixels = false;

    for (int y = 0; y < canvasH; ++y) {
        const uchar *row = canvas.constScanLine(y);
        for (int x = 0; x < canvasW; ++x) {
            const int r = row[x * 4 + 0];
            const int g = row[x * 4 + 1];
            const int b = row[x * 4 + 2];
            const int a = row[x * 4 + 3];
            if (a == 0) {
                continue;
            }
            minX = std::min(minX, x);
            minY = std::min(minY, y);
            maxX = std::max(maxX, x);
            maxY = std::max(maxY, y);

            if (!hasColorPixels) {
                const int maxRgb = std::max({r, g, b});
                if (std::abs(r - g) > 3 || std::abs(g - b) > 3 || (a > 24 && maxRgb + 12 < a)) {
                    hasColorPixels = true;
                }
            }
        }
    }

    if (maxX < minX || maxY < minY) {
        return {};
    }

    const int cropW = maxX - minX + 1;
    const int cropH = maxY - minY + 1;

    GlyphRasterResult res;
    res.width = cropW;
    res.height = cropH;
    res.offsetX = minX - padLeft;
    res.offsetY = minY;
    res.isSubpixelRgb = false;
    res.isColorBgra = hasColorPixels;
    res.image = canvas.copy(minX, minY, cropW, cropH);
    return res;
}
