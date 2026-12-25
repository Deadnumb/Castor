#include "app/ui/markdown_rich_decor.h"

#include <QAbstractTextDocumentLayout>
#include <QFontMetricsF>
#include <QQuickTextDocument>
#include <QSGGeometry>
#include <QSGGeometryNode>
#include <QSGVertexColorMaterial>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextLayout>
#include <QTextLine>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace {

using ColoredVert = QSGGeometry::ColoredPoint2D;

inline ColoredVert makeVert(float x, float y, const QColor &c, float alphaMul = 1.0f) {
    const float a = std::clamp(static_cast<float>(c.alphaF()) * alphaMul, 0.0f, 1.0f);
    const auto aByte = static_cast<unsigned char>(std::lround(a * 255.0f));
    const auto rByte = static_cast<unsigned char>(std::lround(static_cast<float>(c.redF()) * a * 255.0f));
    const auto gByte = static_cast<unsigned char>(std::lround(static_cast<float>(c.greenF()) * a * 255.0f));
    const auto bByte = static_cast<unsigned char>(std::lround(static_cast<float>(c.blueF()) * a * 255.0f));
    ColoredVert v;
    v.set(x, y, rByte, gByte, bByte, aByte);
    return v;
}

inline void pushTri(std::vector<ColoredVert> &out, const ColoredVert &a,
                    const ColoredVert &b, const ColoredVert &c) {
    out.push_back(a);
    out.push_back(b);
    out.push_back(c);
}

inline void pushQuad(std::vector<ColoredVert> &out, const ColoredVert &a, const ColoredVert &b,
                     const ColoredVert &c, const ColoredVert &d) {
    pushTri(out, a, b, c);
    pushTri(out, a, c, d);
}

struct RingPoint {
    float x = 0.0f;
    float y = 0.0f;
    float nx = 0.0f;
    float ny = 0.0f;
};

// Generates clockwise perimeter points and outward unit normals for a rounded rectangle.
void buildRoundedRing(const QRectF &r, float radius, int cornerSegs, std::vector<RingPoint> &pts) {
    pts.clear();
    const float x0 = static_cast<float>(r.left());
    const float y0 = static_cast<float>(r.top());
    const float x1 = static_cast<float>(r.right());
    const float y1 = static_cast<float>(r.bottom());
    const float w = x1 - x0;
    const float h = y1 - y0;
    if (w <= 0.1f || h <= 0.1f) {
        return;
    }
    const float rad = std::clamp(radius, 0.0f, std::min(w, h) * 0.5f);
    const float pi = static_cast<float>(M_PI);

    struct Corner {
        float cx, cy, startAng, endAng;
    };
    const Corner corners[4] = {
        {x0 + rad, y0 + rad, pi, 1.5f * pi},         // top-left
        {x1 - rad, y0 + rad, 1.5f * pi, 2.0f * pi},  // top-right
        {x1 - rad, y1 - rad, 0.0f, 0.5f * pi},       // bottom-right
        {x0 + rad, y1 - rad, 0.5f * pi, pi},         // bottom-left
    };

    pts.reserve(static_cast<std::size_t>(4 * (cornerSegs + 1)));
    for (const Corner &c : corners) {
        for (int i = 0; i <= cornerSegs; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(cornerSegs);
            const float ang = c.startAng + (c.endAng - c.startAng) * t;
            const float nx = std::cos(ang);
            const float ny = std::sin(ang);
            pts.push_back(RingPoint{c.cx + nx * rad, c.cy + ny * rad, nx, ny});
        }
    }
}

void appendFilledRoundedRect(std::vector<ColoredVert> &out, const QRectF &rect,
                             float radius, const QColor &color, float aaWidth) {
    if (color.alpha() <= 0 || rect.width() <= 0.5 || rect.height() <= 0.5) {
        return;
    }
    std::vector<RingPoint> ring;
    buildRoundedRing(rect, radius, 6, ring);
    if (ring.size() < 4) {
        return;
    }

    const ColoredVert center = makeVert(static_cast<float>(rect.center().x()),
                                        static_cast<float>(rect.center().y()), color, 1.0f);
    const std::size_t n = ring.size();
    for (std::size_t i = 0; i < n; ++i) {
        const RingPoint &a = ring[i];
        const RingPoint &b = ring[(i + 1) % n];
        const ColoredVert pa = makeVert(a.x, a.y, color, 1.0f);
        const ColoredVert pb = makeVert(b.x, b.y, color, 1.0f);
        pushTri(out, center, pa, pb);

        if (aaWidth > 0.0f) {
            const ColoredVert qa = makeVert(a.x + a.nx * aaWidth, a.y + a.ny * aaWidth, color, 0.0f);
            const ColoredVert qb = makeVert(b.x + b.nx * aaWidth, b.y + b.ny * aaWidth, color, 0.0f);
            pushQuad(out, pa, qa, qb, pb);
        }
    }
}

