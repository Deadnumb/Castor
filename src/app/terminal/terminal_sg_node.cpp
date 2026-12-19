#include "terminal_sg_node.h"

#include <QByteArray>
#include <QMatrix4x4>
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

const QSGGeometry::AttributeSet &glyphAttributeSet()
{
    static QSGGeometry::Attribute attrs[] = {
        QSGGeometry::Attribute::createWithAttributeType(0, 2, QSGGeometry::FloatType, QSGGeometry::PositionAttribute),
        QSGGeometry::Attribute::createWithAttributeType(1, 2, QSGGeometry::FloatType, QSGGeometry::TexCoordAttribute),
        QSGGeometry::Attribute::createWithAttributeType(2, 4, QSGGeometry::FloatType, QSGGeometry::ColorAttribute),
        QSGGeometry::Attribute::createWithAttributeType(3, 4, QSGGeometry::FloatType, QSGGeometry::UnknownAttribute),
        QSGGeometry::Attribute::createWithAttributeType(4, 1, QSGGeometry::FloatType, QSGGeometry::UnknownAttribute),
    };
    static QSGGeometry::AttributeSet set = {5, sizeof(TerminalSGNode::GlyphVertex), attrs};
    return set;
}

/**
 * Custom RHI shader for terminal glyph quads supporting grayscale masks,
 * ClearType 3x1 RGB LCD subpixel blending, and full-color emoji glyphs.
 *
 * Uniform block layout (std140):
 *   offset  0 (64 B): combined model-view-projection matrix (mat4)
 *   offset 64 ( 4 B): inherited scene-graph opacity (float)
 * Sampled image binding 1: RGBA8888 premultiplied glyph atlas page texture.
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

enum class ResolvedCursorShape : uint8_t {
    Block,
    Underline,
    Bar,
};

ResolvedCursorShape resolveCursorShape(const TermRenderSnapshot &snap, const QString &fallbackShape)
{
    switch (snap.cursorStyle) {
    case TermCursorStyle::Block: return ResolvedCursorShape::Block;
    case TermCursorStyle::Underline: return ResolvedCursorShape::Underline;
    case TermCursorStyle::Bar: return ResolvedCursorShape::Bar;
    case TermCursorStyle::Default: break;
    }
    if (fallbackShape == QLatin1String("bar")) return ResolvedCursorShape::Bar;
    if (fallbackShape == QLatin1String("underline")) return ResolvedCursorShape::Underline;
    return ResolvedCursorShape::Block;
}

float srgbLuma(float r, float g, float b) noexcept
{
    return 0.299f * r + 0.587f * g + 0.114f * b;
}

void appendBgQuad(std::vector<QSGGeometry::ColoredPoint2D> &verts,
                  float x, float y, float w, float h,
                  uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    // QSGVertexColorMaterial expects premultiplied alpha channels.
    const uint8_t pr = static_cast<uint8_t>((r * a) / 255);
    const uint8_t pg = static_cast<uint8_t>((g * a) / 255);
    const uint8_t pb = static_cast<uint8_t>((b * a) / 255);
    verts.push_back({x, y, pr, pg, pb, a});
    verts.push_back({x + w, y, pr, pg, pb, a});
    verts.push_back({x + w, y + h, pr, pg, pb, a});
    verts.push_back({x, y + h, pr, pg, pb, a});
}

void appendIndexedQuadIndices(std::vector<uint32_t> &indices, uint32_t base)
{
    indices.push_back(base + 0);
    indices.push_back(base + 1);
    indices.push_back(base + 2);
    indices.push_back(base + 0);
    indices.push_back(base + 2);
    indices.push_back(base + 3);
}

void normalizeSelection(const QPoint &a, const QPoint &b, QPoint &outStart, QPoint &outEnd)
{
    outStart = a;
    outEnd = b;
    if (outStart.y() > outEnd.y() || (outStart.y() == outEnd.y() && outStart.x() > outEnd.x())) {
        std::swap(outStart, outEnd);
    }
}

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
}

TerminalSGNode::~TerminalSGNode()
{
    for (auto &batch : m_pageBatches) {
        delete batch.texture;
        batch.texture = nullptr;
    }
}

void TerminalSGNode::ensureSharedAtlas(const QString &family, int fontPx, int fontWeight,
                                       qreal dpr, qreal cellW, qreal cellH, qreal baseline)
{
    const bool atlasKeyChanged = !m_atlas
        || m_cachedFamily != family
        || m_cachedFontPx != fontPx
        || m_cachedFontWeight != fontWeight
        || std::abs(m_cachedDpr - dpr) > 0.01;

    if (atlasKeyChanged) {
        m_atlas = SharedGlyphAtlas::acquire(family, fontPx, dpr, fontWeight, cellW, cellH, baseline);
        for (auto &batch : m_pageBatches) {
            delete batch.texture;
            batch.texture = nullptr;
            batch.syncedRevision = 0;
            if (batch.material) {
                batch.material->texture = nullptr;
            }
        }
        m_cachedAtlasGen = 0;
    } else {
        m_atlas->ensureMetrics(cellW, cellH, baseline);
    }
}

void TerminalSGNode::ensurePageBatchCount(size_t neededPages)
{
    while (m_pageBatches.size() < neededPages) {
        PageRenderBatch batch;
        batch.node = new QSGGeometryNode();
        auto *gGeom = new QSGGeometry(glyphAttributeSet(), 0, 0, QSGGeometry::UnsignedIntType);
        gGeom->setDrawingMode(QSGGeometry::DrawTriangles);
        batch.node->setGeometry(gGeom);
        batch.node->setFlag(QSGNode::OwnsGeometry);
        batch.material = new GlyphAtlasMaterial();
        batch.node->setMaterial(batch.material);
        batch.node->setFlag(QSGNode::OwnsMaterial);
        appendChildNode(batch.node);
        m_pageBatches.push_back(std::move(batch));
    }
}

void TerminalSGNode::syncDirtyAtlasPages(QQuickWindow *win)
{
    if (!m_atlas || !win) return;
    const size_t pages = m_atlas->pageCount();
    ensurePageBatchCount(pages);

    for (size_t p = 0; p < pages; ++p) {
        PageRenderBatch &batch = m_pageBatches[p];
        uint64_t nextRev = batch.syncedRevision;
        const QImage img = m_atlas->pageImageIfNewer(p, batch.syncedRevision, nextRev);
        if (img.isNull() && batch.texture) {
            continue;
        }
        if (img.isNull()) {
            continue;
        }
        delete batch.texture;
        batch.texture = win->createTextureFromImage(img, QQuickWindow::TextureHasAlphaChannel);
        if (batch.texture) {
            batch.texture->setFiltering(QSGTexture::Nearest);
            batch.texture->setHorizontalWrapMode(QSGTexture::ClampToEdge);
            batch.texture->setVerticalWrapMode(QSGTexture::ClampToEdge);
        }
        batch.material->texture = batch.texture;
        batch.syncedRevision = nextRev;
        batch.node->markDirty(QSGNode::DirtyMaterial);
    }
}

void TerminalSGNode::rebuildRow(int row,
                                const TermRenderSnapshot &snap,
                                const TerminalFrameState &state,
                                qreal dpr,
                                bool hasSelection,
                                const QPoint &selStartNorm,
                                const QPoint &selEndNorm,
                                bool cursorBlinkVisible,
                                RowGeometryCache &cache)
{
    cache.bgVerts.clear();
    cache.glyphQuads.clear();

    if (row < 0 || row >= static_cast<int>(snap.visibleLines.size())) {
        return;
    }

    const float invDpr = static_cast<float>(1.0 / dpr);
    auto snapPx = [dpr](qreal v) -> float {
        return static_cast<float>(std::round(v * dpr) / dpr);
    };

    const uint32_t defFgArgb = static_cast<uint32_t>(state.defaultFg.rgba());
    const QColor defBgColor = state.defaultBg.isValid() ? state.defaultBg : QColor(0x13, 0x15, 0x1A);
    const uint32_t defBgOpaqueArgb = 0xFF000000u | (static_cast<uint32_t>(defBgColor.rgb()) & 0x00FFFFFFu);
    const float defBgR = static_cast<float>(defBgColor.redF());
    const float defBgG = static_cast<float>(defBgColor.greenF());
    const float defBgB = static_cast<float>(defBgColor.blueF());
    const float defBgA = static_cast<float>(defBgColor.alphaF());
    const bool lightThemeBg = srgbLuma(defBgR, defBgG, defBgB) > 0.55f;

    static constexpr uint8_t kSelR = 0x3B;
    static constexpr uint8_t kSelG = 0x82;
    static constexpr uint8_t kSelB = 0xF6;
    const uint8_t selAlphaByte = lightThemeBg ? static_cast<uint8_t>(96) : static_cast<uint8_t>(118);
    const float selR = static_cast<float>(kSelR) / 255.0f;
    const float selG = static_cast<float>(kSelG) / 255.0f;
    const float selB = static_cast<float>(kSelB) / 255.0f;
    const float selA = static_cast<float>(selAlphaByte) / 255.0f;

    const uint8_t curR = static_cast<uint8_t>(state.cursorColor.red());
    const uint8_t curG = static_cast<uint8_t>(state.cursorColor.green());
    const uint8_t curB = static_cast<uint8_t>(state.cursorColor.blue());
    const float curRf = static_cast<float>(curR) / 255.0f;
    const float curGf = static_cast<float>(curG) / 255.0f;
    const float curBf = static_cast<float>(curB) / 255.0f;
    const uint32_t blockCursorFgArgb = (srgbLuma(curRf, curGf, curBf) > 0.50f) ? 0xFF0F1116u : 0xFFF8FAFCu;

    const ResolvedCursorShape cursorShape = resolveCursorShape(snap, state.cursorShape);
    const float barCursorW = std::max(2.0f * invDpr, snapPx(2.0));
    const float ulCursorH = std::max(2.0f * invDpr, snapPx(2.0));

    auto isSelected = [&](int c, int r) -> bool {
        if (!hasSelection) return false;
        if (r < selStartNorm.y() || r > selEndNorm.y()) return false;
        if (r == selStartNorm.y() && c < selStartNorm.x()) return false;
        if (r == selEndNorm.y() && c > selEndNorm.x()) return false;
        return true;
    };

    auto pushGlyphQuad = [&](float x, float y, const SharedGlyphEntry &ge,
                             float fgR, float fgG, float fgB, float fgA,
                             float bgR, float bgG, float bgB, float bgA) {
        GlyphQuad q;
        q.page = static_cast<uint32_t>(std::max(0, ge.pageIndex));
        q.v[0] = {x, y, ge.u0, ge.v0, fgR, fgG, fgB, fgA, bgR, bgG, bgB, bgA, ge.mode};
        q.v[1] = {x + ge.drawW, y, ge.u1, ge.v0, fgR, fgG, fgB, fgA, bgR, bgG, bgB, bgA, ge.mode};
        q.v[2] = {x + ge.drawW, y + ge.drawH, ge.u1, ge.v1, fgR, fgG, fgB, fgA, bgR, bgG, bgB, bgA, ge.mode};
        q.v[3] = {x, y + ge.drawH, ge.u0, ge.v1, fgR, fgG, fgB, fgA, bgR, bgG, bgB, bgA, ge.mode};
        cache.glyphQuads.push_back(q);
    };

    const auto &cells = snap.visibleLines[static_cast<size_t>(row)].cells;
    const int colCount = std::min(snap.cols, static_cast<int>(cells.size()));
    const float y = snapPx(state.padY + row * state.cellH);
    const float ch = snapPx(state.cellH);

    for (int c = 0; c < colCount; ++c) {
        const TermCell &cell = cells[static_cast<size_t>(c)];
        if (cell.width == 0) continue;

        const int span = (cell.width == 2) ? 2 : 1;
        const float x = snapPx(state.padX + c * state.cellW);
        const float cw = snapPx(state.cellW * span);

        const bool inverse = (cell.attrs & TermCell::AttrInverse) != 0;
        bool hasCustomBg = (cell.attrs & TermCell::AttrDefaultBg) == 0;
        uint32_t fg = (cell.attrs & TermCell::AttrDefaultFg) ? defFgArgb : cell.fg;
        uint32_t bg = hasCustomBg ? cell.bg : defBgOpaqueArgb;

        if (inverse) {
            std::swap(fg, bg);
            hasCustomBg = true;
        }

        float cellBgR = defBgR;
        float cellBgG = defBgG;
        float cellBgB = defBgB;
        float cellBgA = defBgA;

        if (hasCustomBg) {
            const uint8_t br = static_cast<uint8_t>((bg >> 16) & 0xFF);
            const uint8_t bgC = static_cast<uint8_t>((bg >> 8) & 0xFF);
            const uint8_t bb = static_cast<uint8_t>(bg & 0xFF);
            appendBgQuad(cache.bgVerts, x, y, cw, ch, br, bgC, bb, 255);
            cellBgR = static_cast<float>(br) / 255.0f;
            cellBgG = static_cast<float>(bgC) / 255.0f;
            cellBgB = static_cast<float>(bb) / 255.0f;
            cellBgA = 1.0f;
        }

        if (isSelected(c, row)) {
            appendBgQuad(cache.bgVerts, x, y, cw, ch, kSelR, kSelG, kSelB, selAlphaByte);
            if (cellBgA >= 0.98f) {
                cellBgR = cellBgR * (1.0f - selA) + selR * selA;
                cellBgG = cellBgG * (1.0f - selA) + selG * selA;
                cellBgB = cellBgB * (1.0f - selA) + selB * selA;
            }
        }

        bool hasOverlayDecoration = (cell.attrs & (TermCell::AttrStrikethrough | TermCell::AttrUnderline)) != 0;
        const bool isCursorCell = snap.cursorVisible && row == snap.cursorRow && c == snap.cursorCol;
        if (isCursorCell && cursorBlinkVisible) {
            const float singleW = snapPx(state.cellW);
            if (state.hasFocus) {
                if (cursorShape == ResolvedCursorShape::Bar) {
                    appendBgQuad(cache.bgVerts, x, y + invDpr, barCursorW, ch - 2.0f * invDpr, curR, curG, curB, 250);
                    hasOverlayDecoration = true;
                } else if (cursorShape == ResolvedCursorShape::Underline) {
                    appendBgQuad(cache.bgVerts, x, y + ch - ulCursorH, singleW, ulCursorH, curR, curG, curB, 250);
                    hasOverlayDecoration = true;
                } else {
                    appendBgQuad(cache.bgVerts, x, y, singleW, ch, curR, curG, curB, 240);
                    fg = blockCursorFgArgb;
                    if (cellBgA >= 0.98f) {
                        const float ca = 240.0f / 255.0f;
                        cellBgR = cellBgR * (1.0f - ca) + curRf * ca;
                        cellBgG = cellBgG * (1.0f - ca) + curGf * ca;
                        cellBgB = cellBgB * (1.0f - ca) + curBf * ca;
                    }
                }
            } else {
                const float t = invDpr;
                const uint8_t hr = lightThemeBg ? 88 : 180;
                const uint8_t hg = lightThemeBg ? 98 : 188;
                const uint8_t hb = lightThemeBg ? 116 : 200;
                appendBgQuad(cache.bgVerts, x, y + t, singleW, t, hr, hg, hb, 175);
                appendBgQuad(cache.bgVerts, x, y + ch - 2.0f * t, singleW, t, hr, hg, hb, 175);
                appendBgQuad(cache.bgVerts, x, y + t, t, ch - 2.0f * t, hr, hg, hb, 175);
                appendBgQuad(cache.bgVerts, x + singleW - t, y + t, t, ch - 2.0f * t, hr, hg, hb, 175);
                hasOverlayDecoration = true;
            }
        }

        if (cell.attrs & TermCell::AttrUnderline) {
            appendBgQuad(cache.bgVerts, x, y + ch - std::max(1.0f, 2.0f * invDpr), cw, std::max(1.0f, invDpr),
                         static_cast<uint8_t>((fg >> 16) & 0xFF),
                         static_cast<uint8_t>((fg >> 8) & 0xFF),
                         static_cast<uint8_t>(fg & 0xFF), 220);
        }
        if (cell.attrs & TermCell::AttrStrikethrough) {
            appendBgQuad(cache.bgVerts, x, snapPx(y + ch * 0.5f), cw, std::max(1.0f, invDpr),
                         static_cast<uint8_t>((fg >> 16) & 0xFF),
                         static_cast<uint8_t>((fg >> 8) & 0xFF),
                         static_cast<uint8_t>(fg & 0xFF), 200);
        }

        const QString &grapheme = cell.grapheme;
        const bool hasGlyph = !(cell.attrs & TermCell::AttrHidden) &&
                              (!grapheme.isEmpty() || (cell.codepoint != U' ' && cell.codepoint != 0));
        if (hasGlyph) {
            const float fr = static_cast<float>((fg >> 16) & 0xFF) / 255.0f;
            const float fgC = static_cast<float>((fg >> 8) & 0xFF) / 255.0f;
            const float fb = static_cast<float>(fg & 0xFF) / 255.0f;
            const float fa = (cell.attrs & TermCell::AttrDim) ? 0.58f : 1.0f;

            const SharedGlyphEntry ge = m_atlas->getOrRasterize(
                grapheme,
                cell.codepoint,
                (cell.attrs & TermCell::AttrBold) != 0,
                (cell.attrs & TermCell::AttrItalic) != 0,
                span);
            if (!ge.empty) {
                const float glyphBgA = hasOverlayDecoration ? 0.0f : cellBgA;
                pushGlyphQuad(x + ge.offsetX, y + ge.offsetY, ge,
                              fr, fgC, fb, fa,
                              cellBgR, cellBgG, cellBgB, glyphBgA);
            }
        }
    }

    // Inline IME preedit overlay attached to the active cursor row
    if (!state.preeditText.isEmpty() && row == snap.cursorRow) {
        float px = snapPx(state.padX + snap.cursorCol * state.cellW);
        for (uint cpRaw : state.preeditText.toUcs4()) {
            const char32_t cp = static_cast<char32_t>(cpRaw);
            const int span = std::max(1, TerminalBuffer::charWidth(cp));
            const float cw = snapPx(state.cellW * span);
            appendBgQuad(cache.bgVerts, px, y, cw, ch, 34, 42, 56, 255);
            appendBgQuad(cache.bgVerts, px, y + ch - ulCursorH, cw, ulCursorH, 96, 165, 250, 255);
            const SharedGlyphEntry ge = m_atlas->getOrRasterize(QString(), cp, false, false, span);
            if (!ge.empty) {
                pushGlyphQuad(px + ge.offsetX, y + ge.offsetY, ge,
                              0.96f, 0.97f, 1.0f, 1.0f,
                              34.0f / 255.0f, 42.0f / 255.0f, 56.0f / 255.0f, 1.0f);
            }
            px += cw;
        }
    }
}

void TerminalSGNode::uploadBatches(const TermRenderSnapshot &snap, const TerminalFrameState &state)
{
    m_bgVerts.clear();
    m_bgIndices.clear();
    for (auto &batch : m_pageBatches) {
        batch.verts.clear();
        batch.indices.clear();
    }

    size_t totalBgVerts = 4;
    for (const auto &rc : m_rowCache) {
        totalBgVerts += rc.bgVerts.size();
    }
    m_bgVerts.reserve(totalBgVerts);
    m_bgIndices.reserve((totalBgVerts / 4) * 6);

    for (const auto &rc : m_rowCache) {
        const size_t n = rc.bgVerts.size();
        for (size_t i = 0; i + 3 < n; i += 4) {
            const uint32_t base = static_cast<uint32_t>(m_bgVerts.size());
            m_bgVerts.insert(m_bgVerts.end(), rc.bgVerts.begin() + static_cast<ptrdiff_t>(i),
                             rc.bgVerts.begin() + static_cast<ptrdiff_t>(i + 4));
            appendIndexedQuadIndices(m_bgIndices, base);
        }

        for (const GlyphQuad &q : rc.glyphQuads) {
            ensurePageBatchCount(static_cast<size_t>(q.page) + 1);
            PageRenderBatch &batch = m_pageBatches[q.page];
            const uint32_t base = static_cast<uint32_t>(batch.verts.size());
            batch.verts.insert(batch.verts.end(), q.v, q.v + 4);
            appendIndexedQuadIndices(batch.indices, base);
        }
    }

    // Scrollback thumb along the right margin while viewing history
    if (snap.maxScrollOffset > 0 && snap.scrollOffset > 0) {
        const float trackH = static_cast<float>(state.itemHeight - 16.0);
        const float thumbH = std::max(
            24.0f,
            trackH * static_cast<float>(snap.rows) / static_cast<float>(snap.rows + snap.maxScrollOffset));
        const float ratio = 1.0f - static_cast<float>(snap.scrollOffset) / static_cast<float>(snap.maxScrollOffset);
        const float thumbY = 8.0f + ratio * (trackH - thumbH);
        const uint32_t base = static_cast<uint32_t>(m_bgVerts.size());
        appendBgQuad(m_bgVerts, static_cast<float>(state.itemWidth) - 6.0f, thumbY, 3.0f, thumbH, 160, 174, 192, 140);
        appendIndexedQuadIndices(m_bgIndices, base);
    }

    QSGGeometry *bgGeom = m_bgNode->geometry();
    bgGeom->allocate(static_cast<int>(m_bgVerts.size()), static_cast<int>(m_bgIndices.size()));
    if (!m_bgVerts.empty()) {
        std::memcpy(bgGeom->vertexData(), m_bgVerts.data(), m_bgVerts.size() * sizeof(QSGGeometry::ColoredPoint2D));
        std::memcpy(bgGeom->indexData(), m_bgIndices.data(), m_bgIndices.size() * sizeof(uint32_t));
    }
    m_bgNode->markDirty(QSGNode::DirtyGeometry);

    for (auto &batch : m_pageBatches) {
        QSGGeometry *gGeom = batch.node->geometry();
        const int targetVerts = static_cast<int>(batch.verts.size());
        const int targetIdx = static_cast<int>(batch.indices.size());
        if (targetVerts == 0 && gGeom->vertexCount() == 0) {
            continue;
        }
        gGeom->allocate(targetVerts, targetIdx);
        if (!batch.verts.empty()) {
            std::memcpy(gGeom->vertexData(), batch.verts.data(), batch.verts.size() * sizeof(GlyphVertex));
            std::memcpy(gGeom->indexData(), batch.indices.data(), batch.indices.size() * sizeof(uint32_t));
        }
        batch.node->markDirty(QSGNode::DirtyGeometry);
    }
}

void TerminalSGNode::syncFrame(QQuickWindow *win, const TermRenderSnapshot &snap, const TerminalFrameState &state)
{
    const qreal dpr = std::max<qreal>(1.0, win->effectiveDevicePixelRatio());
    const qreal clampedPreview = std::max<qreal>(0.25, state.previewScale);

    if (std::abs(m_cachedPreviewScale - clampedPreview) > 0.0005 ||
        std::abs(m_cachedPadX - state.padX) > 0.01 ||
        std::abs(m_cachedPadY - state.padY) > 0.01) {
        QMatrix4x4 mat;
        if (std::abs(clampedPreview - 1.0) > 0.0005) {
            mat.translate(static_cast<float>(state.padX), static_cast<float>(state.padY));
            mat.scale(static_cast<float>(clampedPreview), static_cast<float>(clampedPreview), 1.0f);
            mat.translate(static_cast<float>(-state.padX), static_cast<float>(-state.padY));
        }
        setMatrix(mat);
        m_cachedPreviewScale = clampedPreview;
    }

    ensureSharedAtlas(state.fontFamily, state.fontSize, state.fontWeight,
                      dpr, state.cellW, state.cellH, state.baseline);

    const int rowCount = std::min(snap.rows, static_cast<int>(snap.visibleLines.size()));
    const bool cursorBlinkVisible = !snap.cursorBlink || state.cursorBlinkOn;
    const uint64_t atlasGen = m_atlas->generation();

    const bool metricsOrThemeChanged =
        m_cachedFamily != state.fontFamily ||
        m_cachedFontPx != state.fontSize ||
        m_cachedFontWeight != state.fontWeight ||
        std::abs(m_cachedDpr - dpr) > 0.01 ||
        std::abs(m_cachedCellW - state.cellW) > 0.01 ||
        std::abs(m_cachedCellH - state.cellH) > 0.01 ||
        std::abs(m_cachedBaseline - state.baseline) > 0.01 ||
        std::abs(m_cachedPadX - state.padX) > 0.01 ||
        std::abs(m_cachedPadY - state.padY) > 0.01 ||
        m_cachedDefaultFg != state.defaultFg ||
        m_cachedDefaultBg != state.defaultBg ||
        m_cachedCursorColor != state.cursorColor ||
        m_cachedCursorShape != state.cursorShape ||
        m_cachedAtlasGen != atlasGen ||
        m_lastCols != snap.cols ||
        m_lastRows != rowCount ||
        static_cast<int>(m_rowCache.size()) != rowCount;

    const bool fullRebuild = snap.allDirty || metricsOrThemeChanged;

    QPoint selStartNorm{-1, -1};
    QPoint selEndNorm{-1, -1};
    normalizeSelection(state.selStart, state.selEnd, selStartNorm, selEndNorm);

    QPoint prevSelStartNorm{-1, -1};
    QPoint prevSelEndNorm{-1, -1};
    normalizeSelection(m_lastSelStart, m_lastSelEnd, prevSelStartNorm, prevSelEndNorm);

    const bool scrollIndicatorChanged =
        (m_lastScrollOffset != snap.scrollOffset) ||
        (m_lastMaxScrollOffset != snap.maxScrollOffset) ||
        (std::abs(m_cachedItemW - state.itemWidth) > 0.01) ||
        (std::abs(m_cachedItemH - state.itemHeight) > 0.01);

    m_rowCache.resize(static_cast<size_t>(std::max(0, rowCount)));
    m_rowDirtyMask.assign(static_cast<size_t>(std::max(0, rowCount)), fullRebuild ? uint8_t{1} : uint8_t{0});

    if (!fullRebuild) {
        const size_t dirtyLimit = std::min(m_rowDirtyMask.size(), snap.dirtyRows.size());
        for (size_t r = 0; r < dirtyLimit; ++r) {
            if (snap.dirtyRows[r] != 0) {
                m_rowDirtyMask[r] = 1u;
            }
        }

        const bool cursorStateChanged =
            m_lastCursorRow != snap.cursorRow ||
            m_lastCursorCol != snap.cursorCol ||
            m_lastCursorVisible != snap.cursorVisible ||
            m_lastCursorBlinkVisible != cursorBlinkVisible ||
            m_lastHasFocus != state.hasFocus ||
            m_lastPreeditText != state.preeditText;
        if (cursorStateChanged) {
            if (m_lastCursorRow >= 0 && m_lastCursorRow < rowCount) {
                m_rowDirtyMask[static_cast<size_t>(m_lastCursorRow)] = 1u;
            }
            if (snap.cursorRow >= 0 && snap.cursorRow < rowCount) {
                m_rowDirtyMask[static_cast<size_t>(snap.cursorRow)] = 1u;
            }
        }

        const bool selectionChanged =
            m_lastHasSelection != state.hasSelection ||
            m_lastSelStart != state.selStart ||
            m_lastSelEnd != state.selEnd;
        if (selectionChanged) {
            auto markRange = [&](int y0, int y1) {
                const int lo = std::max(0, std::min(y0, y1));
                const int hi = std::min(rowCount - 1, std::max(y0, y1));
                for (int r = lo; r <= hi; ++r) {
                    m_rowDirtyMask[static_cast<size_t>(r)] = 1u;
                }
            };
            if (m_lastHasSelection) markRange(prevSelStartNorm.y(), prevSelEndNorm.y());
            if (state.hasSelection) markRange(selStartNorm.y(), selEndNorm.y());
        }
    }

    bool anyRowRebuilt = false;
    for (int pass = 0; pass < 2; ++pass) {
        const uint64_t genBefore = m_atlas->generation();
        for (int r = 0; r < rowCount; ++r) {
            if (m_rowDirtyMask[static_cast<size_t>(r)] != 0) {
                rebuildRow(r, snap, state, dpr,
                           state.hasSelection, selStartNorm, selEndNorm,
                           cursorBlinkVisible, m_rowCache[static_cast<size_t>(r)]);
                anyRowRebuilt = true;
            }
        }
        if (m_atlas->generation() == genBefore) {
            break;
        }
        std::fill(m_rowDirtyMask.begin(), m_rowDirtyMask.end(), uint8_t{1});
    }

    syncDirtyAtlasPages(win);

    if (fullRebuild || anyRowRebuilt || scrollIndicatorChanged) {
        uploadBatches(snap, state);
    }

    m_cachedFamily = state.fontFamily;
    m_cachedFontPx = state.fontSize;
    m_cachedFontWeight = state.fontWeight;
    m_cachedDpr = dpr;
    m_cachedCellW = state.cellW;
    m_cachedCellH = state.cellH;
    m_cachedBaseline = state.baseline;
    m_cachedPadX = state.padX;
    m_cachedPadY = state.padY;
    m_cachedItemW = state.itemWidth;
    m_cachedItemH = state.itemHeight;
    m_cachedDefaultFg = state.defaultFg;
    m_cachedDefaultBg = state.defaultBg;
    m_cachedCursorColor = state.cursorColor;
    m_cachedCursorShape = state.cursorShape;
    m_cachedAtlasGen = m_atlas->generation();

    m_lastCols = snap.cols;
    m_lastRows = rowCount;
    m_lastCursorRow = snap.cursorRow;
    m_lastCursorCol = snap.cursorCol;
    m_lastCursorVisible = snap.cursorVisible;
    m_lastCursorBlinkVisible = cursorBlinkVisible;
    m_lastHasFocus = state.hasFocus;
    m_lastHasSelection = state.hasSelection;
    m_lastSelStart = state.selStart;
    m_lastSelEnd = state.selEnd;
    m_lastPreeditText = state.preeditText;
    m_lastScrollOffset = snap.scrollOffset;
    m_lastMaxScrollOffset = snap.maxScrollOffset;
}
