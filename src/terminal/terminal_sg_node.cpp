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
    float fgR, fgG, fgB, fgA;
    float bgR, bgG, bgB, bgA;
    float mode;
};

const QSGGeometry::AttributeSet &glyphAttributeSet()
{
    static QSGGeometry::Attribute attrs[] = {
        QSGGeometry::Attribute::createWithAttributeType(0, 2, QSGGeometry::FloatType, QSGGeometry::PositionAttribute),
        QSGGeometry::Attribute::createWithAttributeType(1, 2, QSGGeometry::FloatType, QSGGeometry::TexCoordAttribute),
        QSGGeometry::Attribute::createWithAttributeType(2, 4, QSGGeometry::FloatType, QSGGeometry::ColorAttribute),
        QSGGeometry::Attribute::createWithAttributeType(3, 4, QSGGeometry::FloatType, QSGGeometry::UnknownAttribute),
        QSGGeometry::Attribute::createWithAttributeType(4, 1, QSGGeometry::FloatType, QSGGeometry::UnknownAttribute),
    };
    static QSGGeometry::AttributeSet set = {5, sizeof(GlyphVertex), attrs};
    return set;
}

/**
 * Custom RHI shader for terminal glyph quads supporting grayscale masks,
 * ClearType 3x1 RGB LCD subpixel blending, and full-color emoji glyphs.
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

enum class ResolvedCursorShape : uint8_t {
    Block,
    Underline,
    Bar,
};

template <typename SnapT>
ResolvedCursorShape resolveCursorShape(const SnapT &snap, const QString &fallbackShape)
{
    if constexpr (requires(const SnapT &s) { s.cursorStyle; }) {
        switch (static_cast<uint8_t>(snap.cursorStyle)) {
        case 1: return ResolvedCursorShape::Block;
        case 2: return ResolvedCursorShape::Underline;
        case 3: return ResolvedCursorShape::Bar;
        default: break; // TermCursorStyle::Default (0) defers to user profile shape
        }
    }
    if (fallbackShape == QLatin1String("bar")) return ResolvedCursorShape::Bar;
    if (fallbackShape == QLatin1String("underline")) return ResolvedCursorShape::Underline;
    return ResolvedCursorShape::Block;
}

template <typename SnapT>
bool resolveCursorBlinkEnabled(const SnapT &snap)
{
    if constexpr (requires(const SnapT &s) { s.cursorBlink; }) {
        return snap.cursorBlink;
    }
    return true;
}

template <typename CellT>
QString extractCellGrapheme(const CellT &cell)
{
    if constexpr (requires(const CellT &c) { c.grapheme; }) {
        if (!cell.grapheme.isEmpty()) {
            return cell.grapheme;
        }
    }
    return {};
}

float srgbLuma(float r, float g, float b) noexcept
{
    return 0.299f * r + 0.587f * g + 0.114f * b;
}

} // namespace

QSGMaterialShader *GlyphAtlasMaterial::createShader(QSGRendererInterface::RenderMode) const
{
    return new GlyphAtlasShader();
}

TerminalSGNode::TerminalSGNode()
    : m_rasterizer(GlyphRasterizer::createPlatformRasterizer())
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
        std::abs(m_cachedCellH - cellH) > 0.01 || std::abs(m_cachedBaseline - baseline) > 0.01) {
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

    if (m_rasterizer) {
        m_rasterizer->configure(m_cachedFamily, m_cachedFontPx, m_cachedFontWeight,
                                m_cachedDpr, m_cachedCellW, m_cachedCellH, m_cachedBaseline);
    }

    m_atlasSize = kInitialAtlasSize;
    m_atlasImage = QImage(m_atlasSize, m_atlasSize, QImage::Format_RGBA8888_Premultiplied);
    m_atlasImage.fill(Qt::transparent);
    m_entries.clear();
    m_penX = 1;
    m_penY = 1;
    m_shelfH = 0;
    m_atlasDirty = true;
    ++m_atlasGeneration;
}

void TerminalSGNode::growAtlas(int targetSize)
{
    const int clampedSize = std::min(kMaxAtlasSize, std::max(m_atlasSize, targetSize));
    if (clampedSize <= m_atlasSize) {
        return;
    }

    QImage grown(clampedSize, clampedSize, QImage::Format_RGBA8888_Premultiplied);
    grown.fill(Qt::transparent);

    const size_t rowBytes = static_cast<size_t>(m_atlasSize) * 4u;
    for (int y = 0; y < m_atlasSize; ++y) {
        std::memcpy(grown.scanLine(y), m_atlasImage.constScanLine(y), rowBytes);
    }

    const float uvScale = static_cast<float>(m_atlasSize) / static_cast<float>(clampedSize);
    for (auto &kv : m_entries) {
        kv.second.u0 *= uvScale;
        kv.second.v0 *= uvScale;
        kv.second.u1 *= uvScale;
        kv.second.v1 *= uvScale;
    }

    m_atlasImage = std::move(grown);
    m_atlasSize = clampedSize;
    m_atlasDirty = true;
    ++m_atlasGeneration;
}

void TerminalSGNode::blitToAtlas(const QImage &src, int dstX, int dstY)
{
    QImage aligned = src;
    if (aligned.format() != QImage::Format_RGBA8888_Premultiplied &&
        aligned.format() != QImage::Format_RGBA8888) {
        aligned = aligned.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    }

    const int copyW = std::min(aligned.width(), m_atlasSize - dstX);
    const int copyH = std::min(aligned.height(), m_atlasSize - dstY);
    if (copyW <= 0 || copyH <= 0) {
        return;
    }

    const size_t rowBytes = static_cast<size_t>(copyW) * 4u;
    for (int y = 0; y < copyH; ++y) {
        std::memcpy(m_atlasImage.scanLine(dstY + y) + static_cast<size_t>(dstX) * 4u,
                    aligned.constScanLine(y),
                    rowBytes);
    }
}

const TerminalSGNode::GlyphEntry &TerminalSGNode::getOrRasterize(
    const QString &grapheme, char32_t cp, bool bold, bool italic, int cellSpan)
{
    const uint8_t style = (bold ? 1u : 0u) | (italic ? 2u : 0u) | (cellSpan == 2 ? 4u : 0u);
    const GlyphKey key{cp, style, grapheme};
    const auto it = m_entries.find(key);
    if (it != m_entries.end()) {
        return it->second;
    }

    const QString text = grapheme.isEmpty() ? QString::fromUcs4(&cp, 1) : grapheme;
    const GlyphRasterResult res = m_rasterizer
        ? m_rasterizer->rasterize(text, cp, bold, italic, cellSpan)
        : GlyphRasterResult{};

    if (res.width <= 0 || res.height <= 0 || res.image.isNull()) {
        GlyphEntry emptyEntry;
        emptyEntry.empty = true;
        return m_entries.emplace(key, emptyEntry).first->second;
    }

    const int gw = std::min(res.width, kMaxAtlasSize - 2);
    const int gh = std::min(res.height, kMaxAtlasSize - 2);

    if (m_penX + gw + 1 >= m_atlasSize) {
        m_penX = 1;
        m_penY += m_shelfH + 1;
        m_shelfH = 0;
    }

    while ((m_penY + gh + 1 >= m_atlasSize || m_penX + gw + 1 >= m_atlasSize) &&
           m_atlasSize < kMaxAtlasSize) {
        growAtlas(std::min(kMaxAtlasSize, m_atlasSize * 2));
        if (m_penX + gw + 1 >= m_atlasSize) {
            m_penX = 1;
            m_penY += m_shelfH + 1;
            m_shelfH = 0;
        }
    }

    if (m_penY + gh + 1 >= m_atlasSize) {
        // Evict only after reaching kMaxAtlasSize (2048); syncFrame rebuilds live UVs automatically.
        m_atlasImage.fill(Qt::transparent);
        m_entries.clear();
        m_penX = 1;
        m_penY = 1;
        m_shelfH = 0;
        m_atlasDirty = true;
        ++m_atlasGeneration;
    }

    blitToAtlas(res.image, m_penX, m_penY);

    const float invAtlas = 1.0f / static_cast<float>(m_atlasSize);
    GlyphEntry entry;
    entry.u0 = static_cast<float>(m_penX) * invAtlas;
    entry.v0 = static_cast<float>(m_penY) * invAtlas;
    entry.u1 = static_cast<float>(m_penX + gw) * invAtlas;
    entry.v1 = static_cast<float>(m_penY + gh) * invAtlas;
    entry.drawW = static_cast<float>(gw / m_cachedDpr);
    entry.drawH = static_cast<float>(gh / m_cachedDpr);
    entry.offsetX = static_cast<float>(res.offsetX / m_cachedDpr);
    entry.offsetY = static_cast<float>(res.offsetY / m_cachedDpr);
    entry.mode = res.isColorBgra ? 2.0f : (res.isSubpixelRgb ? 1.0f : 0.0f);
    entry.empty = false;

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

    auto pushGlyphQuad = [&](float x, float y, const GlyphEntry &ge,
                             float fgR, float fgG, float fgB, float fgA,
                             float bgR, float bgG, float bgB, float bgA) {
        const uint32_t base = static_cast<uint32_t>(glyphVerts.size());
        glyphVerts.push_back({x, y, ge.u0, ge.v0, fgR, fgG, fgB, fgA, bgR, bgG, bgB, bgA, ge.mode});
        glyphVerts.push_back({x + ge.drawW, y, ge.u1, ge.v0, fgR, fgG, fgB, fgA, bgR, bgG, bgB, bgA, ge.mode});
        glyphVerts.push_back({x + ge.drawW, y + ge.drawH, ge.u1, ge.v1, fgR, fgG, fgB, fgA, bgR, bgG, bgB, bgA, ge.mode});
        glyphVerts.push_back({x, y + ge.drawH, ge.u0, ge.v1, fgR, fgG, fgB, fgA, bgR, bgG, bgB, bgA, ge.mode});
        glyphIndices.push_back(base + 0);
        glyphIndices.push_back(base + 1);
        glyphIndices.push_back(base + 2);
        glyphIndices.push_back(base + 0);
        glyphIndices.push_back(base + 2);
        glyphIndices.push_back(base + 3);
    };

    const uint32_t defFgArgb = static_cast<uint32_t>(state.defaultFg.rgba());
    const QColor defBgColor = state.defaultBg.isValid() ? state.defaultBg : QColor(0x13, 0x15, 0x1A);
    const uint32_t defBgOpaqueArgb = 0xFF000000u | (static_cast<uint32_t>(defBgColor.rgb()) & 0x00FFFFFFu);
    const float defBgR = static_cast<float>(defBgColor.redF());
    const float defBgG = static_cast<float>(defBgColor.greenF());
    const float defBgB = static_cast<float>(defBgColor.blueF());
    const float defBgA = static_cast<float>(defBgColor.alphaF());
    const bool lightThemeBg = srgbLuma(defBgR, defBgG, defBgB) > 0.55f;

    // Bright cobalt selection (#3B82F6) tuned for immediate clarity on both dark and light surfaces.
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
    const bool cursorBlinkVisible = !resolveCursorBlinkEnabled(snap) || state.cursorBlinkOn;
    const float barCursorW = std::max(2.0f * invDpr, snapPx(2.0));
    const float ulCursorH = std::max(2.0f * invDpr, snapPx(2.0));

    const int rowCount = std::min(snap.rows, static_cast<int>(snap.visibleLines.size()));
    for (int pass = 0; pass < 4; ++pass) {
        bgVerts.clear();
        bgIndices.clear();
        glyphVerts.clear();
        glyphIndices.clear();

        const quint64 genBefore = m_atlasGeneration;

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

                float cellBgR = defBgR;
                float cellBgG = defBgG;
                float cellBgB = defBgB;
                float cellBgA = defBgA;

                if (hasCustomBg) {
                    const uint8_t br = static_cast<uint8_t>((bg >> 16) & 0xFF);
                    const uint8_t bgC = static_cast<uint8_t>((bg >> 8) & 0xFF);
                    const uint8_t bb = static_cast<uint8_t>(bg & 0xFF);
                    pushBgQuad(x, y, cw, ch, br, bgC, bb, 255);
                    cellBgR = static_cast<float>(br) / 255.0f;
                    cellBgG = static_cast<float>(bgC) / 255.0f;
                    cellBgB = static_cast<float>(bb) / 255.0f;
                    cellBgA = 1.0f;
                }

                if (isSelected(c, r)) {
                    pushBgQuad(x, y, cw, ch, kSelR, kSelG, kSelB, selAlphaByte);
                    if (cellBgA >= 0.98f) {
                        cellBgR = cellBgR * (1.0f - selA) + selR * selA;
                        cellBgG = cellBgG * (1.0f - selA) + selG * selA;
                        cellBgB = cellBgB * (1.0f - selA) + selB * selA;
                    }
                }

                bool hasOverlayDecoration = (cell.attrs & (TermCell::AttrStrikethrough | TermCell::AttrUnderline)) != 0;
                const bool isCursorCell = snap.cursorVisible && r == snap.cursorRow && c == snap.cursorCol;
                if (isCursorCell && cursorBlinkVisible) {
                    const float singleW = snapPx(state.cellW);
                    if (state.hasFocus) {
                        if (cursorShape == ResolvedCursorShape::Bar) {
                            pushBgQuad(x, y + invDpr, barCursorW, ch - 2.0f * invDpr, curR, curG, curB, 250);
                            hasOverlayDecoration = true;
                        } else if (cursorShape == ResolvedCursorShape::Underline) {
                            pushBgQuad(x, y + ch - ulCursorH, singleW, ulCursorH, curR, curG, curB, 250);
                            hasOverlayDecoration = true;
                        } else {
                            pushBgQuad(x, y, singleW, ch, curR, curG, curB, 240);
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
                        pushBgQuad(x, y + t, singleW, t, hr, hg, hb, 175);
                        pushBgQuad(x, y + ch - 2.0f * t, singleW, t, hr, hg, hb, 175);
                        pushBgQuad(x, y + t, t, ch - 2.0f * t, hr, hg, hb, 175);
                        pushBgQuad(x + singleW - t, y + t, t, ch - 2.0f * t, hr, hg, hb, 175);
                        hasOverlayDecoration = true;
                    }
                }

                if (cell.attrs & TermCell::AttrUnderline) {
                    pushBgQuad(x, y + ch - std::max(1.0f, 2.0f * invDpr), cw, std::max(1.0f, invDpr),
                               static_cast<uint8_t>((fg >> 16) & 0xFF),
                               static_cast<uint8_t>((fg >> 8) & 0xFF),
                               static_cast<uint8_t>(fg & 0xFF), 220);
                }
                if (cell.attrs & TermCell::AttrStrikethrough) {
                    pushBgQuad(x, snapPx(y + ch * 0.5f), cw, std::max(1.0f, invDpr),
                               static_cast<uint8_t>((fg >> 16) & 0xFF),
                               static_cast<uint8_t>((fg >> 8) & 0xFF),
                               static_cast<uint8_t>(fg & 0xFF), 200);
                }

                const QString grapheme = extractCellGrapheme(cell);
                const bool hasGlyph = !(cell.attrs & TermCell::AttrHidden) &&
                                      (!grapheme.isEmpty() || (cell.codepoint != U' ' && cell.codepoint != 0));
                if (hasGlyph) {
                    const float fr = static_cast<float>((fg >> 16) & 0xFF) / 255.0f;
                    const float fgC = static_cast<float>((fg >> 8) & 0xFF) / 255.0f;
                    const float fb = static_cast<float>(fg & 0xFF) / 255.0f;
                    const float fa = (cell.attrs & TermCell::AttrDim) ? 0.58f : 1.0f;

                    const auto &ge = getOrRasterize(
                        grapheme,
                        cell.codepoint,
                        (cell.attrs & TermCell::AttrBold) != 0,
                        (cell.attrs & TermCell::AttrItalic) != 0,
                        span);
                    if (!ge.empty) {
                        // Use translucent alpha blending when a bar/underline/strikethrough shares the cell
                        // so subpixel opaque coverage never masks those decorations.
                        const float glyphBgA = hasOverlayDecoration ? 0.0f : cellBgA;
                        pushGlyphQuad(x + ge.offsetX, y + ge.offsetY, ge,
                                      fr, fgC, fb, fa,
                                      cellBgR, cellBgG, cellBgB, glyphBgA);
                    }
                }
            }
        }

        // Inline IME preedit overlay anchored at the active cursor position
        if (!state.preeditText.isEmpty()) {
            float px = snapPx(state.padX + snap.cursorCol * state.cellW);
            const float py = snapPx(state.padY + snap.cursorRow * state.cellH);
            const float cellH = snapPx(state.cellH);
            for (uint cpRaw : state.preeditText.toUcs4()) {
                const char32_t cp = static_cast<char32_t>(cpRaw);
                const int span = std::max(1, TerminalBuffer::charWidth(cp));
                const float cw = snapPx(state.cellW * span);
                pushBgQuad(px, py, cw, cellH, 34, 42, 56, 255);
                pushBgQuad(px, py + cellH - ulCursorH, cw, ulCursorH, 96, 165, 250, 255);
                const auto &ge = getOrRasterize(QString(), cp, false, false, span);
                if (!ge.empty) {
                    pushGlyphQuad(px + ge.offsetX, py + ge.offsetY, ge,
                                  0.96f, 0.97f, 1.0f, 1.0f,
                                  34.0f / 255.0f, 42.0f / 255.0f, 56.0f / 255.0f, 1.0f);
                }
                px += cw;
            }
        }

        // If the atlas grew or evicted mid-frame, rebuild quads once so every vertex uses live UVs.
        if (m_atlasGeneration == genBefore) {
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

    // Upload the glyph atlas only when new glyphs were rasterized or atlas resized.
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