void appendStrokedRoundedRect(std::vector<ColoredVert> &out, const QRectF &rect, float radius,
                              float strokeW, const QColor &color, float aaWidth) {
    if (color.alpha() <= 0 || strokeW <= 0.05f || rect.width() <= strokeW || rect.height() <= strokeW) {
        return;
    }
    const float half = strokeW * 0.5f;
    const QRectF midRect = rect.adjusted(half, half, -half, -half);
    const float midRadius = std::max(0.0f, radius - half);
    std::vector<RingPoint> ring;
    buildRoundedRing(midRect, midRadius, 6, ring);
    if (ring.size() < 4) {
        return;
    }

    const std::size_t n = ring.size();
    const float inSolid = -half;
    const float outSolid = half;
    const float inAA = -(half + aaWidth);
    const float outAA = half + aaWidth;

    for (std::size_t i = 0; i < n; ++i) {
        const RingPoint &a = ring[i];
        const RingPoint &b = ring[(i + 1) % n];

        const ColoredVert a1 = makeVert(a.x + a.nx * inSolid, a.y + a.ny * inSolid, color, 1.0f);
        const ColoredVert b1 = makeVert(b.x + b.nx * inSolid, b.y + b.ny * inSolid, color, 1.0f);
        const ColoredVert a2 = makeVert(a.x + a.nx * outSolid, a.y + a.ny * outSolid, color, 1.0f);
        const ColoredVert b2 = makeVert(b.x + b.nx * outSolid, b.y + b.ny * outSolid, color, 1.0f);
        pushQuad(out, a1, a2, b2, b1);

        if (aaWidth > 0.0f) {
            const ColoredVert a0 = makeVert(a.x + a.nx * inAA, a.y + a.ny * inAA, color, 0.0f);
            const ColoredVert b0 = makeVert(b.x + b.nx * inAA, b.y + b.ny * inAA, color, 0.0f);
            const ColoredVert a3 = makeVert(a.x + a.nx * outAA, a.y + a.ny * outAA, color, 0.0f);
            const ColoredVert b3 = makeVert(b.x + b.nx * outAA, b.y + b.ny * outAA, color, 0.0f);
            pushQuad(out, a0, a1, b1, b0);
            pushQuad(out, a2, a3, b3, b2);
        }
    }
}

void appendAACapsule(std::vector<ColoredVert> &out, float x0, float y0, float x1, float y1,
                     float halfW, const QColor &color, float aaWidth) {
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const float len = std::hypot(dx, dy);
    if (len <= 0.01f) {
        return;
    }
    const float tx = dx / len;
    const float ty = dy / len;
    const float nx = -ty;
    const float ny = tx;

    const float hw = std::max(0.25f, halfW);
    const float outW = hw + aaWidth;

    const ColoredVert p0In = makeVert(x0 - nx * hw, y0 - ny * hw, color, 1.0f);
    const ColoredVert p1In = makeVert(x1 - nx * hw, y1 - ny * hw, color, 1.0f);
    const ColoredVert p0Out = makeVert(x0 + nx * hw, y0 + ny * hw, color, 1.0f);
    const ColoredVert p1Out = makeVert(x1 + nx * hw, y1 + ny * hw, color, 1.0f);
    pushQuad(out, p0In, p0Out, p1Out, p1In);

    if (aaWidth > 0.0f) {
        const ColoredVert f0A = makeVert(x0 - nx * outW, y0 - ny * outW, color, 0.0f);
        const ColoredVert f1A = makeVert(x1 - nx * outW, y1 - ny * outW, color, 0.0f);
        const ColoredVert f0B = makeVert(x0 + nx * outW, y0 + ny * outW, color, 0.0f);
        const ColoredVert f1B = makeVert(x1 + nx * outW, y1 + ny * outW, color, 0.0f);
        pushQuad(out, f0A, p0In, p1In, f1A);
        pushQuad(out, p0Out, f0B, f1B, p1Out);
    }

    // Rounded semicircular caps at both endpoints (smoothly joins two segments at the elbow).
    const int capSegs = 8;
    const float pi = static_cast<float>(M_PI);
    auto appendCap = [&](float cx, float cy, float baseAngle) {
        const ColoredVert ctr = makeVert(cx, cy, color, 1.0f);
        for (int i = 0; i < capSegs; ++i) {
            const float a0 = baseAngle + pi * static_cast<float>(i) / static_cast<float>(capSegs);
            const float a1 = baseAngle + pi * static_cast<float>(i + 1) / static_cast<float>(capSegs);
            const float c0 = std::cos(a0), s0 = std::sin(a0);
            const float c1 = std::cos(a1), s1 = std::sin(a1);
            const ColoredVert i0 = makeVert(cx + c0 * hw, cy + s0 * hw, color, 1.0f);
            const ColoredVert i1 = makeVert(cx + c1 * hw, cy + s1 * hw, color, 1.0f);
            pushTri(out, ctr, i0, i1);
            if (aaWidth > 0.0f) {
                const ColoredVert o0 = makeVert(cx + c0 * outW, cy + s0 * outW, color, 0.0f);
                const ColoredVert o1 = makeVert(cx + c1 * outW, cy + s1 * outW, color, 0.0f);
                pushQuad(out, i0, o0, o1, i1);
            }
        }
    };

    const float perpAngle = std::atan2(ny, nx);
    appendCap(x0, y0, perpAngle);
    appendCap(x1, y1, perpAngle - pi);
}

