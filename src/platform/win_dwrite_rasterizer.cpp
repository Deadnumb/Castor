#include "platform/win_dwrite_rasterizer.h"

#ifdef Q_OS_WIN

#include "platform/qt_glyph_rasterizer.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dwrite.h>
#include <dwrite_2.h>

#include <QChar>
#include <QFont>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace {

template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { reset(); }

    ComPtr(const ComPtr &other) : m_ptr(other.m_ptr)
    {
        if (m_ptr) m_ptr->AddRef();
    }

    ComPtr(ComPtr &&other) noexcept : m_ptr(other.m_ptr)
    {
        other.m_ptr = nullptr;
    }

    ComPtr &operator=(const ComPtr &other)
    {
        if (this != &other) {
            reset();
            m_ptr = other.m_ptr;
            if (m_ptr) m_ptr->AddRef();
        }
        return *this;
    }

    ComPtr &operator=(ComPtr &&other) noexcept
    {
        if (this != &other) {
            reset();
            m_ptr = other.m_ptr;
            other.m_ptr = nullptr;
        }
        return *this;
    }

    void reset()
    {
        if (m_ptr) {
            m_ptr->Release();
            m_ptr = nullptr;
        }
    }

    T **put()
    {
        reset();
        return &m_ptr;
    }

    T *get() const noexcept { return m_ptr; }
    T *operator->() const noexcept { return m_ptr; }
    explicit operator bool() const noexcept { return m_ptr != nullptr; }

private:
    T *m_ptr = nullptr;
};

struct ClearTypeRunBitmap {
    RECT bounds{};
    std::vector<uint8_t> rgb; // Packed R, G, B coverage bytes (3 per pixel)
};

struct ColorLayerBitmap {
    RECT bounds{};
    std::vector<uint8_t> rgb; // Packed R, G, B coverage bytes (3 per pixel)
    DWRITE_COLOR_F color{1.0f, 1.0f, 1.0f, 1.0f};
};

