#pragma once

#include "glyph_rasterizer.h"

#include <QFont>
#include <QHash>
#include <QImage>
#include <QString>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

/**
 * UV and placement metrics for a glyph packed inside a SharedGlyphAtlas page.
 */
struct SharedGlyphEntry {
    int pageIndex = 0;
    float u0 = 0.0f;
    float v0 = 0.0f;
    float u1 = 0.0f;
    float v1 = 0.0f;
    float drawW = 0.0f;
    float drawH = 0.0f;
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    float mode = 0.0f; // 0 = grayscale/Powerline, 1 = ClearType RGB, 2 = color glyph
    bool empty = false;
};

struct SharedAtlasKey {
    QString fontFamilyLower;
    int fontPixelSize = 13;
    int dprHundredths = 100;
    int fontWeight = QFont::Normal;

    bool operator==(const SharedAtlasKey &o) const noexcept
    {
        return fontPixelSize == o.fontPixelSize
            && dprHundredths == o.dprHundredths
            && fontWeight == o.fontWeight
            && fontFamilyLower == o.fontFamilyLower;
    }
};

struct SharedAtlasKeyHash {
    size_t operator()(const SharedAtlasKey &k) const noexcept
    {
        size_t h = static_cast<size_t>(qHash(k.fontFamilyLower));
        h ^= static_cast<size_t>(k.fontPixelSize) * 2654435761u + 0x9e3779b9u + (h << 6) + (h >> 2);
        h ^= static_cast<size_t>(k.dprHundredths) * 2246822519u + 0x9e3779b9u + (h << 6) + (h >> 2);
        h ^= static_cast<size_t>(k.fontWeight) * 3266489917u + 0x9e3779b9u + (h << 6) + (h >> 2);
        return h;
    }
};

/**
 * Globally shared, lazily paged RGBA8888 glyph atlas registry.
 *
 * Keyed by (fontFamily, fontPixelSize, devicePixelRatio, fontWeight). Pages are
 * fixed at 512x512 pixels and allocated on demand when glyphs arrive, so each
 * atlas starts at 0 bytes and typical ASCII sessions occupy a single 1 MiB page
 * shared across all matching terminal views. Each page carries a monotonic
 * revision counter so GPU sync uploads only pages modified since last sync.
 * Entries are removed from the registry automatically when the final consumer
 * drops its shared_ptr.
 *
 * Threading: all internal state is protected by m_mutex; snapshot reads return
 * implicitly shared QImage handles so GPU uploads proceed lock-free.
 */
class SharedGlyphAtlas {
public:
    static constexpr int kPageSize = 512;
    static constexpr int kMaxPages = 16;

    static std::shared_ptr<SharedGlyphAtlas> acquire(const QString &fontFamily,
                                                     int fontPixelSize,
                                                     qreal devicePixelRatio,
                                                     int fontWeight = QFont::Normal,
                                                     qreal cellW = 8.0,
                                                     qreal cellH = 18.0,
                                                     qreal baseline = 14.0);

    static size_t activeAtlasCount();
    static size_t totalAllocatedBytes();

    SharedGlyphAtlas(const SharedGlyphAtlas &) = delete;
    SharedGlyphAtlas &operator=(const SharedGlyphAtlas &) = delete;

    const SharedAtlasKey &key() const noexcept { return m_key; }
    qreal devicePixelRatio() const noexcept { return m_dpr; }

    void ensureMetrics(qreal cellW, qreal cellH, qreal baseline);
    void setRasterizer(std::unique_ptr<GlyphRasterizer> rasterizer);

    SharedGlyphEntry getOrRasterize(const QString &grapheme,
                                    char32_t cp,
                                    bool bold,
                                    bool italic,
                                    int cellSpan);

    size_t pageCount() const;
    size_t memoryBytes() const noexcept { return m_allocatedBytes.load(std::memory_order_relaxed); }
    size_t glyphCount() const;
    uint64_t generation() const;
    uint64_t pageRevision(size_t pageIndex) const;

    // Returns a COW page snapshot only when the page's revision differs from knownRevision.
    QImage pageImageIfNewer(size_t pageIndex, uint64_t knownRevision, uint64_t &outRevision) const;

private:
    struct GlyphKey {
        char32_t cp = 0;
        uint8_t style = 0; // bit 0 = bold, bit 1 = italic, bit 2 = double-width
        QString grapheme;  // empty for single-codepoint cells

        bool operator==(const GlyphKey &o) const noexcept
        {
            return cp == o.cp && style == o.style && grapheme == o.grapheme;
        }
    };

    struct GlyphKeyHash {
        size_t operator()(const GlyphKey &k) const noexcept
        {
            size_t h = (static_cast<size_t>(k.cp) * 2654435761u) ^ (static_cast<size_t>(k.style) << 24);
            if (!k.grapheme.isEmpty()) {
                h ^= static_cast<size_t>(qHash(k.grapheme)) + 0x9e3779b9u + (h << 6) + (h >> 2);
            }
            return h;
        }
    };

    struct AtlasPage {
        QImage image;
        int penX = 1;
        int penY = 1;
        int shelfH = 0;
        uint64_t revision = 1;
    };

    SharedGlyphAtlas(SharedAtlasKey key,
                     QString displayFamily,
                     qreal dpr,
                     qreal cellW,
                     qreal cellH,
                     qreal baseline);

    void ensureRasterizerLocked();
    int allocatePageLocked();
    void blitToPageLocked(AtlasPage &page, const QImage &src, int dstX, int dstY);
    void resetPagesLocked();

    const SharedAtlasKey m_key;
    const QString m_displayFamily;
    const qreal m_dpr = 1.0;

    mutable std::mutex m_mutex;
    qreal m_cellW = 8.0;
    qreal m_cellH = 18.0;
    qreal m_baseline = 14.0;
    bool m_rasterizerConfigured = false;
    std::unique_ptr<GlyphRasterizer> m_rasterizer;
    std::vector<AtlasPage> m_pages;
    std::unordered_map<GlyphKey, SharedGlyphEntry, GlyphKeyHash> m_entries;
    uint64_t m_generation = 1;
    std::atomic<size_t> m_allocatedBytes{0};
};