void appendM3Checkmark(std::vector<ColoredVert> &out, const QRectF &box,
                       const QColor &color, float aaWidth) {
    if (color.alpha() <= 0) {
        return;
    }
    const float x = static_cast<float>(box.left());
    const float y = static_cast<float>(box.top());
    const float sz = static_cast<float>(box.width());
    const float halfW = std::max(0.75f, sz * 0.068f);

    // Official Material 3 checkbox checkmark proportions inside [0..1]x[0..1].
    const float ax = x + sz * 0.23f, ay = y + sz * 0.51f;
    const float bx = x + sz * 0.42f, by = y + sz * 0.70f;
    const float cx = x + sz * 0.77f, cy = y + sz * 0.31f;

    appendAACapsule(out, ax, ay, bx, by, halfW, color, aaWidth);
    appendAACapsule(out, bx, by, cx, cy, halfW, color, aaWidth);
}

QTextDocument *extractTextDocument(QQuickItem *item) {
    if (!item) {
        return nullptr;
    }
    const QVariant docVar = item->property("textDocument");
    if (!docVar.isValid()) {
        return nullptr;
    }
    auto *qtd = qobject_cast<QQuickTextDocument *>(docVar.value<QObject *>());
    return qtd ? qtd->textDocument() : nullptr;
}

bool isInlineCodeFormat(const QTextCharFormat &fmt) {
    if (fmt.fontFixedPitch() || fmt.fontStyleHint() == QFont::Monospace) {
        return true;
    }
    const QVariant famVar = fmt.property(QTextFormat::FontFamilies);
    if (famVar.isValid()) {
        const QStringList families = famVar.toStringList();
        for (const QString &f : families) {
            if (f.compare(QLatin1String("Cascadia Mono"), Qt::CaseInsensitive) == 0
                || f.compare(QLatin1String("Consolas"), Qt::CaseInsensitive) == 0
                || f.compare(QLatin1String("monospace"), Qt::CaseInsensitive) == 0) {
                return true;
            }
        }
    }
    return false;
}

QFont resolveFragmentFont(const QTextCharFormat &fmt, const QFont &baseFont) {
    QFont resolved = fmt.font().resolve(baseFont);
    const int adj = fmt.intProperty(QTextFormat::FontSizeAdjustment);
    if (adj != 0) {
        const qreal factor = std::pow(1.2, static_cast<qreal>(adj));
        if (resolved.pixelSize() > 0) {
            resolved.setPixelSize(std::max(8, qRound(resolved.pixelSize() * factor)));
        } else if (resolved.pointSizeF() > 0.0) {
            resolved.setPointSizeF(std::max<qreal>(6.0, resolved.pointSizeF() * factor));
        }
    }
    return resolved;
}

} // namespace

MarkdownRichDecor::MarkdownRichDecor(QQuickItem *parent) : QQuickItem(parent) {
    setFlag(QQuickItem::ItemHasContents, true);
}

MarkdownRichDecor::~MarkdownRichDecor() {
    detachTarget();
}