// Synchronous stack-scoped IDWriteTextRenderer capturing ClearType 3x1 glyph runs.
class ClearTypeRunCollector final : public IDWriteTextRenderer {
public:
    ClearTypeRunCollector(IDWriteFactory *factory, IDWriteFactory2 *factory2, float baselineDeltaY)
        : m_factory(factory)
        , m_factory2(factory2)
        , m_baselineDeltaY(baselineDeltaY)
    {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppvObject) override
    {
        if (!ppvObject) return E_POINTER;
        if (riid == IID_IUnknown || riid == __uuidof(IDWritePixelSnapping) ||
            riid == __uuidof(IDWriteTextRenderer)) {
            *ppvObject = static_cast<IDWriteTextRenderer *>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void *, BOOL *isDisabled) override
    {
        *isDisabled = FALSE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void *, DWRITE_MATRIX *transform) override
    {
        transform->m11 = 1.0f;
        transform->m12 = 0.0f;
        transform->m21 = 0.0f;
        transform->m22 = 1.0f;
        transform->dx = 0.0f;
        transform->dy = 0.0f;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void *, FLOAT *pixelsPerDip) override
    {
        *pixelsPerDip = 1.0f;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawGlyphRun(
        void *,
        FLOAT baselineOriginX,
        FLOAT baselineOriginY,
        DWRITE_MEASURING_MODE measuringMode,
        DWRITE_GLYPH_RUN const *glyphRun,
        DWRITE_GLYPH_RUN_DESCRIPTION const *glyphRunDescription,
        IUnknown *) override
    {
        if (!glyphRun || glyphRun->glyphCount == 0 || !glyphRun->fontFace) {
            return S_OK;
        }

        // Fall back to Qt if DirectWrite resolved any glyph to .notdef (index 0).
        for (UINT32 i = 0; i < glyphRun->glyphCount; ++i) {
            if (glyphRun->glyphIndices[i] == 0) {
                hasMissingGlyph = true;
                return S_OK;
            }
        }

        // Rasterize COLR/CPAL color glyph layers natively via DirectWrite; fall back to Qt on any error.
        if (m_factory2) {
            ComPtr<IDWriteColorGlyphRunEnumerator> colorEnumerator;
            const HRESULT colorHr = m_factory2->TranslateColorGlyphRun(
                baselineOriginX,
                baselineOriginY,
                glyphRun,
                glyphRunDescription,
                measuringMode,
                nullptr,
                0,
                colorEnumerator.put());
            if (SUCCEEDED(colorHr) && colorEnumerator) {
                BOOL hasRun = FALSE;
                while (SUCCEEDED(colorEnumerator->MoveNext(&hasRun)) && hasRun) {
                    DWRITE_COLOR_GLYPH_RUN const *colorRun = nullptr;
                    if (FAILED(colorEnumerator->GetCurrentRun(&colorRun)) || !colorRun) {
                        hasError = true;
                        return S_OK;
                    }
                    if (!colorRun->glyphRun.fontFace || colorRun->glyphRun.glyphCount == 0) {
                        continue;
                    }
                    const FLOAT layerY = std::round(colorRun->baselineOriginY + m_baselineDeltaY);
                    ComPtr<IDWriteGlyphRunAnalysis> layerAnalysis;
                    HRESULT lhr = m_factory->CreateGlyphRunAnalysis(
                        &colorRun->glyphRun,
                        1.0f,
                        nullptr,
                        DWRITE_RENDERING_MODE_CLEARTYPE_NATURAL_SYMMETRIC,
                        DWRITE_MEASURING_MODE_NATURAL,
                        colorRun->baselineOriginX,
                        layerY,
                        layerAnalysis.put());
                    if (FAILED(lhr) || !layerAnalysis) {
                        hasError = true;
                        return S_OK;
                    }
                    RECT lBounds{};
                    lhr = layerAnalysis->GetAlphaTextureBounds(DWRITE_TEXTURE_CLEARTYPE_3x1, &lBounds);
                    if (FAILED(lhr)) {
                        hasError = true;
                        return S_OK;
                    }
                    const int lw = lBounds.right - lBounds.left;
                    const int lh = lBounds.bottom - lBounds.top;
                    if (lw <= 0 || lh <= 0) {
                        continue;
                    }
                    if (lw > 512 || lh > 512) {
                        hasError = true;
                        return S_OK;
                    }
                    ColorLayerBitmap layer;
                    layer.bounds = lBounds;
                    layer.color = (colorRun->paletteIndex == 0xFFFF)
                        ? DWRITE_COLOR_F{1.0f, 1.0f, 1.0f, 1.0f}
                        : colorRun->runColor;
                    layer.rgb.resize(static_cast<size_t>(lw) * static_cast<size_t>(lh) * 3u);
                    lhr = layerAnalysis->CreateAlphaTexture(
                        DWRITE_TEXTURE_CLEARTYPE_3x1,
                        &lBounds,
                        layer.rgb.data(),
                        static_cast<UINT32>(layer.rgb.size()));
                    if (FAILED(lhr)) {
                        hasError = true;
                        return S_OK;
                    }
                    colorLayers.push_back(std::move(layer));
                }
                if (colorLayers.empty()) {
                    hasColorGlyphFallback = true;
                }
                return S_OK;
            }
            if (colorHr != DWRITE_E_NOCOLOR) {
                hasError = true;
                return S_OK;
            }
        }

        const FLOAT snappedY = std::round(baselineOriginY + m_baselineDeltaY);
        ComPtr<IDWriteGlyphRunAnalysis> analysis;
        HRESULT hr = m_factory->CreateGlyphRunAnalysis(
            glyphRun,
            1.0f,
            nullptr,
            DWRITE_RENDERING_MODE_CLEARTYPE_NATURAL_SYMMETRIC,
            DWRITE_MEASURING_MODE_NATURAL,
            baselineOriginX,
            snappedY,
            analysis.put());
        if (FAILED(hr) || !analysis) {
            hasError = true;
            return S_OK;
        }

        RECT bounds{};
        hr = analysis->GetAlphaTextureBounds(DWRITE_TEXTURE_CLEARTYPE_3x1, &bounds);
        if (FAILED(hr)) {
            hasError = true;
            return S_OK;
        }

        const int w = bounds.right - bounds.left;
        const int h = bounds.bottom - bounds.top;
        if (w <= 0 || h <= 0) {
            return S_OK;
        }

        // Guard against pathological giant bounds from corrupted fonts.
        if (w > 512 || h > 512) {
            hasError = true;
            return S_OK;
        }

        const size_t bufBytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 3u;
        ClearTypeRunBitmap bmp;
        bmp.bounds = bounds;
        bmp.rgb.resize(bufBytes);

        hr = analysis->CreateAlphaTexture(
            DWRITE_TEXTURE_CLEARTYPE_3x1,
            &bounds,
            bmp.rgb.data(),
            static_cast<UINT32>(bufBytes));
        if (FAILED(hr)) {
            hasError = true;
            return S_OK;
        }

        runs.push_back(std::move(bmp));
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawUnderline(void *, FLOAT, FLOAT, DWRITE_UNDERLINE const *, IUnknown *) override
    {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void *, FLOAT, FLOAT, DWRITE_STRIKETHROUGH const *, IUnknown *) override
    {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawInlineObject(void *, FLOAT, FLOAT, IDWriteInlineObject *, BOOL, BOOL, IUnknown *) override
    {
        return S_OK;
    }

    std::vector<ClearTypeRunBitmap> runs;
    std::vector<ColorLayerBitmap> colorLayers;
    bool hasMissingGlyph = false;
    bool hasColorGlyphFallback = false;
    bool hasError = false;

private:
    IDWriteFactory *m_factory = nullptr;
    IDWriteFactory2 *m_factory2 = nullptr;
    float m_baselineDeltaY = 0.0f;
};

std::vector<const wchar_t *> filterInstalledFamilies(IDWriteFontCollection *collection,
                                                     std::initializer_list<const wchar_t *> candidates)
{
    std::vector<const wchar_t *> result;
    if (!collection) return result;
    for (const wchar_t *name : candidates) {
        UINT32 idx = 0;
        BOOL exists = FALSE;
        if (SUCCEEDED(collection->FindFamilyName(name, &idx, &exists)) && exists) {
            result.push_back(name);
        }
    }
    return result;
}

uint8_t screenCombine(uint8_t a, uint8_t b) noexcept
{
    return static_cast<uint8_t>(255u - ((255u - static_cast<unsigned>(a)) * (255u - static_cast<unsigned>(b))) / 255u);
}

bool isVisibleCharacter(char32_t cp) noexcept
{
    if (cp <= 0x20 || cp == 0x7F || cp == 0xA0) return false;
    if (cp == 0x200B || cp == 0x200C || cp == 0x200D || cp == 0xFEFF) return false;
    return !QChar::isSpace(cp);
}

} // namespace

struct WinDWriteRasterizer::Impl {
    ComPtr<IDWriteFactory> factory;
    ComPtr<IDWriteFactory2> factory2;
    ComPtr<IDWriteFontFallback> fontFallback;
    ComPtr<IDWriteTextFormat> formats[4];
    DWRITE_PIXEL_GEOMETRY pixelGeometry = DWRITE_PIXEL_GEOMETRY_RGB;

    QtGlyphRasterizer fallback;

    QString family = QStringLiteral("Cascadia Mono");
    int fontPx = 13;
    int fontWeight = QFont::Normal;
    qreal dpr = 1.0;
    qreal cellW = 8.0;
    qreal cellH = 18.0;
    qreal baseline = 14.0;
    float physFontPx = 13.0f;
    qreal physBaseline = 14.0;

    Impl()
    {
        IUnknown *rawFactory = nullptr;
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &rawFactory)) || !rawFactory) {
            return;
        }
        *factory.put() = static_cast<IDWriteFactory *>(rawFactory);

        IDWriteFactory2 *rawFactory2 = nullptr;
        if (SUCCEEDED(factory->QueryInterface(__uuidof(IDWriteFactory2), reinterpret_cast<void **>(&rawFactory2))) && rawFactory2) {
            *factory2.put() = rawFactory2;
        }

        ComPtr<IDWriteRenderingParams> defaultParams;
        if (SUCCEEDED(factory->CreateRenderingParams(defaultParams.put())) && defaultParams) {
            pixelGeometry = defaultParams->GetPixelGeometry();
        }

        buildFontFallback();
    }

