#include "terminal_item.h"
#include "terminal_profile.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QQuickWindow>
#include <QScreen>
#include <QSGGeometry>
#include <QSGGeometryNode>
#include <QSGMaterial>
#include <QSGMaterialShader>
#include <QSGTexture>
#include <QSGVertexColorMaterial>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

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

class GlyphAtlasShader : public QSGMaterialShader {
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
                            QSGMaterial *newMaterial, QSGMaterial *) override;
};

class GlyphAtlasMaterial : public QSGMaterial {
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

    QSGMaterialShader *createShader(QSGRendererInterface::RenderMode) const override
    {
        return new GlyphAtlasShader();
    }

    QSGTexture *texture = nullptr;
};

void GlyphAtlasShader::updateSampledImage(RenderState &state, int binding, QSGTexture **texture,
                                          QSGMaterial *newMaterial, QSGMaterial *)
{
    if (binding == 1 && newMaterial) {
        auto *mat = static_cast<GlyphAtlasMaterial *>(newMaterial);
        *texture = mat->texture;
        if (*texture) {
            (*texture)->commitTextureOperations(state.rhi(), state.resourceUpdateBatch());
        }
    }
}

struct GlyphKey {
    char32_t cp;
    uint8_t style; // bit0=bold, bit1=italic, bit2=wide
    bool operator==(const GlyphKey &o) const noexcept { return cp == o.cp && style == o.style; }
};

struct GlyphKeyHash {
    size_t operator()(const GlyphKey &k) const noexcept {
        return (static_cast<size_t>(k.cp) * 2654435761u) ^ (static_cast<size_t>(k.style) << 24);
    }
};

struct GlyphEntry {
    float u0, v0, u1, v1;
    float drawW, drawH;
    float offsetX = 0.0f;
};

// Scene-graph-owned GPU node containing 1 background/cursor batch + 1 glyph-atlas batch
class TerminalRootNode : public QSGNode {
public:
    static constexpr int kAtlasSize = 1024;

    TerminalRootNode()
    {
        bgNode = new QSGGeometryNode();
        auto *bgGeom = new QSGGeometry(QSGGeometry::defaultAttributes_ColoredPoint2D(), 0, 0, QSGGeometry::UnsignedIntType);
        bgGeom->setDrawingMode(QSGGeometry::DrawTriangles);
        bgNode->setGeometry(bgGeom);
        bgNode->setFlag(QSGNode::OwnsGeometry);
        bgNode->setMaterial(new QSGVertexColorMaterial());
        bgNode->setFlag(QSGNode::OwnsMaterial);
        appendChildNode(bgNode);

        glyphNode = new QSGGeometryNode();
        auto *gGeom = new QSGGeometry(glyphAttributeSet(), 0, 0, QSGGeometry::UnsignedIntType);
        gGeom->setDrawingMode(QSGGeometry::DrawTriangles);
        glyphNode->setGeometry(gGeom);
        glyphNode->setFlag(QSGNode::OwnsGeometry);
        glyphMaterial = new GlyphAtlasMaterial();
        glyphNode->setMaterial(glyphMaterial);
        glyphNode->setFlag(QSGNode::OwnsMaterial);
        appendChildNode(glyphNode);

        resetAtlas(QStringLiteral("Cascadia Mono"), 13, QFont::Normal, 1.0, 8.0, 18.0, 14.0);
    }

    ~TerminalRootNode() override
    {
        delete atlasTexture;
        atlasTexture = nullptr;
    }

    void ensureAtlasParams(const QString &family, int fontPx, int fontWeight, qreal dpr, qreal cellW, qreal cellH, qreal baseline)
    {
        if (cachedFamily != family || cachedFontPx != fontPx || cachedFontWeight != fontWeight ||
            std::abs(cachedDpr - dpr) > 0.01 || std::abs(cachedCellW - cellW) > 0.01 ||
            std::abs(cachedCellH - cellH) > 0.01) {
            resetAtlas(family, fontPx, fontWeight, dpr, cellW, cellH, baseline);
        }
    }

    void resetAtlas(const QString &family, int fontPx, int fontWeight, qreal dpr, qreal cellW, qreal cellH, qreal baseline)
    {
        cachedFamily = family;
        cachedFontPx = fontPx;
        cachedFontWeight = fontWeight;
        cachedDpr = std::max<qreal>(1.0, dpr);
        cachedCellW = cellW;
        cachedCellH = cellH;
        cachedBaseline = baseline;

        atlasImage = QImage(kAtlasSize, kAtlasSize, QImage::Format_RGBA8888_Premultiplied);
        atlasImage.fill(Qt::transparent);
        entries.clear();
        penX = 1;
        penY = 1;
        shelfH = 0;
        atlasDirty = true;
    }

    static bool isProceduralPowerline(char32_t cp) noexcept
    {
        return cp == 0xE0B0 || cp == 0xE0B1 || cp == 0xE0B2 || cp == 0xE0B3 ||
               cp == 0xE0B4 || cp == 0xE0B5 || cp == 0xE0B6 || cp == 0xE0B7;
    }

    static bool isNerdFontPua(char32_t cp) noexcept
    {
        return (cp >= 0xE000 && cp <= 0xF8FF) || (cp >= 0xF0000 && cp <= 0xFFFFD);
    }

    static void drawProceduralPowerline(QPainter &painter, char32_t cp, qreal x, qreal y, qreal w, qreal h)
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
        case 0xE0B4: // Right half circle (Oh My Posh pill end)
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
        case 0xE0B6: // Left half circle (Oh My Posh pill start)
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