void MarkdownRichDecor::detachTarget() {
    for (const auto &conn : m_connections) {
        QObject::disconnect(conn);
    }
    m_connections.clear();
    m_doc.clear();
}

void MarkdownRichDecor::attachDocument(QTextDocument *doc) {
    if (m_doc == doc) {
        return;
    }
    m_doc = doc;
    if (!m_doc) {
        return;
    }
    m_connections.append(connect(m_doc.data(), &QTextDocument::contentsChanged,
                                 this, &MarkdownRichDecor::scheduleRebuild));
    if (QAbstractTextDocumentLayout *layout = m_doc->documentLayout()) {
        m_connections.append(connect(layout, &QAbstractTextDocumentLayout::documentSizeChanged,
                                     this, &MarkdownRichDecor::scheduleRebuild));
        m_connections.append(connect(layout, &QAbstractTextDocumentLayout::update,
                                     this, &MarkdownRichDecor::scheduleRebuild));
    }
}

void MarkdownRichDecor::setTargetText(QQuickItem *item) {
    if (m_targetText == item) {
        return;
    }
    detachTarget();
    m_targetText = item;
    if (m_targetText) {
        m_connections.append(connect(m_targetText.data(), &QQuickItem::widthChanged,
                                     this, &MarkdownRichDecor::scheduleRebuild));
        m_connections.append(connect(m_targetText.data(), &QQuickItem::heightChanged,
                                     this, &MarkdownRichDecor::scheduleRebuild));
        m_connections.append(connect(m_targetText.data(), &QObject::destroyed,
                                     this, [this]() {
                                         detachTarget();
                                         m_targetText.clear();
                                         scheduleRebuild();
                                     }));
        attachDocument(extractTextDocument(m_targetText));
    }
    emit targetTextChanged();
    scheduleRebuild();
}

void MarkdownRichDecor::setCodeFillColor(const QColor &c) {
    if (m_codeFillColor == c) return;
    m_codeFillColor = c;
    emit styleChanged();
    update();
}

void MarkdownRichDecor::setCodeBorderColor(const QColor &c) {
    if (m_codeBorderColor == c) return;
    m_codeBorderColor = c;
    emit styleChanged();
    update();
}

void MarkdownRichDecor::setCheckFillColor(const QColor &c) {
    if (m_checkFillColor == c) return;
    m_checkFillColor = c;
    emit styleChanged();
    update();
}

void MarkdownRichDecor::setCheckGlyphColor(const QColor &c) {
    if (m_checkGlyphColor == c) return;
    m_checkGlyphColor = c;
    emit styleChanged();
    update();
}

void MarkdownRichDecor::setUncheckedBorderColor(const QColor &c) {
    if (m_uncheckedBorderColor == c) return;
    m_uncheckedBorderColor = c;
    emit styleChanged();
    update();
}

void MarkdownRichDecor::setCornerRadius(qreal r) {
    if (qFuzzyCompare(m_cornerRadius, r)) return;
    m_cornerRadius = r;
    emit styleChanged();
    update();
}

void MarkdownRichDecor::setCodePadX(qreal px) {
    const qreal clamped = std::max<qreal>(0.0, px);
    if (qFuzzyCompare(m_codePadX, clamped)) return;
    m_codePadX = clamped;
    emit styleChanged();
    scheduleRebuild();
}

void MarkdownRichDecor::setCodePadTop(qreal px) {
    const qreal clamped = std::max<qreal>(0.0, px);
    if (qFuzzyCompare(m_codePadTop, clamped)) return;
    m_codePadTop = clamped;
    emit styleChanged();
    scheduleRebuild();
}

void MarkdownRichDecor::setCodePadBottom(qreal px) {
    const qreal clamped = std::max<qreal>(0.0, px);
    if (qFuzzyCompare(m_codePadBottom, clamped)) return;
    m_codePadBottom = clamped;
    emit styleChanged();
    scheduleRebuild();
}

void MarkdownRichDecor::setUiScale(qreal s) {
    const qreal clamped = std::max<qreal>(0.5, s);
    if (qFuzzyCompare(m_uiScale, clamped)) return;
    m_uiScale = clamped;
    emit styleChanged();
    scheduleRebuild();
}

void MarkdownRichDecor::componentComplete() {
    QQuickItem::componentComplete();
    scheduleRebuild();
}

void MarkdownRichDecor::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) {
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        scheduleRebuild();
    }
}

void MarkdownRichDecor::scheduleRebuild() {
    m_dirtyGeometry = true;
    polish();
}