    void buildFontFallback()
    {
        if (!factory || !factory2) return;

        ComPtr<IDWriteFontCollection> sysCollection;
        if (FAILED(factory->GetSystemFontCollection(sysCollection.put())) || !sysCollection) {
            return;
        }

        ComPtr<IDWriteFontFallbackBuilder> builder;
        if (FAILED(factory2->CreateFontFallbackBuilder(builder.put())) || !builder) {
            return;
        }

        auto nerdFamilies = filterInstalledFamilies(sysCollection.get(), {
            L"CaskaydiaCove NFM",
            L"CaskaydiaCove NF",
            L"Monaspace Xenon NF",
            L"JetBrainsMono NFM",
            L"JetBrainsMono Nerd Font Mono",
            L"MesloLGS NF",
            L"Symbols Nerd Font Mono",
        });
        if (!nerdFamilies.empty()) {
            static constexpr DWRITE_UNICODE_RANGE kPuaRanges[] = {
                {0xE000, 0xF8FF},
                {0xF0000, 0xFFFFD},
            };
            builder->AddMapping(
                kPuaRanges, 2,
                nerdFamilies.data(), static_cast<UINT32>(nerdFamilies.size()),
                sysCollection.get());
        }

        auto cjkFamilies = filterInstalledFamilies(sysCollection.get(), {
            L"Microsoft YaHei UI",
            L"Microsoft YaHei",
            L"Sarasa Mono SC",
            L"Noto Sans CJK SC",
        });
        if (!cjkFamilies.empty()) {
            static constexpr DWRITE_UNICODE_RANGE kCjkRanges[] = {
                {0x2E80, 0x33FF},
                {0x3400, 0x9FFF},
                {0xF900, 0xFAFF},
                {0xFE30, 0xFE4F},
                {0xFF00, 0xFFEF},
            };
            builder->AddMapping(
                kCjkRanges, 5,
                cjkFamilies.data(), static_cast<UINT32>(cjkFamilies.size()),
                sysCollection.get());
        }

        auto symbolFamilies = filterInstalledFamilies(sysCollection.get(), {
            L"Segoe UI Symbol",
        });
        if (!symbolFamilies.empty()) {
            static constexpr DWRITE_UNICODE_RANGE kSymbolRanges[] = {
                {0x2190, 0x2BFF},
            };
            builder->AddMapping(
                kSymbolRanges, 1,
                symbolFamilies.data(), static_cast<UINT32>(symbolFamilies.size()),
                sysCollection.get());
        }

        ComPtr<IDWriteFontFallback> sysFallback;
        if (SUCCEEDED(factory2->GetSystemFontFallback(sysFallback.put())) && sysFallback) {
            builder->AddMappings(sysFallback.get());
        }

        builder->CreateFontFallback(fontFallback.put());
    }

