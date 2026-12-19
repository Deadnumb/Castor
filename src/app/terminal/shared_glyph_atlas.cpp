#include "shared_glyph_atlas.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

struct AtlasRegistry {
    std::mutex mutex;
    std::unordered_map<SharedAtlasKey, std::weak_ptr<SharedGlyphAtlas>, SharedAtlasKeyHash> entries;
};

AtlasRegistry &registry()
{
    static AtlasRegistry s_registry;
    return s_registry;
}

} // namespace

std::shared_ptr<SharedGlyphAtlas> SharedGlyphAtlas::acquire(const QString &fontFamily,
                                                            int fontPixelSize,
                                                            qreal devicePixelRatio,
                                                            int fontWeight,
                                                            qreal cellW,
                                                            qreal cellH,
                                                            qreal baseline)
{
    const qreal clampedDpr = std::max<qreal>(1.0, devicePixelRatio);
    SharedAtlasKey key;
    key.fontFamilyLower = fontFamily.trimmed().toLower();
    key.fontPixelSize = std::max(8, fontPixelSize);
    key.dprHundredths = static_cast<int>(std::lround(clampedDpr * 100.0));
    key.fontWeight = fontWeight;

    auto &reg = registry();
    std::lock_guard<std::mutex> lock(reg.mutex);

    auto it = reg.entries.find(key);
    if (it != reg.entries.end()) {
        if (auto existing = it->second.lock()) {
            existing->ensureMetrics(cellW, cellH, baseline);
            return existing;
        }
        reg.entries.erase(it);
    }

    auto *raw = new SharedGlyphAtlas(key, fontFamily, clampedDpr, cellW, cellH, baseline);
    std::shared_ptr<SharedGlyphAtlas> atlas(raw, [key](SharedGlyphAtlas *ptr) {
        {
            auto &r = registry();
            std::lock_guard<std::mutex> g(r.mutex);
            auto entry = r.entries.find(key);
            if (entry != r.entries.end() && entry->second.expired()) {
                r.entries.erase(entry);
            }
        }
        delete ptr;
    });
    reg.entries.emplace(key, atlas);
    return atlas;
}

size_t SharedGlyphAtlas::activeAtlasCount()
{
    auto &reg = registry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    size_t count = 0;
    for (auto it = reg.entries.begin(); it != reg.entries.end(); ) {
        if (it->second.expired()) {
            it = reg.entries.erase(it);
        } else {
            ++count;
            ++it;
        }
    }
    return count;
}

size_t SharedGlyphAtlas::totalAllocatedBytes()
{
    auto &reg = registry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    size_t bytes = 0;
    for (auto it = reg.entries.begin(); it != reg.entries.end(); ) {
        if (auto sp = it->second.lock()) {
            bytes += sp->memoryBytes();
            ++it;
        } else {
            it = reg.entries.erase(it);
        }
    }
    return bytes;
}

SharedGlyphAtlas::SharedGlyphAtlas(SharedAtlasKey key,
                                   QString displayFamily,
                                   qreal dpr,
                                   qreal cellW,
                                   qreal cellH,
                                   qreal baseline)
    : m_key(std::move(key))
    , m_displayFamily(std::move(displayFamily))
    , m_dpr(dpr)
    , m_cellW(cellW)
    , m_cellH(cellH)
    , m_baseline(baseline)
{
}

void SharedGlyphAtlas::ensureMetrics(qreal cellW, qreal cellH, qreal baseline)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (std::abs(m_cellW - cellW) > 0.05 || std::abs(m_cellH - cellH) > 0.05 ||
        std::abs(m_baseline - baseline) > 0.05) {
        m_cellW = cellW;
        m_cellH = cellH;
        m_baseline = baseline;
        m_rasterizerConfigured = false;
    }
}

void SharedGlyphAtlas::setRasterizer(std::unique_ptr<GlyphRasterizer> rasterizer)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_rasterizer = std::move(rasterizer);
    m_rasterizerConfigured = false;
}

void SharedGlyphAtlas::ensureRasterizerLocked()
{
    if (!m_rasterizer) {
        m_rasterizer = GlyphRasterizer::createPlatformRasterizer();
        m_rasterizerConfigured = false;
    }
    if (m_rasterizer && !m_rasterizerConfigured) {
        m_rasterizer->configure(m_displayFamily, m_key.fontPixelSize, m_key.fontWeight,
                                m_dpr, m_cellW, m_cellH, m_baseline);
        m_rasterizerConfigured = true;
    }
}

int SharedGlyphAtlas::allocatePageLocked()
{
    AtlasPage page;
    page.image = QImage(kPageSize, kPageSize, QImage::Format_RGBA8888_Premultiplied);
    page.image.fill(Qt::transparent);
    page.penX = 1;
    page.penY = 1;
    page.shelfH = 0;
    page.revision = 1;
    const size_t pageBytes = static_cast<size_t>(page.image.sizeInBytes());
    m_pages.push_back(std::move(page));
    m_allocatedBytes.fetch_add(pageBytes, std::memory_order_relaxed);
    return static_cast<int>(m_pages.size()) - 1;
}