void MarkdownRichDecor::updatePolish() {
    if (!m_dirtyGeometry) {
        return;
    }
    m_dirtyGeometry = false;
    m_pills.clear();
    m_boxes.clear();

    if (!m_targetText) {
        update();
        return;
    }
    if (!m_doc) {
        attachDocument(extractTextDocument(m_targetText));
    }
    QTextDocument *doc = m_doc.data();
    if (!doc || !doc->documentLayout() || doc->isEmpty()) {
        update();
        return;
    }

    // Fast-skip plain documents with neither monospace inline-code nor task checkboxes.
    const QString plain = doc->toPlainText();
    const bool hasTaskGlyph = plain.contains(QChar(0x2610)) || plain.contains(QChar(0x2611));
    bool hasCodeHint = hasTaskGlyph;
    if (!hasCodeHint) {
        for (QTextBlock blk = doc->begin(); blk.isValid() && !hasCodeHint; blk = blk.next()) {
            if (blk.blockFormat().nonBreakableLines()) continue;
            for (QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it) {
                if (isInlineCodeFormat(it.fragment().charFormat())) {
                    hasCodeHint = true;
                    break;
                }
            }
        }
    }
    if (!hasCodeHint) {
        update();
        return;
    }

    const qreal padLeft = m_targetText->property("leftPadding").toReal();
    const qreal padTop = m_targetText->property("topPadding").toReal();
    const qreal maxW = std::max<qreal>(width(), m_targetText->width());
    const qreal padX = m_codePadX * m_uiScale;
    const qreal padTopY = m_codePadTop * m_uiScale;
    const qreal padBotY = m_codePadBottom * m_uiScale;

    QFont baseFont = doc->defaultFont();
    if (const QVariant fv = m_targetText->property("font"); fv.canConvert<QFont>()) {
        baseFont = fv.value<QFont>();
    }
    const QFontMetricsF bodyFm(baseFont);

    QAbstractTextDocumentLayout *docLayout = doc->documentLayout();

    for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
        if (block.blockFormat().nonBreakableLines()) {
            continue;
        }
        QTextLayout *tl = block.layout();
        if (!tl || tl->lineCount() <= 0) {
            continue;
        }

        const QPointF blockOrigin = docLayout->blockBoundingRect(block).topLeft()
                                    + QPointF(padLeft, padTop);
        const int blockPos = block.position();

        // Walk fragments to collect coalesced inline-code runs and task-list checkbox anchors.
        bool inCodeRun = false;
        int codeStart = 0;
        int codeEnd = 0;
        QFont codeFont = baseFont;

        auto flushCodeRun = [&]() {
            if (!inCodeRun || codeEnd <= codeStart) {
                inCodeRun = false;
                return;
            }
            const QFontMetricsF codeFm(codeFont);
            for (int li = 0; li < tl->lineCount(); ++li) {
                const QTextLine line = tl->lineAt(li);
                if (!line.isValid()) {
                    continue;
                }
                const int lineStart = line.textStart();
                const int lineEnd = lineStart + line.textLength();
                const int segStart = std::max(codeStart, lineStart);
                const int segEnd = std::min(codeEnd, lineEnd);
                if (segEnd <= segStart) {
                    continue;
                }

                const qreal gx0 = blockOrigin.x() + line.cursorToX(segStart);
                const qreal gx1 = blockOrigin.x() + line.cursorToX(segEnd);
                if (gx1 <= gx0 + 0.5) {
                    continue;
                }

                const qreal baselineY = blockOrigin.y() + line.position().y() + line.ascent();
                const qreal left = std::max<qreal>(0.0, gx0 - padX);
                const qreal right = (maxW > 1.0) ? std::min<qreal>(maxW, gx1 + padX) : (gx1 + padX);
                const qreal top = baselineY - codeFm.ascent() - padTopY;
                const qreal bottom = baselineY + codeFm.descent() + padBotY;
                if (right > left + 1.0 && bottom > top + 1.0) {
                    m_pills.push_back(CodePill{QRectF(left, top, right - left, bottom - top)});
                }
            }
            inCodeRun = false;
        };

        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment frag = it.fragment();
            if (!frag.isValid()) {
                continue;
            }
            const QTextCharFormat fmt = frag.charFormat();
            const int fragStart = frag.position() - blockPos;
            const int fragLen = frag.length();
            const QString fragText = frag.text();

            // Transparent task-list marker anchor (U+2611 checked, U+2610 unchecked).
            const bool isTransparent = (fmt.foreground().style() != Qt::NoBrush)
                                       && (fmt.foreground().color().alpha() == 0);
            if (isTransparent && fragLen > 0) {
                for (int ci = 0; ci < fragText.size(); ++ci) {
                    const QChar ch = fragText[ci];
                    if (ch != QChar(0x2611) && ch != QChar(0x2610)) {
                        continue;
                    }
                    flushCodeRun();
                    const int posInBlock = fragStart + ci;
                    const QTextLine line = tl->lineForTextPosition(posInBlock);
                    if (!line.isValid()) {
                        continue;
                    }
                    const qreal gx0 = blockOrigin.x() + line.cursorToX(posInBlock);
                    const qreal gx1 = blockOrigin.x() + line.cursorToX(posInBlock + 1);
                    const qreal cx = (gx0 + gx1) * 0.5;
                    const qreal baselineY = blockOrigin.y() + line.position().y() + line.ascent();
                    const qreal boxSz = std::clamp<qreal>(bodyFm.height() * 0.78,
                                                          13.5 * m_uiScale, 17.5 * m_uiScale);
                    const qreal cy = baselineY - bodyFm.capHeight() * 0.48;
                    m_boxes.push_back(TaskBox{
                        QRectF(cx - boxSz * 0.5, cy - boxSz * 0.5, boxSz, boxSz),
                        ch == QChar(0x2611),
                    });
                }
                continue;
            }

            // Inline <code> spans match monospace format without block-level nonBreakableLines.
            if (isInlineCodeFormat(fmt) && fragLen > 0) {
                if (!inCodeRun) {
                    inCodeRun = true;
                    codeStart = fragStart;
                    codeEnd = fragStart + fragLen;
                    codeFont = resolveFragmentFont(fmt, baseFont);
                } else if (fragStart == codeEnd) {
                    codeEnd = fragStart + fragLen;
                } else {
                    flushCodeRun();
                    inCodeRun = true;
                    codeStart = fragStart;
                    codeEnd = fragStart + fragLen;
                    codeFont = resolveFragmentFont(fmt, baseFont);
                }
            } else {
                flushCodeRun();
            }
        }
        flushCodeRun();
    }

    update();
}