    ComPtr<IDWriteTextFormat> createFormat(float emSizePx, bool bold, bool italic) const
    {
        ComPtr<IDWriteTextFormat> fmt;
        if (!factory) return fmt;

        const std::wstring famW = family.toStdWString();
        const int baseWeight = std::clamp(fontWeight, 100, 950);
        const DWRITE_FONT_WEIGHT dwWeight = static_cast<DWRITE_FONT_WEIGHT>(
            bold ? std::max(baseWeight, static_cast<int>(DWRITE_FONT_WEIGHT_BOLD)) : baseWeight);
        const DWRITE_FONT_STYLE dwStyle = italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL;

        HRESULT hr = factory->CreateTextFormat(
            famW.c_str(),
            nullptr,
            dwWeight,
            dwStyle,
            DWRITE_FONT_STRETCH_NORMAL,
            emSizePx,
            L"en-US",
            fmt.put());
        if (FAILED(hr) || !fmt) {
            return {};
        }

        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

        if (fontFallback) {
            IDWriteTextFormat1 *rawFmt1 = nullptr;
            if (SUCCEEDED(fmt->QueryInterface(__uuidof(IDWriteTextFormat1), reinterpret_cast<void **>(&rawFmt1))) && rawFmt1) {
                ComPtr<IDWriteTextFormat1> fmt1;
                *fmt1.put() = rawFmt1;
                fmt1->SetFontFallback(fontFallback.get());
            }
        }
        return fmt;
    }

    void rebuildFormats()
    {
        for (int i = 0; i < 4; ++i) {
            formats[i] = createFormat(physFontPx, (i & 1) != 0, (i & 2) != 0);
        }
    }