void SharedGlyphAtlas::resetPagesLocked()
{
    if (m_pages.empty()) {
        m_entries.clear();
        ++m_generation;
        return;
    }

    // Keep only page 0 and release extra pages cleanly back to the allocator.
    AtlasPage &first = m_pages[0];
    const uint64_t nextRev = first.revision + 1;
    first.image.fill(Qt::transparent);
    first.penX = 1;
    first.penY = 1;
    first.shelfH = 0;
    first.revision = nextRev;
    m_pages.resize(1);
    m_allocatedBytes.store(static_cast<size_t>(first.image.sizeInBytes()), std::memory_order_relaxed);
    m_entries.clear();
    ++m_generation;
}

void SharedGlyphAtlas::blitToPageLocked(AtlasPage &page, const QImage &src, int dstX, int dstY)
{
    QImage aligned = src;
    if (aligned.format() != QImage::Format_RGBA8888_Premultiplied &&
        aligned.format() != QImage::Format_RGBA8888) {
        aligned = aligned.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    }

    const int copyW = std::min(aligned.width(), kPageSize - dstX);
    const int copyH = std::min(aligned.height(), kPageSize - dstY);
    if (copyW <= 0 || copyH <= 0) {
        return;
    }

    const size_t rowBytes = static_cast<size_t>(copyW) * 4u;
    for (int y = 0; y < copyH; ++y) {
        std::memcpy(page.image.scanLine(dstY + y) + static_cast<size_t>(dstX) * 4u,
                    aligned.constScanLine(y),
                    rowBytes);
    }
}

SharedGlyphEntry SharedGlyphAtlas::getOrRasterize(const QString &grapheme,
                                                  char32_t cp,
                                                  bool bold,
                                                  bool italic,
                                                  int cellSpan)
{
    const uint8_t style = (bold ? 1u : 0u) | (italic ? 2u : 0u) | (cellSpan == 2 ? 4u : 0u);
    const GlyphKey key{cp, style, grapheme};

    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_entries.find(key);
    if (it != m_entries.end()) {
        return it->second;
    }

    ensureRasterizerLocked();
    const QString text = grapheme.isEmpty() ? QString::fromUcs4(&cp, 1) : grapheme;
    const GlyphRasterResult res = m_rasterizer
        ? m_rasterizer->rasterize(text, cp, bold, italic, cellSpan)
        : GlyphRasterResult{};

    if (res.width <= 0 || res.height <= 0 || res.image.isNull()) {
        SharedGlyphEntry emptyEntry;
        emptyEntry.empty = true;
        m_entries.emplace(key, emptyEntry);
        return emptyEntry;
    }

    const int gw = std::min(res.width, kPageSize - 2);
    const int gh = std::min(res.height, kPageSize - 2);

    int targetPage = -1;
    for (int i = 0; i < static_cast<int>(m_pages.size()); ++i) {
        AtlasPage &p = m_pages[static_cast<size_t>(i)];
        int nextX = p.penX;
        int nextY = p.penY;
        int nextShelf = p.shelfH;
        if (nextX + gw + 1 >= kPageSize) {
            nextX = 1;
            nextY += nextShelf + 1;
            nextShelf = 0;
        }
        if (nextY + gh + 1 < kPageSize) {
            targetPage = i;
            break;
        }
    }

    if (targetPage < 0) {
        if (static_cast<int>(m_pages.size()) < kMaxPages) {
            targetPage = allocatePageLocked();
        } else {
            resetPagesLocked();
            targetPage = 0;
        }
    }

    AtlasPage &page = m_pages[static_cast<size_t>(targetPage)];
    if (page.penX + gw + 1 >= kPageSize) {
        page.penX = 1;
        page.penY += page.shelfH + 1;
        page.shelfH = 0;
    }

    blitToPageLocked(page, res.image, page.penX, page.penY);

    constexpr float invPage = 1.0f / static_cast<float>(kPageSize);
    SharedGlyphEntry entry;
    entry.pageIndex = targetPage;
    entry.u0 = static_cast<float>(page.penX) * invPage;
    entry.v0 = static_cast<float>(page.penY) * invPage;
    entry.u1 = static_cast<float>(page.penX + gw) * invPage;
    entry.v1 = static_cast<float>(page.penY + gh) * invPage;
    entry.drawW = static_cast<float>(gw / m_dpr);
    entry.drawH = static_cast<float>(gh / m_dpr);
    entry.offsetX = static_cast<float>(res.offsetX / m_dpr);
    entry.offsetY = static_cast<float>(res.offsetY / m_dpr);
    entry.mode = res.isColorBgra ? 2.0f : (res.isSubpixelRgb ? 1.0f : 0.0f);
    entry.empty = false;

    page.penX += gw + 1;
    page.shelfH = std::max(page.shelfH, gh);
    ++page.revision;

    m_entries.emplace(key, entry);
    return entry;
}

size_t SharedGlyphAtlas::pageCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_pages.size();
}

size_t SharedGlyphAtlas::glyphCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_entries.size();
}

uint64_t SharedGlyphAtlas::generation() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_generation;
}

uint64_t SharedGlyphAtlas::pageRevision(size_t pageIndex) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (pageIndex >= m_pages.size()) {
        return 0;
    }
    return m_pages[pageIndex].revision;
}

QImage SharedGlyphAtlas::pageImageIfNewer(size_t pageIndex, uint64_t knownRevision, uint64_t &outRevision) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (pageIndex >= m_pages.size()) {
        outRevision = knownRevision;
        return QImage();
    }
    const AtlasPage &page = m_pages[pageIndex];
    if (page.revision == knownRevision) {
        outRevision = knownRevision;
        return QImage();
    }
    outRevision = page.revision;
    return page.image;
}