    const GlyphEntry &getOrRasterize(char32_t cp, bool bold, bool italic, int cellSpan)
    {
        const uint8_t style = (bold ? 1u : 0u) | (italic ? 2u : 0u) | (cellSpan == 2 ? 4u : 0u);
        GlyphKey key{cp, style};
        auto it = entries.find(key);
        if (it != entries.end()) {
            return it->second;
        }

        const bool procedural = isProceduralPowerline(cp);
        const bool nerdPua = !procedural && isNerdFontPua(cp);
        const qreal cellPhysW = cachedCellW * cellSpan * cachedDpr;
        const qreal cellPhysH = cachedCellH * cachedDpr;

        const int gw = procedural
            ? std::max(1, static_cast<int>(std::lround(cellPhysW)))
            : std::max(1, static_cast<int>(std::ceil(cellPhysW)) + 2);
        const int gh = procedural
            ? std::max(1, static_cast<int>(std::lround(cellPhysH)))
            : std::max(1, static_cast<int>(std::ceil(cellPhysH)) + 2);

        if (penX + gw + 1 >= kAtlasSize) {
            penX = 1;
            penY += shelfH + 1;
            shelfH = 0;
        }
        if (penY + gh + 1 >= kAtlasSize) {
            atlasImage.fill(Qt::transparent);
            entries.clear();
            penX = 1;
            penY = 1;
            shelfH = 0;
        }

        QPainter painter(&atlasImage);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(penX, penY, gw, gh, Qt::transparent);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);

        if (procedural) {
            drawProceduralPowerline(painter, cp, penX, penY, static_cast<qreal>(gw), static_cast<qreal>(gh));
        } else {
            QFont font(cachedFamily);
            const int targetPx = std::max(8, static_cast<int>(std::lround(cachedFontPx * cachedDpr)));
            font.setPixelSize(targetPx);
            const QFont::Weight baseWeight = static_cast<QFont::Weight>(cachedFontWeight);
            font.setWeight(bold ? std::max(baseWeight, QFont::Bold) : baseWeight);
            font.setItalic(italic);
            font.setHintingPreference(QFont::PreferFullHinting);
            font.setStyleStrategy(static_cast<QFont::StyleStrategy>(
                QFont::PreferAntialias | QFont::NoSubpixelAntialias));

            painter.setRenderHint(QPainter::TextAntialiasing, true);
            const QString text = QString::fromUcs4(&cp, 1);
            if (nerdPua) {
                // Non-mono Nerd Font icons can be wider than 1 cell; fit and center cleanly inside cellPhysW.
                QFontMetricsF nfm(font);
                const QRectF br = nfm.tightBoundingRect(text);
                if (br.width() > cellPhysW * 0.94 && br.width() > 1.0) {
                    const qreal scale = (cellPhysW * 0.92) / br.width();
                    font.setPixelSize(std::max(8, static_cast<int>(std::floor(targetPx * scale))));
                }
                painter.setFont(font);
                painter.setPen(Qt::white);
                painter.drawText(QRectF(penX + 1.0, penY, cellPhysW, cellPhysH), Qt::AlignCenter, text);
            } else {
                painter.setFont(font);
                painter.setPen(Qt::white);
                const qreal baseY = penY + std::round(cachedBaseline * cachedDpr);
                painter.drawText(QPointF(penX + 1.0, baseY), text);
            }
        }
        painter.end();

        GlyphEntry entry;
        entry.u0 = static_cast<float>(penX) / static_cast<float>(kAtlasSize);
        entry.v0 = static_cast<float>(penY) / static_cast<float>(kAtlasSize);
        entry.u1 = static_cast<float>(penX + gw) / static_cast<float>(kAtlasSize);
        entry.v1 = static_cast<float>(penY + gh) / static_cast<float>(kAtlasSize);
        entry.drawW = static_cast<float>(gw / cachedDpr);
        entry.drawH = static_cast<float>(gh / cachedDpr);
        entry.offsetX = procedural ? 0.0f : static_cast<float>(-1.0 / cachedDpr);

        penX += gw + 1;
        shelfH = std::max(shelfH, gh);
        atlasDirty = true;

        return entries.emplace(key, entry).first->second;
    }

    void syncAtlasTexture(QQuickWindow *win)
    {
        if (!atlasDirty && atlasTexture) {
            return;
        }
        delete atlasTexture;
        atlasTexture = win->createTextureFromImage(atlasImage, QQuickWindow::TextureHasAlphaChannel);
        if (atlasTexture) {
            atlasTexture->setFiltering(QSGTexture::Nearest);
            atlasTexture->setHorizontalWrapMode(QSGTexture::ClampToEdge);
            atlasTexture->setVerticalWrapMode(QSGTexture::ClampToEdge);
        }
        glyphMaterial->texture = atlasTexture;
        glyphNode->markDirty(QSGNode::DirtyMaterial);
        atlasDirty = false;
    }

    QSGGeometryNode *bgNode = nullptr;
    QSGGeometryNode *glyphNode = nullptr;
    GlyphAtlasMaterial *glyphMaterial = nullptr;
    QSGTexture *atlasTexture = nullptr;

    QImage atlasImage;
    std::unordered_map<GlyphKey, GlyphEntry, GlyphKeyHash> entries;
    QString cachedFamily;
    int cachedFontPx = 13;
    int cachedFontWeight = QFont::Normal;
    qreal cachedDpr = 1.0;
    qreal cachedCellW = 8.0;
    qreal cachedCellH = 18.0;
    qreal cachedBaseline = 14.0;
    int penX = 1;
    int penY = 1;
    int shelfH = 0;
    bool atlasDirty = true;
};

QString resolveMonoFont(const QString &preferred)
{
    const QStringList candidates = {
        preferred,
        QStringLiteral("Monaspace Xenon NF"),
        QStringLiteral("CaskaydiaCove NFM"),
        QStringLiteral("CaskaydiaCove NF"),
        QStringLiteral("Cascadia Mono"),
        QStringLiteral("Cascadia Code"),
        QStringLiteral("JetBrains Mono"),
        QStringLiteral("Consolas"),
        QStringLiteral("Courier New")
    };
    const QStringList families = QFontDatabase::families();
    for (const QString &cand : candidates) {
        if (!cand.isEmpty()) {
            for (const QString &f : families) {
                if (f.compare(cand, Qt::CaseInsensitive) == 0) {
                    return f;
                }
            }
        }
    }
    return QStringLiteral("Consolas");
}