    bool collectRuns(IDWriteTextFormat *fmt,
                     const QString &text,
                     bool nerdPua,
                     int cellSpan,
                     qreal cellPhysW,
                     std::vector<ClearTypeRunBitmap> &outRuns,
                     std::vector<ColorLayerBitmap> &outColorLayers,
                     bool &outNeedsFallback) const
    {
        outRuns.clear();
        outColorLayers.clear();
        outNeedsFallback = false;

        ComPtr<IDWriteTextLayout> layout;
        const HRESULT hr = factory->CreateTextLayout(
            reinterpret_cast<const WCHAR *>(text.utf16()),
            static_cast<UINT32>(text.size()),
            fmt,
            4096.0f,
            4096.0f,
            layout.put());
        if (FAILED(hr) || !layout) {
            outNeedsFallback = true;
            return false;
        }

        DWRITE_LINE_METRICS lineMetrics{};
        UINT32 lineCount = 0;
        float baselineDeltaY = 0.0f;
        if (SUCCEEDED(layout->GetLineMetrics(&lineMetrics, 1, &lineCount)) && lineCount > 0) {
            baselineDeltaY = static_cast<float>(physBaseline) - lineMetrics.baseline;
        }

        float originX = 0.0f;
        if (cellSpan == 2 && !nerdPua) {
            DWRITE_TEXT_METRICS textMetrics{};
            if (SUCCEEDED(layout->GetMetrics(&textMetrics)) &&
                textMetrics.width > 0.0f &&
                textMetrics.width < static_cast<float>(cellPhysW)) {
                originX = std::floor((static_cast<float>(cellPhysW) - textMetrics.width) * 0.5f);
            }
        }

        ClearTypeRunCollector collector(factory.get(), factory2.get(), baselineDeltaY);
        if (FAILED(layout->Draw(nullptr, &collector, originX, 0.0f))) {
            outNeedsFallback = true;
            return false;
        }

        if (collector.hasColorGlyphFallback || collector.hasMissingGlyph || collector.hasError) {
            outNeedsFallback = true;
            return false;
        }

        outRuns = std::move(collector.runs);
        outColorLayers = std::move(collector.colorLayers);
        return true;
    }
};

WinDWriteRasterizer::WinDWriteRasterizer()
    : m_impl(std::make_unique<Impl>())
{
    configure(QStringLiteral("Cascadia Mono"), 13, QFont::Normal, 1.0, 8.0, 18.0, 14.0);
}

WinDWriteRasterizer::~WinDWriteRasterizer() = default;

bool WinDWriteRasterizer::isValid() const noexcept
{
    return m_impl && static_cast<bool>(m_impl->factory);
}

void WinDWriteRasterizer::configure(const QString &family, int fontPx, int fontWeight,
                                    qreal dpr, qreal cellW, qreal cellH, qreal baseline)
{
    m_impl->family = family;
    m_impl->fontPx = fontPx;
    m_impl->fontWeight = fontWeight;
    m_impl->dpr = std::max<qreal>(1.0, dpr);
    m_impl->cellW = cellW;
    m_impl->cellH = cellH;
    m_impl->baseline = baseline;
    m_impl->physFontPx = static_cast<float>(std::max(8, static_cast<int>(std::lround(fontPx * m_impl->dpr))));
    m_impl->physBaseline = std::round(baseline * m_impl->dpr);

    m_impl->fallback.configure(family, fontPx, fontWeight, dpr, cellW, cellH, baseline);
    m_impl->rebuildFormats();
}

