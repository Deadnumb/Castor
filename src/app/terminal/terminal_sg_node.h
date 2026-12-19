#pragma once

#include "shared_glyph_atlas.h"
#include "terminal_buffer.h"

#include <QColor>
#include <QFont>
#include <QPoint>
#include <QSGGeometry>
#include <QSGTransformNode>
#include <QString>
#include <cstdint>
#include <memory>
#include <vector>

class GlyphAtlasMaterial;
class QQuickWindow;
class QSGGeometryNode;
class QSGTexture;

/**
 * Per-frame UI and typography parameters passed from TerminalItem to
 * TerminalSGNode during QQuickItem::updatePaintNode().
 */
struct TerminalFrameState {
    QString fontFamily;
    int fontSize = 13;
    int fontWeight = QFont::Normal;
    qreal cellW = 8.0;
    qreal cellH = 18.0;
    qreal baseline = 14.0;
    qreal padX = 12.0;
    qreal padY = 8.0;
    qreal itemWidth = 0.0;
    qreal itemHeight = 0.0;
    QColor defaultFg;
    QColor cursorColor;
    QString cursorShape;
    bool hasFocus = false;
    bool cursorBlinkOn = true;
    bool hasSelection = false;
    QPoint selStart{-1, -1};
    QPoint selEnd{-1, -1};
    QString preeditText;
    QColor defaultBg = QColor(0x13, 0x15, 0x1A);
    qreal previewScale = 1.0;
};

/**
 * Scene-graph GPU terminal renderer backed by SharedGlyphAtlas paged sheets.
 *
 * Child draw batches:
 *   1. m_bgNode: cell backgrounds, selection highlight, cursor, underlines,
 *      strikethroughs, IME preedit box, and scrollback indicator thumb using
 *      QSGVertexColorMaterial (premultiplied RGBA).
 *   2. m_pageBatches[p]: glyph quads referencing page p of the shared 512x512
 *      atlas (only 1 glyph batch when glyphs fit on page 0). Only pages whose
 *      monotonic revision advanced since last sync upload to the GPU.
 *
 * Row-level vertex caches keep unchanged rows untouched across frames; only
 * rows flagged dirty by TerminalBuffer, cursor movement, or selection changes
 * are rebuilt. Preview zoom applies a lightweight QSGTransformNode matrix
 * without thrashing the glyph atlas during active wheel gestures.
 *
 * Threading: owned and mutated exclusively on the Qt Quick render thread.
 */
class TerminalSGNode final : public QSGTransformNode {
public:
    struct GlyphVertex {
        float x, y;
        float u, v;
        float fgR, fgG, fgB, fgA;
        float bgR, bgG, bgB, bgA;
        float mode;
    };

    TerminalSGNode();
    ~TerminalSGNode() override;

    TerminalSGNode(const TerminalSGNode &) = delete;
    TerminalSGNode &operator=(const TerminalSGNode &) = delete;

    void syncFrame(QQuickWindow *win, const TermRenderSnapshot &snap, const TerminalFrameState &state);

private:
    struct GlyphQuad {
        uint32_t page = 0;
        GlyphVertex v[4];
    };

    struct RowGeometryCache {
        std::vector<QSGGeometry::ColoredPoint2D> bgVerts;
        std::vector<GlyphQuad> glyphQuads;
    };

    struct PageRenderBatch {
        QSGGeometryNode *node = nullptr;
        GlyphAtlasMaterial *material = nullptr;
        QSGTexture *texture = nullptr;
        uint64_t syncedRevision = 0;
        std::vector<GlyphVertex> verts;
        std::vector<uint32_t> indices;
    };

    void ensureSharedAtlas(const QString &family, int fontPx, int fontWeight,
                           qreal dpr, qreal cellW, qreal cellH, qreal baseline);
    void ensurePageBatchCount(size_t neededPages);
    void syncDirtyAtlasPages(QQuickWindow *win);
    void rebuildRow(int row,
                    const TermRenderSnapshot &snap,
                    const TerminalFrameState &state,
                    qreal dpr,
                    bool hasSelection,
                    const QPoint &selStartNorm,
                    const QPoint &selEndNorm,
                    bool cursorBlinkVisible,
                    RowGeometryCache &cache);
    void uploadBatches(const TermRenderSnapshot &snap, const TerminalFrameState &state);

    QSGGeometryNode *m_bgNode = nullptr;
    std::vector<PageRenderBatch> m_pageBatches;
    std::shared_ptr<SharedGlyphAtlas> m_atlas;

    QString m_cachedFamily;
    int m_cachedFontPx = -1;
    int m_cachedFontWeight = -1;
    qreal m_cachedDpr = -1.0;
    qreal m_cachedCellW = -1.0;
    qreal m_cachedCellH = -1.0;
    qreal m_cachedBaseline = -1.0;
    qreal m_cachedPadX = -1.0;
    qreal m_cachedPadY = -1.0;
    qreal m_cachedItemW = -1.0;
    qreal m_cachedItemH = -1.0;
    qreal m_cachedPreviewScale = -1.0;
    QColor m_cachedDefaultFg;
    QColor m_cachedDefaultBg;
    QColor m_cachedCursorColor;
    QString m_cachedCursorShape;
    uint64_t m_cachedAtlasGen = 0;

    int m_lastCols = 0;
    int m_lastRows = 0;
    int m_lastCursorRow = -1;
    int m_lastCursorCol = -1;
    bool m_lastCursorVisible = false;
    bool m_lastCursorBlinkVisible = false;
    bool m_lastHasFocus = false;
    bool m_lastHasSelection = false;
    QPoint m_lastSelStart{-1, -1};
    QPoint m_lastSelEnd{-1, -1};
    QString m_lastPreeditText;
    int m_lastScrollOffset = 0;
    int m_lastMaxScrollOffset = 0;

    std::vector<RowGeometryCache> m_rowCache;
    std::vector<uint8_t> m_rowDirtyMask;
    std::vector<QSGGeometry::ColoredPoint2D> m_bgVerts;
    std::vector<uint32_t> m_bgIndices;
};