int xtermModifierParam(Qt::KeyboardModifiers mods)
{
    int m = 1;
    if (mods & Qt::ShiftModifier) m += 1;
    if (mods & Qt::AltModifier) m += 2;
    if (mods & Qt::ControlModifier) m += 4;
    return m;
}

} // namespace

TerminalItem::TerminalItem(QQuickItem *parent)
    : QQuickItem(parent)
    , m_buffer(std::make_unique<TerminalBuffer>(80, 24))
    , m_pty(createPlatformPty())
{
    setFlag(ItemHasContents, true);
    setFlag(ItemAcceptsInputMethod, true);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton | Qt::MiddleButton);
    setActiveFocusOnTab(true);
    setClip(true);
    setCursor(Qt::IBeamCursor);

    const TerminalPrefsData hostDefaults = TerminalProfile::detectHostDefaults();
    m_fontFamily = resolveMonoFont(hostDefaults.fontFamily);
    m_fontSize = hostDefaults.fontSizePx;
    m_fontWeight = static_cast<int>(TerminalProfile::parseWeight(hostDefaults.fontWeightName));
    m_cursorShape = hostDefaults.cursorShape;
    if (m_shellCommand.isEmpty()) {
        m_shellCommand = hostDefaults.shellCommand;
    }
    QFont::insertSubstitutions(m_fontFamily, {
        QStringLiteral("CaskaydiaCove NFM"),
        QStringLiteral("CaskaydiaCove NF"),
        QStringLiteral("Segoe UI Symbol"),
        QStringLiteral("Microsoft YaHei UI")
    });
    recomputeCellMetrics();

    m_buffer->setReplyCallback([this](const std::string &reply) {
        if (m_pty && m_pty->isRunning()) {
            m_pty->write(reply.data(), reply.size());
        }
    });

    // 120Hz frame coalescing timer (8ms) so high-throughput agent output renders silky smooth
    m_frameTimer.setInterval(8);
    connect(&m_frameTimer, &QTimer::timeout, this, &TerminalItem::flushPendingFrame);
    m_frameTimer.start();

    // Debounced ConPTY resize so dragging splits at 120fps never causes reflow flicker
    m_resizeDebounce.setSingleShot(true);
    m_resizeDebounce.setInterval(30);
    connect(&m_resizeDebounce, &QTimer::timeout, this, &TerminalItem::applyPendingPtyResize);

    // Gentle cursor blink
    m_cursorTimer.setInterval(530);
    connect(&m_cursorTimer, &QTimer::timeout, this, &TerminalItem::toggleCursorBlink);
    m_cursorTimer.start();
}

TerminalItem::~TerminalItem()
{
    stopShell();
}

void TerminalItem::componentComplete()
{
    QQuickItem::componentComplete();
    updateGridDimensions(true);
    if (m_autoStart && !m_startedOnce) {
        startShell(m_workingDir, m_shellCommand);
    }
}

void TerminalItem::recomputeCellMetrics()
{
    const qreal dpr = window() ? std::max<qreal>(1.0, window()->effectiveDevicePixelRatio())
                               : std::max<qreal>(1.0, QGuiApplication::primaryScreen()
                                                          ? QGuiApplication::primaryScreen()->devicePixelRatio()
                                                          : 1.0);
    QFont font(m_fontFamily);
    font.setPixelSize(std::max(8, static_cast<int>(std::lround(m_fontSize * dpr))));
    font.setWeight(static_cast<QFont::Weight>(m_fontWeight));
    font.setHintingPreference(QFont::PreferFullHinting);
    font.setStyleStrategy(static_cast<QFont::StyleStrategy>(
        QFont::PreferAntialias | QFont::NoSubpixelAntialias));
    QFontMetricsF fm(font);

    // Snap cell metrics to exact integer physical pixels so every glyph maps 1:1 to screen pixels!
    const qreal physCellW = std::max<qreal>(6.0, std::ceil(fm.horizontalAdvance(QLatin1Char('M'))));
    const qreal physCellH = std::max<qreal>(12.0, std::ceil(fm.height() * 1.18));
    const qreal physBase = std::round(fm.ascent() + (physCellH - fm.height()) * 0.5);

    m_cellW = physCellW / dpr;
    m_cellH = physCellH / dpr;
    m_baseline = physBase / dpr;
    m_padX = std::round(12.0 * dpr) / dpr;
    m_padY = std::round(8.0 * dpr) / dpr;
}

void TerminalItem::setFontSize(int px)
{
    px = std::clamp(px, 9, 28);
    if (m_fontSize == px) return;
    m_fontSize = px;
    recomputeCellMetrics();
    updateGridDimensions(true);
    update();
    emit fontSizeChanged();
}

void TerminalItem::setFontFamily(const QString &family)
{
    const QString resolved = resolveMonoFont(family);
    if (m_fontFamily == resolved) return;
    m_fontFamily = resolved;
    QFont::insertSubstitutions(m_fontFamily, {
        QStringLiteral("CaskaydiaCove NFM"),
        QStringLiteral("CaskaydiaCove NF"),
        QStringLiteral("Segoe UI Symbol"),
        QStringLiteral("Microsoft YaHei UI")
    });
    recomputeCellMetrics();
    updateGridDimensions(true);
    update();
    emit fontFamilyChanged();
}