GlyphRasterResult WinDWriteRasterizer::rasterize(const QString &text, char32_t primaryCp,
                                                 bool bold, bool italic, int cellSpan)
{
    if (text.isEmpty()) {
        return {};
    }

    const int span = std::max(1, cellSpan);
    const qreal cellPhysW = m_impl->cellW * span * m_impl->dpr;
    const qreal cellPhysH = m_impl->cellH * m_impl->dpr;

    if (text.size() == 1 && isProceduralPowerline(primaryCp)) {
        return rasterizeProceduralPowerline(primaryCp, cellPhysW, cellPhysH);
    }

    const int styleIdx = (bold ? 1 : 0) | (italic ? 2 : 0);
    if (!m_impl->factory || !m_impl->formats[styleIdx]) {
        return m_impl->fallback.rasterize(text, primaryCp, bold, italic, span);
    }

    const bool nerdPua = isNerdFontPua(primaryCp);
    std::vector<ClearTypeRunBitmap> runs;
    std::vector<ColorLayerBitmap> colorLayers;
    bool needsFallback = false;

    if (!m_impl->collectRuns(m_impl->formats[styleIdx].get(), text, nerdPua, span, cellPhysW,
                             runs, colorLayers, needsFallback) ||
        needsFallback) {
        return m_impl->fallback.rasterize(text, primaryCp, bold, italic, span);
    }

    if (!colorLayers.empty()) {
        int cMinX = std::numeric_limits<int>::max();
        int cMinY = std::numeric_limits<int>::max();
        int cMaxX = std::numeric_limits<int>::min();
        int cMaxY = std::numeric_limits<int>::min();
        for (const auto &layer : colorLayers) {
            cMinX = std::min(cMinX, static_cast<int>(layer.bounds.left));
            cMinY = std::min(cMinY, static_cast<int>(layer.bounds.top));
            cMaxX = std::max(cMaxX, static_cast<int>(layer.bounds.right));
            cMaxY = std::max(cMaxY, static_cast<int>(layer.bounds.bottom));
        }
        const int cw = cMaxX - cMinX;
        const int ch = cMaxY - cMinY;
        if (cw <= 0 || ch <= 0) {
            return m_impl->fallback.rasterize(text, primaryCp, bold, italic, span);
        }

        std::vector<float> accum(static_cast<size_t>(cw) * static_cast<size_t>(ch) * 4u, 0.0f);
        for (const auto &layer : colorLayers) {
            const int lw = layer.bounds.right - layer.bounds.left;
            const int lh = layer.bounds.bottom - layer.bounds.top;
            const int offX = static_cast<int>(layer.bounds.left) - cMinX;
            const int offY = static_cast<int>(layer.bounds.top) - cMinY;
            for (int y = 0; y < lh; ++y) {
                const uint8_t *srcRow = layer.rgb.data() + static_cast<size_t>(y) * static_cast<size_t>(lw) * 3u;
                float *dstRow = accum.data() + (static_cast<size_t>(offY + y) * static_cast<size_t>(cw) + static_cast<size_t>(offX)) * 4u;
                for (int x = 0; x < lw; ++x) {
                    const float cov = (static_cast<float>(srcRow[x * 3 + 0]) +
                                       static_cast<float>(srcRow[x * 3 + 1]) +
                                       static_cast<float>(srcRow[x * 3 + 2])) * (1.0f / (3.0f * 255.0f));
                    const float sa = cov * layer.color.a;
                    if (sa <= 0.0f) continue;
                    const float sr = layer.color.r * sa;
                    const float sg = layer.color.g * sa;
                    const float sb = layer.color.b * sa;
                    const float invSa = 1.0f - sa;
                    float *p = dstRow + x * 4;
                    p[0] = sr + p[0] * invSa;
                    p[1] = sg + p[1] * invSa;
                    p[2] = sb + p[2] * invSa;
                    p[3] = sa + p[3] * invSa;
                }
            }
        }

        QImage colorImg(cw, ch, QImage::Format_RGBA8888_Premultiplied);
        for (int y = 0; y < ch; ++y) {
            uchar *dstRow = colorImg.scanLine(y);
            const float *srcRow = accum.data() + static_cast<size_t>(y) * static_cast<size_t>(cw) * 4u;
            for (int x = 0; x < cw; ++x) {
                const float *p = srcRow + x * 4;
                dstRow[x * 4 + 0] = static_cast<uchar>(std::clamp(std::lround(p[0] * 255.0f), 0l, 255l));
                dstRow[x * 4 + 1] = static_cast<uchar>(std::clamp(std::lround(p[1] * 255.0f), 0l, 255l));
                dstRow[x * 4 + 2] = static_cast<uchar>(std::clamp(std::lround(p[2] * 255.0f), 0l, 255l));
                dstRow[x * 4 + 3] = static_cast<uchar>(std::clamp(std::lround(p[3] * 255.0f), 0l, 255l));
            }
        }

        GlyphRasterResult colorRes;
        colorRes.width = cw;
        colorRes.height = ch;
        colorRes.offsetX = cMinX;
        colorRes.offsetY = cMinY;
        colorRes.isSubpixelRgb = false;
        colorRes.isColorBgra = true;
        colorRes.image = std::move(colorImg);
        return colorRes;
    }

    if (runs.empty()) {
        if (isVisibleCharacter(primaryCp)) {
            return m_impl->fallback.rasterize(text, primaryCp, bold, italic, span);
        }
        return {};
    }

    auto computeUnionBounds = [](const std::vector<ClearTypeRunBitmap> &list,
                                 int &minX, int &minY, int &maxX, int &maxY) {
        minX = std::numeric_limits<int>::max();
        minY = std::numeric_limits<int>::max();
        maxX = std::numeric_limits<int>::min();
        maxY = std::numeric_limits<int>::min();
        for (const auto &run : list) {
            minX = std::min(minX, static_cast<int>(run.bounds.left));
            minY = std::min(minY, static_cast<int>(run.bounds.top));
            maxX = std::max(maxX, static_cast<int>(run.bounds.right));
            maxY = std::max(maxY, static_cast<int>(run.bounds.bottom));
        }
    };

    int minX = 0, minY = 0, maxX = 0, maxY = 0;
    computeUnionBounds(runs, minX, minY, maxX, maxY);
    int unionW = maxX - minX;
    int unionH = maxY - minY;

    // Fit-scale oversized Nerd Font PUA icons so they never clip or bleed across adjacent cells.
    if (nerdPua && unionW > 0 && unionH > 0) {
        const qreal maxW = cellPhysW * 0.94;
        const qreal maxH = cellPhysH * 0.92;
        if (unionW > maxW || unionH > maxH) {
            const qreal scale = std::min((cellPhysW * 0.92) / unionW, (cellPhysH * 0.90) / unionH);
            const float scaledPx = std::max(8.0f, static_cast<float>(std::floor(m_impl->physFontPx * scale)));
            if (scaledPx + 0.5f < m_impl->physFontPx) {
                ComPtr<IDWriteTextFormat> scaledFmt = m_impl->createFormat(scaledPx, bold, italic);
                if (scaledFmt) {
                    std::vector<ClearTypeRunBitmap> scaledRuns;
                    std::vector<ColorLayerBitmap> scaledColors;
                    bool scaledFallback = false;
                    if (m_impl->collectRuns(scaledFmt.get(), text, true, span, cellPhysW,
                                            scaledRuns, scaledColors, scaledFallback) &&
                        !scaledFallback && !scaledRuns.empty()) {
                        runs = std::move(scaledRuns);
                        computeUnionBounds(runs, minX, minY, maxX, maxY);
                        unionW = maxX - minX;
                        unionH = maxY - minY;
                    }
                }
            }
        }
    }

    if (unionW <= 0 || unionH <= 0) {
        return {};
    }

    // Store [R, G, B, max(R, G, B)] in Format_RGBA8888_Premultiplied so QSGTexture uploads
    // raw bytes verbatim without premultiplication conversion (since R, G, B <= A always holds).
    QImage img(unionW, unionH, QImage::Format_RGBA8888_Premultiplied);
    img.fill(Qt::transparent);

    const bool swapRB = (m_impl->pixelGeometry == DWRITE_PIXEL_GEOMETRY_BGR);

    for (const auto &run : runs) {
        const int rw = run.bounds.right - run.bounds.left;
        const int rh = run.bounds.bottom - run.bounds.top;
        const int dstOffX = static_cast<int>(run.bounds.left) - minX;
        const int dstOffY = static_cast<int>(run.bounds.top) - minY;

        for (int y = 0; y < rh; ++y) {
            uchar *dstRow = img.scanLine(dstOffY + y);
            const uint8_t *srcRow = run.rgb.data() + static_cast<size_t>(y) * static_cast<size_t>(rw) * 3u;
            for (int x = 0; x < rw; ++x) {
                uint8_t r = srcRow[x * 3 + 0];
                const uint8_t g = srcRow[x * 3 + 1];
                uint8_t b = srcRow[x * 3 + 2];
                if (swapRB) {
                    std::swap(r, b);
                }

                uchar *px = dstRow + (dstOffX + x) * 4;
                if (runs.size() > 1) {
                    r = screenCombine(px[0], r);
                    const uint8_t cg = screenCombine(px[1], g);
                    b = screenCombine(px[2], b);
                    px[0] = r;
                    px[1] = cg;
                    px[2] = b;
                    px[3] = std::max({r, cg, b});
                } else {
                    px[0] = r;
                    px[1] = g;
                    px[2] = b;
                    px[3] = std::max({r, g, b});
                }
            }
        }
    }

    GlyphRasterResult res;
    res.width = unionW;
    res.height = unionH;
    if (nerdPua) {
        res.offsetX = static_cast<int>(std::lround((cellPhysW - unionW) * 0.5));
        res.offsetY = static_cast<int>(std::lround((cellPhysH - unionH) * 0.5));
    } else {
        res.offsetX = minX;
        res.offsetY = minY;
    }
    res.isSubpixelRgb = true;
    res.isColorBgra = false;
    res.image = std::move(img);
    return res;
}

#endif // Q_OS_WIN
