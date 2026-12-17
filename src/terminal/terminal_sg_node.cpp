#include "terminal_sg_node.h"

#include <QByteArray>
#include <QFontMetricsF>
#include <QMatrix4x4>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QQuickWindow>
#include <QSGGeometry>
#include <QSGGeometryNode>
#include <QSGMaterial>
#include <QSGMaterialShader>
#include <QSGTexture>
#include <QSGVertexColorMaterial>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

class GlyphAtlasMaterial final : public QSGMaterial {
public:
    GlyphAtlasMaterial()
    {
        setFlag(Blending, true);
    }

    QSGMaterialType *type() const override
    {
        static QSGMaterialType t;
        return &t;
    }

    int compare(const QSGMaterial *other) const override
    {
        const auto *o = static_cast<const GlyphAtlasMaterial *>(other);
        if (texture == o->texture) return 0;
        return texture < o->texture ? -1 : 1;
    }

    QSGMaterialShader *createShader(QSGRendererInterface::RenderMode) const override;

    QSGTexture *texture = nullptr;
};

namespace {

struct GlyphVertex {
    float x, y;
    float u, v;
    float r, g, b, a;
};

const QSGGeometry::AttributeSet &glyphAttributeSet()
{
    static QSGGeometry::Attribute attrs[] = {
        QSGGeometry::Attribute::createWithAttributeType(0, 2, QSGGeometry::FloatType, QSGGeometry::PositionAttribute),
        QSGGeometry::Attribute::createWithAttributeType(1, 2, QSGGeometry::FloatType, QSGGeometry::TexCoordAttribute),
        QSGGeometry::Attribute::createWithAttributeType(2, 4, QSGGeometry::FloatType, QSGGeometry::ColorAttribute),
    };
    static QSGGeometry::AttributeSet set = {3, sizeof(GlyphVertex), attrs};
    return set;
}

/**
 * Custom RHI shader for alpha-tinted terminal glyph quads.
 *
 * Uniform block layout (std140):
 *   offset  0 (64 B): combined model-view-projection matrix (mat4)
 *   offset 64 ( 4 B): inherited scene-graph opacity (float)
 * Sampled image binding 1: RGBA8888 premultiplied glyph atlas texture.
 */
class GlyphAtlasShader final : public QSGMaterialShader {
public:
    GlyphAtlasShader()
    {
        setShaderFileName(VertexStage, QStringLiteral(":/shaders/glyph.vert.qsb"));
        setShaderFileName(FragmentStage, QStringLiteral(":/shaders/glyph.frag.qsb"));
    }

    bool updateUniformData(RenderState &state, QSGMaterial *, QSGMaterial *) override
    {
        QByteArray *buf = state.uniformData();
        bool changed = false;
        if (state.isMatrixDirty()) {
            const QMatrix4x4 m = state.combinedMatrix();
            std::memcpy(buf->data(), m.constData(), 64);
            changed = true;
        }
        if (state.isOpacityDirty()) {
            const float op = state.opacity();
            std::memcpy(buf->data() + 64, &op, 4);
            changed = true;
        }
        return changed;
    }

    void updateSampledImage(RenderState &state, int binding, QSGTexture **texture,
                            QSGMaterial *newMaterial, QSGMaterial *) override
    {
        if (binding == 1 && newMaterial) {
            auto *mat = static_cast<GlyphAtlasMaterial *>(newMaterial);
            *texture = mat->texture;
            if (*texture) {
                (*texture)->commitTextureOperations(state.rhi(), state.resourceUpdateBatch());
            }
        }
    }
};

} // namespace

QSGMaterialShader *GlyphAtlasMaterial::createShader(QSGRendererInterface::RenderMode) const
{
    return new GlyphAtlasShader();
}