void TerminalItem::setFontWeight(int weight)
{
    weight = std::clamp(weight, static_cast<int>(QFont::Thin), static_cast<int>(QFont::Black));
    if (m_fontWeight == weight) return;
    m_fontWeight = weight;
    recomputeCellMetrics();
    updateGridDimensions(true);
    update();
    emit fontWeightChanged();
}

void TerminalItem::setCursorShape(const QString &shape)
{
    if (m_cursorShape == shape) return;
    m_cursorShape = shape;
    update();
    emit cursorShapeChanged();
}

void TerminalItem::setWorkingDirectory(const QString &dir)
{
    if (m_workingDir == dir) return;
    m_workingDir = dir;
    emit workingDirectoryChanged();
}

void TerminalItem::setShellCommand(const QString &cmd)
{
    if (m_shellCommand == cmd) return;
    m_shellCommand = cmd;
    emit shellCommandChanged();
}

void TerminalItem::setAutoStart(bool v)
{
    if (m_autoStart == v) return;
    m_autoStart = v;
    emit autoStartChanged();
}

void TerminalItem::setDefaultForeground(const QColor &c)
{
    if (m_defaultFg == c) return;
    m_defaultFg = c;
    update();
    emit colorsChanged();
}

void TerminalItem::setCursorColor(const QColor &c)
{
    if (m_cursorColor == c) return;
    m_cursorColor = c;
    update();
    emit colorsChanged();
}

int TerminalItem::scrollOffset() const
{
    return m_buffer ? m_buffer->scrollOffset() : 0;
}

void TerminalItem::startShell(const QString &workingDir, const QString &command)
{
    m_startedOnce = true;
    if (!workingDir.isEmpty()) {
        m_workingDir = workingDir;
    }
    if (!command.isEmpty()) {
        m_shellCommand = command;
    }

    updateGridDimensions(true);

    const bool ok = m_pty->start(
        m_shellCommand,
        m_workingDir,
        m_cols,
        m_rows,
        [this](const char *data, size_t len) {
            m_buffer->feed(data, len);
            m_frameDirty.store(true, std::memory_order_release);
        },
        [this](int exitCode) {
            QMetaObject::invokeMethod(this, [this, exitCode]() {
                if (m_running) {
                    m_running = false;
                    emit runningChanged();
                }
                emit processExited(exitCode);
                const QByteArray notice = QStringLiteral("\r\n\x1b[90m[Process exited with code %1]\x1b[0m\r\n")
                                              .arg(exitCode)
                                              .toUtf8();
                m_buffer->feed(notice.constData(), static_cast<size_t>(notice.size()));
                update();
            }, Qt::QueuedConnection);
        });

    if (m_running != ok) {
        m_running = ok;
        emit runningChanged();
    }
    update();
}

void TerminalItem::stopShell()
{
    if (m_pty) {
        m_pty->stop();
    }
    if (m_running) {
        m_running = false;
        emit runningChanged();
    }
}

void TerminalItem::sendText(const QString &text)
{
    if (text.isEmpty()) return;
    m_buffer->resetScrollOffset();
    emit scrollOffsetChanged();
    sendRawBytes(text.toUtf8());
}

void TerminalItem::sendRawBytes(const QByteArray &bytes)
{
    if (bytes.isEmpty()) return;
    m_cursorBlinkOn = true;
    m_cursorTimer.start();
    if (m_pty && m_pty->isRunning()) {
        m_pty->write(bytes.constData(), static_cast<size_t>(bytes.size()));
    }
}

void TerminalItem::copySelection()
{
    if (!hasSelection()) return;
    const QString text = m_buffer->extractText(m_selStart.x(), m_selStart.y(), m_selEnd.x(), m_selEnd.y());
    if (!text.isEmpty()) {
        if (auto *cb = QGuiApplication::clipboard()) {
            cb->setText(text);
        }
    }
}

void TerminalItem::pasteClipboard()
{
    auto *cb = QGuiApplication::clipboard();
    if (!cb) return;
    QString text = cb->text();
    if (text.isEmpty()) return;
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\r"));
    text.replace(QStringLiteral("\n"), QStringLiteral("\r"));
    m_buffer->resetScrollOffset();
    emit scrollOffsetChanged();
    QByteArray utf8 = text.toUtf8();
    if (m_buffer->bracketedPaste()) {
        QByteArray wrapped;
        wrapped.reserve(utf8.size() + 16);
        wrapped.append("\x1b[200~");
        wrapped.append(utf8);
        wrapped.append("\x1b[201~");
        sendRawBytes(wrapped);
    } else {
        sendRawBytes(utf8);
    }
}

void TerminalItem::clearScreen()
{
    m_buffer->clearScreenAndScrollback();
    clearSelection();
    emit scrollOffsetChanged();
    // Also send Ctrl+L to redraw prompt cleanly
    if (m_pty && m_pty->isRunning()) {
        sendRawBytes(QByteArray("\x0c", 1));
    }
    update();
}

void TerminalItem::focusTerminal()
{
    forceActiveFocus(Qt::MouseFocusReason);
    m_cursorBlinkOn = true;
    m_cursorTimer.start();
    update();
}

QString TerminalItem::readScreenText() const
{
    if (!m_buffer) return QString();
    return m_buffer->extractText(0, 0, m_cols - 1, m_rows - 1);
}

void TerminalItem::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        updateGridDimensions(false);
        update();
    }
}

void TerminalItem::updateGridDimensions(bool immediatePty)
{
    const qreal availW = std::max<qreal>(m_cellW * 4, width() - m_padX * 2.0);
    const qreal availH = std::max<qreal>(m_cellH * 2, height() - m_padY * 2.0);
    const int newCols = std::clamp(static_cast<int>(std::floor(availW / m_cellW)), 10, 400);
    const int newRows = std::clamp(static_cast<int>(std::floor(availH / m_cellH)), 3, 200);

    if (newCols != m_cols || newRows != m_rows) {
        m_cols = newCols;
        m_rows = newRows;
        m_buffer->resize(m_cols, m_rows);
        clearSelection();
        emit gridSizeChanged();

        if (immediatePty) {
            m_ptyResizePending = false;
            m_resizeDebounce.stop();
            if (m_pty && m_pty->isRunning()) {
                m_pty->resize(m_cols, m_rows);
            }
        } else {
            m_ptyResizePending = true;
            m_resizeDebounce.start();
        }
    }
}