QSGNode *MarkdownRichDecor::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) {
    if (m_pills.empty() && m_boxes.empty()) {
        delete oldNode;
        return nullptr;
    }

    auto *node = static_cast<QSGGeometryNode *>(oldNode);
    if (!node) {
        node = new QSGGeometryNode();
        auto *geom = new QSGGeometry(QSGGeometry::defaultAttributes_ColoredPoint2D(), 0);
        geom->setDrawingMode(QSGGeometry::DrawTriangles);
        node->setGeometry(geom);
        node->setFlag(QSGNode::OwnsGeometry, true);
        node->setMaterial(new QSGVertexColorMaterial());
        node->setFlag(QSGNode::OwnsMaterial, true);
    }

    std::vector<ColoredVert> verts;
    verts.reserve(m_pills.size() * 240 + m_boxes.size() * 320);

    const float aa = 0.85f;
    const float pillRadius = static_cast<float>(m_cornerRadius * m_uiScale);

    for (const CodePill &pill : m_pills) {
        appendFilledRoundedRect(verts, pill.rect, pillRadius, m_codeFillColor, aa);
        if (m_codeBorderColor.alpha() > 0) {
            appendStrokedRoundedRect(verts, pill.rect, pillRadius, 1.0f, m_codeBorderColor, 0.65f);
        }
    }

    for (const TaskBox &box : m_boxes) {
        const float boxRadius = std::clamp(static_cast<float>(box.rect.width()) * 0.24f, 2.5f, 4.5f);
        if (box.checked) {
            appendFilledRoundedRect(verts, box.rect, boxRadius, m_checkFillColor, aa);
            appendM3Checkmark(verts, box.rect, m_checkGlyphColor, 0.72f);
        } else {
            const float strokeW = std::max(1.35f, static_cast<float>(1.5 * m_uiScale));
            appendStrokedRoundedRect(verts, box.rect, boxRadius, strokeW, m_uncheckedBorderColor, aa);
        }
    }

    QSGGeometry *geom = node->geometry();
    geom->allocate(static_cast<int>(verts.size()));
    if (!verts.empty()) {
        std::copy(verts.begin(), verts.end(), geom->vertexDataAsColoredPoint2D());
    }
    node->markDirty(QSGNode::DirtyGeometry);
    return node;
}