TerminalSGNode::TerminalSGNode()
{
    m_bgNode = new QSGGeometryNode();
    auto *bgGeom = new QSGGeometry(QSGGeometry::defaultAttributes_ColoredPoint2D(), 0, 0, QSGGeometry::UnsignedIntType);
    bgGeom->setDrawingMode(QSGGeometry::DrawTriangles);
    m_bgNode->setGeometry(bgGeom);
    m_bgNode->setFlag(QSGNode::OwnsGeometry);
    m_bgNode->setMaterial(new QSGVertexColorMaterial());
    m_bgNode->setFlag(QSGNode::OwnsMaterial);
    appendChildNode(m_bgNode);

    m_glyphNode = new QSGGeometryNode();
    auto *gGeom = new QSGGeometry(glyphAttributeSet(), 0, 0, QSGGeometry::UnsignedIntType);
    gGeom->setDrawingMode(QSGGeometry::DrawTriangles);
    m_glyphNode->setGeometry(gGeom);
    m_glyphNode->setFlag(QSGNode::OwnsGeometry);
    m_glyphMaterial = new GlyphAtlasMaterial();
    m_glyphNode->setMaterial(m_glyphMaterial);
    m_glyphNode->setFlag(QSGNode::OwnsMaterial);
    appendChildNode(m_glyphNode);

    resetAtlas(QStringLiteral("Cascadia Mono"), 13, QFont::Normal, 1.0, 8.0, 18.0, 14.0);
}

TerminalSGNode::~TerminalSGNode()
{
    delete m_atlasTexture;
    m_atlasTexture = nullptr;
}

void TerminalSGNode::ensureAtlasParams(const QString &family, int fontPx, int fontWeight,
                                       qreal dpr, qreal cellW, qreal cellH, qreal baseline)
{
    if (m_cachedFamily != family || m_cachedFontPx != fontPx || m_cachedFontWeight != fontWeight ||
        std::abs(m_cachedDpr - dpr) > 0.01 || std::abs(m_cachedCellW - cellW) > 0.01 ||
        std::abs(m_cachedCellH - cellH) > 0.01) {
        resetAtlas(family, fontPx, fontWeight, dpr, cellW, cellH, baseline);
    }
}

void TerminalSGNode::resetAtlas(const QString &family, int fontPx, int fontWeight,
                                qreal dpr, qreal cellW, qreal cellH, qreal baseline)
{
    m_cachedFamily = family;
    m_cachedFontPx = fontPx;
    m_cachedFontWeight = fontWeight;
    m_cachedDpr = std::max<qreal>(1.0, dpr);
    m_cachedCellW = cellW;
    m_cachedCellH = cellH;
    m_cachedBaseline = baseline;

    m_atlasImage = QImage(kAtlasSize, kAtlasSize, QImage::Format_RGBA8888_Premultiplied);
    m_atlasImage.fill(Qt::transparent);
    m_entries.clear();
    m_penX = 1;
    m_penY = 1;
    m_shelfH = 0;
    m_atlasDirty = true;
}

bool TerminalSGNode::isProceduralPowerline(char32_t cp) noexcept
{
    return cp >= 0xE0B0 && cp <= 0xE0B7;
}

bool TerminalSGNode::isNerdFontPua(char32_t cp) noexcept
{
    return (cp >= 0xE000 && cp <= 0xF8FF) || (cp >= 0xF0000 && cp <= 0xFFFFD);
}