void TerminalItem::applyPendingPtyResize()
{
    if (!m_ptyResizePending) return;
    m_ptyResizePending = false;
    if (m_pty && m_pty->isRunning()) {
        m_pty->resize(m_cols, m_rows);
    }
}

void TerminalItem::flushPendingFrame()
{
    if (!m_frameDirty.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    TermRenderSnapshot snap;
    m_buffer->copyRenderSnapshot(snap);
    if (!snap.title.isEmpty() && snap.title != m_title) {
        m_title = snap.title;
        emit titleChanged();
    }
    update();
}

void TerminalItem::toggleCursorBlink()
{
    if (!hasActiveFocus()) {
        m_cursorBlinkOn = true;
        return;
    }
    m_cursorBlinkOn = !m_cursorBlinkOn;
    update();
}

bool TerminalItem::event(QEvent *ev)
{
    // Intercept Tab & Shift+Tab so Qt Quick focus navigation never steals shell completion!
    if (ev->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(ev);
        if (ke->key() == Qt::Key_Tab || ke->key() == Qt::Key_Backtab) {
            keyPressEvent(ke);
            return true;
        }
    }
    return QQuickItem::event(ev);
}

void TerminalItem::keyPressEvent(QKeyEvent *ev)
{
    const int key = ev->key();
    const Qt::KeyboardModifiers mods = ev->modifiers();
    const bool ctrl = (mods & Qt::ControlModifier) != 0;
    const bool alt = (mods & Qt::AltModifier) != 0;
    const bool shift = (mods & Qt::ShiftModifier) != 0;

    // Ignore pure modifier keys
    if (key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt ||
        key == Qt::Key_Meta || key == Qt::Key_CapsLock || key == Qt::Key_NumLock) {
        ev->ignore();
        return;
    }

    // Copy / Paste shortcuts
    if (ctrl && shift && key == Qt::Key_C) {
        copySelection();
        ev->accept();
        return;
    }
    if (ctrl && shift && key == Qt::Key_V) {
        pasteClipboard();
        ev->accept();
        return;
    }
    // Convenience: Ctrl+C copies ONLY if there is an active selection; otherwise ALWAYS sends SIGINT (\x03)!
    if (ctrl && !shift && !alt && key == Qt::Key_C && hasSelection()) {
        copySelection();
        clearSelection();
        update();
        ev->accept();
        return;
    }

    // Shift + PageUp/PageDown scrollback
    if (shift && !ctrl && !alt && key == Qt::Key_PageUp) {
        m_buffer->scrollLines(std::max(1, m_rows - 2));
        emit scrollOffsetChanged();
        update();
        ev->accept();
        return;
    }
    if (shift && !ctrl && !alt && key == Qt::Key_PageDown) {
        m_buffer->scrollLines(-std::max(1, m_rows - 2));
        emit scrollOffsetChanged();
        update();
        ev->accept();
        return;
    }

    // Any real terminal input snaps back to live bottom and clears selection
    if (m_buffer->scrollOffset() > 0) {
        m_buffer->resetScrollOffset();
        emit scrollOffsetChanged();
    }
    if (hasSelection()) {
        clearSelection();
        update();
    }

    QByteArray seq;
    const bool appCursor = m_buffer->appCursorKeys();
    const int modParam = xtermModifierParam(mods);

    auto encodeArrow = [&](char code) {
        if (modParam > 1) {
            seq = QStringLiteral("\x1b[1;%1%2").arg(modParam).arg(QLatin1Char(code)).toLatin1();
        } else if (appCursor) {
            seq = QByteArray("\x1bO", 2) + code;
        } else {
            seq = QByteArray("\x1b[", 2) + code;
        }
    };

    auto encodeTilde = [&](int num) {
        if (modParam > 1) {
            seq = QStringLiteral("\x1b[%1;%2~").arg(num).arg(modParam).toLatin1();
        } else {
            seq = QStringLiteral("\x1b[%1~").arg(num).toLatin1();
        }
    };

    switch (key) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
        seq = alt ? QByteArray("\x1b\r") : QByteArray("\r");
        break;
    case Qt::Key_Backspace:
        if (alt) seq = QByteArray("\x1b\x7f");
        else if (ctrl) seq = QByteArray("\x08");
        else seq = QByteArray("\x7f");
        break;
    case Qt::Key_Tab:
        seq = shift ? QByteArray("\x1b[Z") : QByteArray("\t");
        break;
    case Qt::Key_Backtab:
        seq = QByteArray("\x1b[Z");
        break;
    case Qt::Key_Escape:
        seq = QByteArray("\x1b");
        break;
    case Qt::Key_Up:    encodeArrow('A'); break;
    case Qt::Key_Down:  encodeArrow('B'); break;
    case Qt::Key_Right: encodeArrow('C'); break;
    case Qt::Key_Left:  encodeArrow('D'); break;
    case Qt::Key_Home:  encodeArrow('H'); break;
    case Qt::Key_End:   encodeArrow('F'); break;
    case Qt::Key_Insert:   encodeTilde(2); break;
    case Qt::Key_Delete:   encodeTilde(3); break;
    case Qt::Key_PageUp:   encodeTilde(5); break;
    case Qt::Key_PageDown: encodeTilde(6); break;
    case Qt::Key_F1:  seq = (modParam > 1) ? QStringLiteral("\x1b[1;%1P").arg(modParam).toLatin1() : QByteArray("\x1bOP"); break;
    case Qt::Key_F2:  seq = (modParam > 1) ? QStringLiteral("\x1b[1;%1Q").arg(modParam).toLatin1() : QByteArray("\x1bOQ"); break;
    case Qt::Key_F3:  seq = (modParam > 1) ? QStringLiteral("\x1b[1;%1R").arg(modParam).toLatin1() : QByteArray("\x1bOR"); break;
    case Qt::Key_F4:  seq = (modParam > 1) ? QStringLiteral("\x1b[1;%1S").arg(modParam).toLatin1() : QByteArray("\x1bOS"); break;
    case Qt::Key_F5:  encodeTilde(15); break;
    case Qt::Key_F6:  encodeTilde(17); break;
    case Qt::Key_F7:  encodeTilde(18); break;
    case Qt::Key_F8:  encodeTilde(19); break;
    case Qt::Key_F9:  encodeTilde(20); break;
    case Qt::Key_F10: encodeTilde(21); break;
    case Qt::Key_F11: encodeTilde(23); break;
    case Qt::Key_F12: encodeTilde(24); break;
    default:
        if (ctrl && !alt) {
            // Let global UI zoom shortcuts (Ctrl+=, Ctrl++, Ctrl+-, Ctrl+0) bubble up to the Window
            if (!shift && (key == Qt::Key_Plus || key == Qt::Key_Equal || key == Qt::Key_Minus || key == Qt::Key_0)) {
                ev->ignore();
                return;
            }
            if (key >= Qt::Key_A && key <= Qt::Key_Z) {
                char ctrlByte = static_cast<char>(key - Qt::Key_A + 1);
                seq.append(ctrlByte);
            } else if (key == Qt::Key_BracketLeft) {
                seq.append('\x1b');
            } else if (key == Qt::Key_Backslash) {
                seq.append('\x1c');
            } else if (key == Qt::Key_BracketRight) {
                seq.append('\x1d');
            } else if (key == Qt::Key_AsciiCircum || key == Qt::Key_6) {
                seq.append('\x1e');
            } else if (key == Qt::Key_Underscore) {
                seq.append('\x1f');
            } else if (key == Qt::Key_Space || key == Qt::Key_2) {
                seq.append('\x00');
            }
        } else {
            const QString txt = ev->text();
            if (!txt.isEmpty()) {
                if (alt && !ctrl) {
                    seq.append('\x1b');
                }
                seq.append(txt.toUtf8());
            }
        }
        break;
    }

    if (!seq.isEmpty()) {
        sendRawBytes(seq);
        ev->accept();
    } else {
        ev->ignore();
    }
}

void TerminalItem::inputMethodEvent(QInputMethodEvent *ev)
{
    m_preeditText = ev->preeditString();
    const QString commit = ev->commitString();
    if (!commit.isEmpty()) {
        m_preeditText.clear();
        sendText(commit);
    }
    update();
    ev->accept();
}

QVariant TerminalItem::inputMethodQuery(Qt::InputMethodQuery query) const
{
    if (query == Qt::ImEnabled) {
        return true;
    }
    if (query == Qt::ImCursorRectangle) {
        TermRenderSnapshot snap;
        m_buffer->copyRenderSnapshot(snap);
        const qreal x = m_padX + snap.cursorCol * m_cellW;
        const qreal y = m_padY + snap.cursorRow * m_cellH;
        return QRectF(x, y, m_cellW, m_cellH);
    }
    if (query == Qt::ImFont) {
        QFont f(m_fontFamily);
        f.setPixelSize(m_fontSize);
        return f;
    }
    return QQuickItem::inputMethodQuery(query);
}

QPoint TerminalItem::pixelToCell(const QPointF &pos) const
{
    const int col = std::clamp(static_cast<int>(std::floor((pos.x() - m_padX) / m_cellW)), 0, m_cols - 1);
    const int row = std::clamp(static_cast<int>(std::floor((pos.y() - m_padY) / m_cellH)), 0, m_rows - 1);
    return QPoint(col, row);
}

bool TerminalItem::hasSelection() const
{
    return m_hasSelection && m_selStart != m_selEnd;
}

void TerminalItem::clearSelection()
{
    m_selecting = false;
    m_hasSelection = false;
    m_selStart = QPoint(-1, -1);
    m_selEnd = QPoint(-1, -1);
}

void TerminalItem::sendMouseSgr(int buttonCode, int col, int row, bool pressed)
{
    if (!m_buffer->mouseSgrMode()) return;
    QByteArray seq = QStringLiteral("\x1b[<%1;%2;%3%4")
                         .arg(buttonCode)
                         .arg(col + 1)
                         .arg(row + 1)
                         .arg(pressed ? QLatin1Char('M') : QLatin1Char('m'))
                         .toLatin1();
    sendRawBytes(seq);
}

void TerminalItem::mousePressEvent(QMouseEvent *ev)
{
    forceActiveFocus(Qt::MouseFocusReason);
    const QPoint cell = pixelToCell(ev->position());

    if (ev->button() == Qt::RightButton) {
        if (hasSelection()) {
            copySelection();
            clearSelection();
            update();
        } else {
            pasteClipboard();
        }
        ev->accept();
        return;
    }

    if (ev->button() == Qt::LeftButton) {
        if (m_buffer->mouseTrackingEnabled() && !(ev->modifiers() & Qt::ShiftModifier)) {
            sendMouseSgr(0, cell.x(), cell.y(), true);
            ev->accept();
            return;
        }
        m_selecting = true;
        m_hasSelection = false;
        m_selStart = cell;
        m_selEnd = cell;
        update();
        ev->accept();
        return;
    }

    QQuickItem::mousePressEvent(ev);
}