void TerminalSGNode::drawProceduralPowerline(QPainter &painter, char32_t cp, qreal x, qreal y, qreal w, qreal h)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    QPainterPath path;
    const qreal midY = y + h * 0.5;
    const qreal strokeW = std::max<qreal>(1.0, w * 0.12);

    switch (cp) {
    case 0xE0B0: // Right solid triangle
        path.moveTo(x, y);
        path.lineTo(x + w, midY);
        path.lineTo(x, y + h);
        path.closeSubpath();
        painter.fillPath(path, Qt::white);
        break;
    case 0xE0B1: // Right thin chevron
        path.moveTo(x + w * 0.12, y);
        path.lineTo(x + w * 0.88, midY);
        path.lineTo(x + w * 0.12, y + h);
        painter.strokePath(path, QPen(Qt::white, strokeW, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        break;
    case 0xE0B2: // Left solid triangle
        path.moveTo(x + w, y);
        path.lineTo(x, midY);
        path.lineTo(x + w, y + h);
        path.closeSubpath();
        painter.fillPath(path, Qt::white);
        break;
    case 0xE0B3: // Left thin chevron
        path.moveTo(x + w * 0.88, y);
        path.lineTo(x + w * 0.12, midY);
        path.lineTo(x + w * 0.88, y + h);
        painter.strokePath(path, QPen(Qt::white, strokeW, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        break;
    case 0xE0B4: // Right half circle (pill cap)
        path.moveTo(x, y);
        path.arcTo(QRectF(x - w, y, w * 2.0, h), 90.0, -180.0);
        path.closeSubpath();
        painter.fillPath(path, Qt::white);
        break;
    case 0xE0B5: // Right half circle outline
        path.arcMoveTo(QRectF(x - w + strokeW, y + strokeW * 0.5, (w - strokeW) * 2.0, h - strokeW), 90.0);
        path.arcTo(QRectF(x - w + strokeW, y + strokeW * 0.5, (w - strokeW) * 2.0, h - strokeW), 90.0, -180.0);
        painter.strokePath(path, QPen(Qt::white, strokeW));
        break;
    case 0xE0B6: // Left half circle (pill start)
        path.moveTo(x + w, y);
        path.arcTo(QRectF(x, y, w * 2.0, h), 90.0, 180.0);
        path.closeSubpath();
        painter.fillPath(path, Qt::white);
        break;
    case 0xE0B7: // Left half circle outline
        path.arcMoveTo(QRectF(x + strokeW * 0.5, y + strokeW * 0.5, (w - strokeW * 0.5) * 2.0, h - strokeW), 90.0);
        path.arcTo(QRectF(x + strokeW * 0.5, y + strokeW * 0.5, (w - strokeW * 0.5) * 2.0, h - strokeW), 90.0, 180.0);
        painter.strokePath(path, QPen(Qt::white, strokeW));
        break;
    default:
        break;
    }
    painter.restore();
}

const TerminalSGNode::GlyphEntry &TerminalSGNode::getOrRasterize(char32_t cp, bool bold, bool italic, int cellSpan)
{
    const uint8_t style = (bold ? 1u : 0u) | (italic ? 2u : 0u) | (cellSpan == 2 ? 4u : 0u);
    const GlyphKey key{cp, style};
    const auto it = m_entries.find(key);
    if (it != m_entries.end()) {
        return it->second;
    }

    const bool procedural = isProceduralPowerline(cp);
    const bool nerdPua = !procedural && isNerdFontPua(cp);
    const qreal cellPhysW = m_cachedCellW * cellSpan * m_cachedDpr;
    const qreal cellPhysH = m_cachedCellH * m_cachedDpr;

    const int gw = procedural
        ? std::max(1, static_cast<int>(std::lround(cellPhysW)))
        : std::max(1, static_cast<int>(std::ceil(cellPhysW)) + 2);
    const int gh = procedural
        ? std::max(1, static_cast<int>(std::lround(cellPhysH)))
        : std::max(1, static_cast<int>(std::ceil(cellPhysH)) + 2);

    if (m_penX + gw + 1 >= kAtlasSize) {
        m_penX = 1;
        m_penY += m_shelfH + 1;
        m_shelfH = 0;
    }
    if (m_penY + gh + 1 >= kAtlasSize) {
        // Evict the atlas on shelf exhaustion; subsequent misses re-pack on demand.
        m_atlasImage.fill(Qt::transparent);
        m_entries.clear();
        m_penX = 1;
        m_penY = 1;
        m_shelfH = 0;
        ++m_evictionCount;
    }

    QPainter painter(&m_atlasImage);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(m_penX, m_penY, gw, gh, Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);

    if (procedural) {
        drawProceduralPowerline(painter, cp, m_penX, m_penY, static_cast<qreal>(gw), static_cast<qreal>(gh));
    } else {
        QFont font(m_cachedFamily);
        const int targetPx = std::max(8, static_cast<int>(std::lround(m_cachedFontPx * m_cachedDpr)));
        font.setPixelSize(targetPx);
        const QFont::Weight baseWeight = static_cast<QFont::Weight>(m_cachedFontWeight);
        font.setWeight(bold ? std::max(baseWeight, QFont::Bold) : baseWeight);
        font.setItalic(italic);
        font.setHintingPreference(QFont::PreferFullHinting);
        font.setStyleStrategy(static_cast<QFont::StyleStrategy>(
            QFont::PreferAntialias | QFont::NoSubpixelAntialias));

        painter.setRenderHint(QPainter::TextAntialiasing, true);
        const QString text = QString::fromUcs4(&cp, 1);
        if (nerdPua) {
            // Non-mono Nerd Font icons can exceed one cell; scale to fit and center cleanly.
            QFontMetricsF nfm(font);
            const QRectF br = nfm.tightBoundingRect(text);
            if (br.width() > cellPhysW * 0.94 && br.width() > 1.0) {
                const qreal scale = (cellPhysW * 0.92) / br.width();
                font.setPixelSize(std::max(8, static_cast<int>(std::floor(targetPx * scale))));
            }
            painter.setFont(font);
            painter.setPen(Qt::white);
            painter.drawText(QRectF(m_penX + 1.0, m_penY, cellPhysW, cellPhysH), Qt::AlignCenter, text);
        } else {
            painter.setFont(font);
            painter.setPen(Qt::white);
            const qreal baseY = m_penY + std::round(m_cachedBaseline * m_cachedDpr);
            painter.drawText(QPointF(m_penX + 1.0, baseY), text);
        }
    }
    painter.end();

    GlyphEntry entry;
    entry.u0 = static_cast<float>(m_penX) / static_cast<float>(kAtlasSize);
    entry.v0 = static_cast<float>(m_penY) / static_cast<float>(kAtlasSize);
    entry.u1 = static_cast<float>(m_penX + gw) / static_cast<float>(kAtlasSize);
    entry.v1 = static_cast<float>(m_penY + gh) / static_cast<float>(kAtlasSize);
    entry.drawW = static_cast<float>(gw / m_cachedDpr);
    entry.drawH = static_cast<float>(gh / m_cachedDpr);
    entry.offsetX = procedural ? 0.0f : static_cast<float>(-1.0 / m_cachedDpr);

    m_penX += gw + 1;
    m_shelfH = std::max(m_shelfH, gh);
    m_atlasDirty = true;

    return m_entries.emplace(key, entry).first->second;
}

void TerminalSGNode::syncAtlasTexture(QQuickWindow *win)
{
    if (!m_atlasDirty && m_atlasTexture) {
        return;
    }
    delete m_atlasTexture;
    m_atlasTexture = win->createTextureFromImage(m_atlasImage, QQuickWindow::TextureHasAlphaChannel);
    if (m_atlasTexture) {
        m_atlasTexture->setFiltering(QSGTexture::Nearest);
        m_atlasTexture->setHorizontalWrapMode(QSGTexture::ClampToEdge);
        m_atlasTexture->setVerticalWrapMode(QSGTexture::ClampToEdge);
    }
    m_glyphMaterial->texture = m_atlasTexture;
    m_glyphNode->markDirty(QSGNode::DirtyMaterial);
    m_atlasDirty = false;
}

void TerminalSGNode::syncFrame(QQuickWindow *win, const TermRenderSnapshot &snap, const TerminalFrameState &state)
{
    const qreal dpr = std::max<qreal>(1.0, win->effectiveDevicePixelRatio());
    const float invDpr = static_cast<float>(1.0 / dpr);
    auto snapPx = [dpr](qreal v) -> float {
        return static_cast<float>(std::round(v * dpr) / dpr);
    };

    ensureAtlasParams(state.fontFamily, state.fontSize, state.fontWeight,
                      dpr, state.cellW, state.cellH, state.baseline);

    QPoint s0 = state.selStart;
    QPoint s1 = state.selEnd;
    if (s0.y() > s1.y() || (s0.y() == s1.y() && s0.x() > s1.x())) {
        std::swap(s0, s1);
    }

    auto isSelected = [&](int c, int r) -> bool {
        if (!state.hasSelection) return false;
        if (r < s0.y() || r > s1.y()) return false;
        if (r == s0.y() && c < s0.x()) return false;
        if (r == s1.y() && c > s1.x()) return false;
        return true;
    };

    std::vector<QSGGeometry::ColoredPoint2D> bgVerts;
    std::vector<uint32_t> bgIndices;
    std::vector<GlyphVertex> glyphVerts;
    std::vector<uint32_t> glyphIndices;

    bgVerts.reserve(256);
    bgIndices.reserve(384);
    glyphVerts.reserve(static_cast<size_t>(snap.rows * snap.cols) * 2);
    glyphIndices.reserve(static_cast<size_t>(snap.rows * snap.cols) * 3);

    auto pushBgQuad = [&](float x, float y, float w, float h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        // QSGVertexColorMaterial expects premultiplied alpha channels.
        const uint8_t pr = static_cast<uint8_t>((r * a) / 255);
        const uint8_t pg = static_cast<uint8_t>((g * a) / 255);
        const uint8_t pb = static_cast<uint8_t>((b * a) / 255);
        const uint32_t base = static_cast<uint32_t>(bgVerts.size());
        bgVerts.push_back({x, y, pr, pg, pb, a});
        bgVerts.push_back({x + w, y, pr, pg, pb, a});
        bgVerts.push_back({x + w, y + h, pr, pg, pb, a});
        bgVerts.push_back({x, y + h, pr, pg, pb, a});
        bgIndices.push_back(base + 0);
        bgIndices.push_back(base + 1);
        bgIndices.push_back(base + 2);
        bgIndices.push_back(base + 0);
        bgIndices.push_back(base + 2);
        bgIndices.push_back(base + 3);
    };

    auto pushGlyphQuad = [&](float x, float y, const GlyphEntry &ge, float r, float g, float b, float a) {
        const uint32_t base = static_cast<uint32_t>(glyphVerts.size());
        glyphVerts.push_back({x, y, ge.u0, ge.v0, r, g, b, a});
        glyphVerts.push_back({x + ge.drawW, y, ge.u1, ge.v0, r, g, b, a});
        glyphVerts.push_back({x + ge.drawW, y + ge.drawH, ge.u1, ge.v1, r, g, b, a});
        glyphVerts.push_back({x, y + ge.drawH, ge.u0, ge.v1, r, g, b, a});
        glyphIndices.push_back(base + 0);
        glyphIndices.push_back(base + 1);
        glyphIndices.push_back(base + 2);
        glyphIndices.push_back(base + 0);
        glyphIndices.push_back(base + 2);
        glyphIndices.push_back(base + 3);
    };

    const uint32_t defFgArgb = static_cast<uint32_t>(state.defaultFg.rgba());
    const uint32_t defBgOpaqueArgb = 0xFF0F1116u;
    const uint8_t curR = static_cast<uint8_t>(state.cursorColor.red());
    const uint8_t curG = static_cast<uint8_t>(state.cursorColor.green());
    const uint8_t curB = static_cast<uint8_t>(state.cursorColor.blue());

    const int rowCount = std::min(snap.rows, static_cast<int>(snap.visibleLines.size()));
    for (int pass = 0; pass < 2; ++pass) {
        bgVerts.clear();
        bgIndices.clear();
        glyphVerts.clear();
        glyphIndices.clear();

        const quint64 evBefore = m_evictionCount;

        for (int r = 0; r < rowCount; ++r) {
            const auto &cells = snap.visibleLines[static_cast<size_t>(r)].cells;
            const int colCount = std::min(snap.cols, static_cast<int>(cells.size()));
            const float y = snapPx(state.padY + r * state.cellH);

            for (int c = 0; c < colCount; ++c) {
                const TermCell &cell = cells[static_cast<size_t>(c)];
                if (cell.width == 0) continue;

                const int span = (cell.width == 2) ? 2 : 1;
                const float x = snapPx(state.padX + c * state.cellW);
                const float cw = snapPx(state.cellW * span);
                const float ch = snapPx(state.cellH);

                const bool inverse = (cell.attrs & TermCell::AttrInverse) != 0;
                bool hasCustomBg = (cell.attrs & TermCell::AttrDefaultBg) == 0;
                uint32_t fg = (cell.attrs & TermCell::AttrDefaultFg) ? defFgArgb : cell.fg;
                uint32_t bg = hasCustomBg ? cell.bg : defBgOpaqueArgb;

                if (inverse) {
                    std::swap(fg, bg);
                    hasCustomBg = true;
                }

                if (hasCustomBg) {
                    pushBgQuad(x, y, cw, ch,
                               static_cast<uint8_t>((bg >> 16) & 0xFF),
                               static_cast<uint8_t>((bg >> 8) & 0xFF),
                               static_cast<uint8_t>(bg & 0xFF), 255);
                }

                if (isSelected(c, r)) {
                    pushBgQuad(x, y, cw, ch, 88, 166, 255, 86);
                }

                const bool isCursorCell = snap.cursorVisible && r == snap.cursorRow && c == snap.cursorCol;
                if (isCursorCell && state.cursorBlinkOn) {
                    const float singleW = static_cast<float>(state.cellW);
                    if (state.hasFocus) {
                        if (state.cursorShape == QLatin1String("bar")) {
                            pushBgQuad(x, y + 1.0f, std::max(2.0f, 2.0f * invDpr), ch - 2.0f, curR, curG, curB, 240);
                        } else if (state.cursorShape == QLatin1String("underline")) {
                            pushBgQuad(x, y + ch - 3.0f, singleW, 2.0f, curR, curG, curB, 240);
                        } else {
                            pushBgQuad(x, y + 1.0f, singleW, ch - 2.0f, curR, curG, curB, 225);
                            fg = defBgOpaqueArgb;
                        }
                    } else {
                        const float t = 1.0f;
                        pushBgQuad(x, y + 1.0f, singleW, t, 180, 188, 200, 170);
                        pushBgQuad(x, y + ch - 2.0f, singleW, t, 180, 188, 200, 170);
                        pushBgQuad(x, y + 1.0f, t, ch - 2.0f, 180, 188, 200, 170);
                        pushBgQuad(x + singleW - t, y + 1.0f, t, ch - 2.0f, 180, 188, 200, 170);
                    }
                }

                if (!(cell.attrs & TermCell::AttrHidden) && cell.codepoint != U' ' && cell.codepoint != 0) {
                    const float fr = static_cast<float>((fg >> 16) & 0xFF) / 255.0f;
                    const float fgC = static_cast<float>((fg >> 8) & 0xFF) / 255.0f;
                    const float fb = static_cast<float>(fg & 0xFF) / 255.0f;
                    const float fa = (cell.attrs & TermCell::AttrDim) ? 0.58f : 1.0f;

                    const auto &ge = getOrRasterize(
                        cell.codepoint,
                        (cell.attrs & TermCell::AttrBold) != 0,
                        (cell.attrs & TermCell::AttrItalic) != 0,
                        span);
                    pushGlyphQuad(x + ge.offsetX, y, ge, fr, fgC, fb, fa);
                }

                if (cell.attrs & TermCell::AttrUnderline) {
                    pushBgQuad(x, y + ch - 2.0f, cw, 1.0f,
                               static_cast<uint8_t>((fg >> 16) & 0xFF),
                               static_cast<uint8_t>((fg >> 8) & 0xFF),
                               static_cast<uint8_t>(fg & 0xFF), 220);
                }
                if (cell.attrs & TermCell::AttrStrikethrough) {
                    pushBgQuad(x, y + ch * 0.5f, cw, 1.0f,
                               static_cast<uint8_t>((fg >> 16) & 0xFF),
                               static_cast<uint8_t>((fg >> 8) & 0xFF),
                               static_cast<uint8_t>(fg & 0xFF), 200);
                }
            }
        }

        // Inline IME preedit overlay anchored at the active cursor position
        if (!state.preeditText.isEmpty()) {
            float px = static_cast<float>(state.padX + snap.cursorCol * state.cellW);
            const float py = static_cast<float>(state.padY + snap.cursorRow * state.cellH);
            const float cellH = static_cast<float>(state.cellH);
            for (uint cpRaw : state.preeditText.toUcs4()) {
                const char32_t cp = static_cast<char32_t>(cpRaw);
                const int span = std::max(1, TerminalBuffer::charWidth(cp));
                const float cw = static_cast<float>(state.cellW * span);
                pushBgQuad(px, py, cw, cellH, 34, 42, 56, 240);
                pushBgQuad(px, py + cellH - 2.0f, cw, 2.0f, 96, 165, 250, 255);
                const auto &ge = getOrRasterize(cp, false, false, span);
                pushGlyphQuad(px + ge.offsetX, py, ge, 0.96f, 0.97f, 1.0f, 1.0f);
                px += cw;
            }
        }

        // If an atlas eviction occurred mid-frame, rebuild once so all glyph quads use live UVs.
        if (m_evictionCount == evBefore) {
            break;
        }
    }

    // Scrollback thumb along the right margin while viewing scrollback history
    if (snap.maxScrollOffset > 0 && snap.scrollOffset > 0) {
        const float trackH = static_cast<float>(state.itemHeight - 16.0);
        const float thumbH = std::max(
            24.0f,
            trackH * static_cast<float>(snap.rows) / static_cast<float>(snap.rows + snap.maxScrollOffset));
        const float ratio = 1.0f - static_cast<float>(snap.scrollOffset) / static_cast<float>(snap.maxScrollOffset);
        const float thumbY = 8.0f + ratio * (trackH - thumbH);
        pushBgQuad(static_cast<float>(state.itemWidth) - 6.0f, thumbY, 3.0f, thumbH, 160, 174, 192, 140);
    }

    // Upload the glyph atlas only when new glyphs were rasterized this frame.
    syncAtlasTexture(win);

    QSGGeometry *bgGeom = m_bgNode->geometry();
    bgGeom->allocate(static_cast<int>(bgVerts.size()), static_cast<int>(bgIndices.size()));
    if (!bgVerts.empty()) {
        std::memcpy(bgGeom->vertexData(), bgVerts.data(), bgVerts.size() * sizeof(QSGGeometry::ColoredPoint2D));
        std::memcpy(bgGeom->indexData(), bgIndices.data(), bgIndices.size() * sizeof(uint32_t));
    }
    m_bgNode->markDirty(QSGNode::DirtyGeometry);

    QSGGeometry *gGeom = m_glyphNode->geometry();
    gGeom->allocate(static_cast<int>(glyphVerts.size()), static_cast<int>(glyphIndices.size()));
    if (!glyphVerts.empty()) {
        std::memcpy(gGeom->vertexData(), glyphVerts.data(), glyphVerts.size() * sizeof(GlyphVertex));
        std::memcpy(gGeom->indexData(), glyphIndices.data(), glyphIndices.size() * sizeof(uint32_t));
    }
    m_glyphNode->markDirty(QSGNode::DirtyGeometry);
}