void TerminalItem::mouseMoveEvent(QMouseEvent *ev)
{
    if (m_selecting && (ev->buttons() & Qt::LeftButton)) {
        const QPoint cell = pixelToCell(ev->position());
        if (cell != m_selEnd) {
            m_selEnd = cell;
            m_hasSelection = (m_selStart != m_selEnd);
            update();
        }
        ev->accept();
        return;
    }
    QQuickItem::mouseMoveEvent(ev);
}

void TerminalItem::mouseReleaseEvent(QMouseEvent *ev)
{
    if (ev->button() == Qt::LeftButton) {
        if (m_buffer->mouseTrackingEnabled() && !(ev->modifiers() & Qt::ShiftModifier)) {
            const QPoint cell = pixelToCell(ev->position());
            sendMouseSgr(0, cell.x(), cell.y(), false);
            ev->accept();
            return;
        }
        m_selecting = false;
        ev->accept();
        return;
    }
    QQuickItem::mouseReleaseEvent(ev);
}

void TerminalItem::mouseDoubleClickEvent(QMouseEvent *ev)
{
    if (ev->button() == Qt::LeftButton) {
        const QPoint cell = pixelToCell(ev->position());
        int c0 = cell.x(), c1 = cell.x();
        m_buffer->wordBoundsAt(cell.x(), cell.y(), c0, c1);
        m_selecting = false;
        m_hasSelection = true;
        m_selStart = QPoint(c0, cell.y());
        m_selEnd = QPoint(c1, cell.y());
        update();
        ev->accept();
        return;
    }
    QQuickItem::mouseDoubleClickEvent(ev);
}

void TerminalItem::wheelEvent(QWheelEvent *ev)
{
    const int dy = ev->angleDelta().y();
    if (dy == 0) {
        ev->ignore();
        return;
    }
    const int steps = (dy > 0) ? 3 : -3;

    if (m_buffer->altScreenActive()) {
        if (m_buffer->mouseTrackingEnabled() && m_buffer->mouseSgrMode()) {
            const QPoint cell = pixelToCell(ev->position());
            sendMouseSgr(dy > 0 ? 64 : 65, cell.x(), cell.y(), true);
        } else {
            const QByteArray arrow = (dy > 0)
                                         ? (m_buffer->appCursorKeys() ? QByteArray("\x1bOA") : QByteArray("\x1b[A"))
                                         : (m_buffer->appCursorKeys() ? QByteArray("\x1bOB") : QByteArray("\x1b[B"));
            for (int i = 0; i < 3; ++i) sendRawBytes(arrow);
        }
        ev->accept();
        return;
    }

    m_buffer->scrollLines(steps);
    emit scrollOffsetChanged();
    update();
    ev->accept();
}

void TerminalItem::focusInEvent(QFocusEvent *ev)
{
    QQuickItem::focusInEvent(ev);
    m_cursorBlinkOn = true;
    m_cursorTimer.start();
    update();
}

void TerminalItem::focusOutEvent(QFocusEvent *ev)
{
    QQuickItem::focusOutEvent(ev);
    m_cursorBlinkOn = true;
    update();
}

QSGNode *TerminalItem::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *)
{
    auto *root = static_cast<TerminalRootNode *>(oldNode);
    if (!root) {
        root = new TerminalRootNode();
    }

    QQuickWindow *win = window();
    if (!win) {
        return root;
    }

    const qreal dpr = std::max<qreal>(1.0, win->effectiveDevicePixelRatio());
    const float invDpr = static_cast<float>(1.0 / dpr);
    auto snapPx = [dpr](qreal v) -> float {
        return static_cast<float>(std::round(v * dpr) / dpr);
    };
    root->ensureAtlasParams(m_fontFamily, m_fontSize, m_fontWeight, dpr, m_cellW, m_cellH, m_baseline);

    TermRenderSnapshot snap;
    m_buffer->copyRenderSnapshot(snap);

    // Prepare normalized selection bounds
    QPoint s0 = m_selStart;
    QPoint s1 = m_selEnd;
    if (s0.y() > s1.y() || (s0.y() == s1.y() && s0.x() > s1.x())) {
        std::swap(s0, s1);
    }
    const bool selActive = hasSelection();

    auto isSelected = [&](int c, int r) -> bool {
        if (!selActive) return false;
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
        // Premultiplied alpha for QSGVertexColorMaterial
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

    const uint32_t defFgArgb = static_cast<uint32_t>(m_defaultFg.rgba());
    const uint32_t defBgOpaqueArgb = 0xFF0F1116u;

    const int rowCount = std::min(snap.rows, static_cast<int>(snap.visibleLines.size()));
    for (int r = 0; r < rowCount; ++r) {
        const auto &cells = snap.visibleLines[static_cast<size_t>(r)].cells;
        const int colCount = std::min(snap.cols, static_cast<int>(cells.size()));
        const float y = snapPx(m_padY + r * m_cellH);

        for (int c = 0; c < colCount; ++c) {
            const TermCell &cell = cells[static_cast<size_t>(c)];
            if (cell.width == 0) continue;

            const int span = (cell.width == 2) ? 2 : 1;
            const float x = snapPx(m_padX + c * m_cellW);
            const float cw = snapPx(m_cellW * span);
            const float ch = snapPx(m_cellH);

            bool inverse = (cell.attrs & TermCell::AttrInverse) != 0;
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
                           static_cast<uint8_t>(bg & 0xFF),
                           255);
            }

            if (isSelected(c, r)) {
                pushBgQuad(x, y, cw, ch, 88, 166, 255, 86);
            }

            const bool isCursorCell = snap.cursorVisible && r == snap.cursorRow && c == snap.cursorCol;
            if (isCursorCell && m_cursorBlinkOn) {
                if (hasActiveFocus()) {
                    if (m_cursorShape == QLatin1String("bar")) {
                        pushBgQuad(x, y + 1.0f, std::max(2.0f, static_cast<float>(2.0 * invDpr)), ch - 2.0f,
                                   static_cast<uint8_t>(m_cursorColor.red()),
                                   static_cast<uint8_t>(m_cursorColor.green()),
                                   static_cast<uint8_t>(m_cursorColor.blue()),
                                   240);
                    } else if (m_cursorShape == QLatin1String("underline")) {
                        pushBgQuad(x, y + ch - 3.0f, static_cast<float>(m_cellW), 2.0f,
                                   static_cast<uint8_t>(m_cursorColor.red()),
                                   static_cast<uint8_t>(m_cursorColor.green()),
                                   static_cast<uint8_t>(m_cursorColor.blue()),
                                   240);
                    } else {
                        pushBgQuad(x, y + 1.0f, static_cast<float>(m_cellW), ch - 2.0f,
                                   static_cast<uint8_t>(m_cursorColor.red()),
                                   static_cast<uint8_t>(m_cursorColor.green()),
                                   static_cast<uint8_t>(m_cursorColor.blue()),
                                   225);
                        fg = 0xFF0F1116u;
                    }
                } else {
                    const float t = 1.0f;
                    pushBgQuad(x, y + 1.0f, static_cast<float>(m_cellW), t, 180, 188, 200, 170);
                    pushBgQuad(x, y + ch - 2.0f, static_cast<float>(m_cellW), t, 180, 188, 200, 170);
                    pushBgQuad(x, y + 1.0f, t, ch - 2.0f, 180, 188, 200, 170);
                    pushBgQuad(x + static_cast<float>(m_cellW) - t, y + 1.0f, t, ch - 2.0f, 180, 188, 200, 170);
                }
            }

            if (!(cell.attrs & TermCell::AttrHidden) && cell.codepoint != U' ' && cell.codepoint != 0) {
                float fr = static_cast<float>((fg >> 16) & 0xFF) / 255.0f;
                float fgC = static_cast<float>((fg >> 8) & 0xFF) / 255.0f;
                float fb = static_cast<float>(fg & 0xFF) / 255.0f;
                float fa = (cell.attrs & TermCell::AttrDim) ? 0.58f : 1.0f;

                const auto &ge = root->getOrRasterize(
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
                           static_cast<uint8_t>(fg & 0xFF),
                           220);
            }
            if (cell.attrs & TermCell::AttrStrikethrough) {
                pushBgQuad(x, y + ch * 0.5f, cw, 1.0f,
                           static_cast<uint8_t>((fg >> 16) & 0xFF),
                           static_cast<uint8_t>((fg >> 8) & 0xFF),
                           static_cast<uint8_t>(fg & 0xFF),
                           200);
            }
        }
    }

    // Inline IME preedit overlay right at cursor position
    if (!m_preeditText.isEmpty()) {
        float px = static_cast<float>(m_padX + snap.cursorCol * m_cellW);
        const float py = static_cast<float>(m_padY + snap.cursorRow * m_cellH);
        const QList<uint> ucs4 = m_preeditText.toUcs4();
        for (uint cpRaw : ucs4) {
            const char32_t cp = static_cast<char32_t>(cpRaw);
            const int span = std::max(1, TerminalBuffer::charWidth(cp));
            const float cw = static_cast<float>(m_cellW * span);
            pushBgQuad(px, py, cw, static_cast<float>(m_cellH), 34, 42, 56, 240);
            pushBgQuad(px, py + static_cast<float>(m_cellH) - 2.0f, cw, 2.0f, 96, 165, 250, 255);
            const auto &ge = root->getOrRasterize(cp, false, false, span);
            pushGlyphQuad(px + ge.offsetX, py, ge, 0.96f, 0.97f, 1.0f, 1.0f);
            px += cw;
        }
    }

    // Subtle scrollback indicator bar on the far right when viewing history
    if (snap.maxScrollOffset > 0 && snap.scrollOffset > 0) {
        const float trackH = static_cast<float>(height() - 16.0);
        const float thumbH = std::max(24.0f, trackH * static_cast<float>(snap.rows) / static_cast<float>(snap.rows + snap.maxScrollOffset));
        const float ratio = 1.0f - static_cast<float>(snap.scrollOffset) / static_cast<float>(snap.maxScrollOffset);
        const float thumbY = 8.0f + ratio * (trackH - thumbH);
        pushBgQuad(static_cast<float>(width()) - 6.0f, thumbY, 3.0f, thumbH, 160, 174, 192, 140);
    }

    // Upload atlas texture ONLY when new glyphs were rasterized
    root->syncAtlasTexture(win);

    // Update GPU geometry 1: backgrounds, selection, cursor
    QSGGeometry *bgGeom = root->bgNode->geometry();
    bgGeom->allocate(static_cast<int>(bgVerts.size()), static_cast<int>(bgIndices.size()));
    if (!bgVerts.empty()) {
        std::memcpy(bgGeom->vertexData(), bgVerts.data(), bgVerts.size() * sizeof(QSGGeometry::ColoredPoint2D));
        std::memcpy(bgGeom->indexData(), bgIndices.data(), bgIndices.size() * sizeof(uint32_t));
    }
    root->bgNode->markDirty(QSGNode::DirtyGeometry);

    // Update GPU geometry 2: all colored terminal glyphs in 1 batched draw call
    QSGGeometry *gGeom = root->glyphNode->geometry();
    gGeom->allocate(static_cast<int>(glyphVerts.size()), static_cast<int>(glyphIndices.size()));
    if (!glyphVerts.empty()) {
        std::memcpy(gGeom->vertexData(), glyphVerts.data(), glyphVerts.size() * sizeof(GlyphVertex));
        std::memcpy(gGeom->indexData(), glyphIndices.data(), glyphIndices.size() * sizeof(uint32_t));
    }
    root->glyphNode->markDirty(QSGNode::DirtyGeometry);

    return root;
}
