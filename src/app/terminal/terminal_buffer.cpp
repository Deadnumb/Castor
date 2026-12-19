#include "terminal_buffer.h"

#include <ghostty/vt.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

namespace {

// Default 16-color ANSI palette tuned for dark backgrounds.
constexpr uint32_t kAnsi16[16] = {
    0xFF1E222A, // 0 Black
    0xFFF87171, // 1 Red
    0xFF4ADE80, // 2 Green
    0xFFFACC15, // 3 Yellow
    0xFF60A5FA, // 4 Blue
    0xFFC084FC, // 5 Magenta
    0xFF22D3EE, // 6 Cyan
    0xFFE5E7EB, // 7 White
    0xFF6B7280, // 8 Bright Black
    0xFFFCA5A5, // 9 Bright Red
    0xFF86EFAC, // 10 Bright Green
    0xFFFDE047, // 11 Bright Yellow
    0xFF93C5FD, // 12 Bright Blue
    0xFFD8B4FE, // 13 Bright Magenta
    0xFF67E8F9, // 14 Bright Cyan
    0xFFFFFFFF  // 15 Bright White
};

constexpr size_t kMaxScrollbackLines = 4000;
constexpr size_t kMaxScrollbackBytes = 16u * 1024u * 1024u;
constexpr uint32_t kDefaultFgRgb = 0xE6E8EEu;
constexpr uint32_t kDefaultBgRgb = 0x13151Au;

GhosttyColorRgb rgbFrom24(uint32_t rgb)
{
    return GhosttyColorRgb{
        static_cast<uint8_t>((rgb >> 16) & 0xFFu),
        static_cast<uint8_t>((rgb >> 8) & 0xFFu),
        static_cast<uint8_t>(rgb & 0xFFu),
    };
}

uint32_t argbFromRgb(const GhosttyColorRgb &c)
{
    return 0xFF000000u
         | (static_cast<uint32_t>(c.r) << 16)
         | (static_cast<uint32_t>(c.g) << 8)
         | static_cast<uint32_t>(c.b);
}

bool queryMode(GhosttyTerminal term, GhosttyMode mode)
{
    if (!term) return false;
    GhosttyTerminalModeConfig cfg{mode, false};
    if (ghostty_terminal_get(term, GHOSTTY_TERMINAL_DATA_MODE, &cfg) == GHOSTTY_SUCCESS) {
        return cfg.value;
    }
    return false;
}

} // namespace

struct TerminalBuffer::Impl {
    GhosttyTerminal term = nullptr;
    GhosttyRenderState renderState = nullptr;
    GhosttyRenderStateRowIterator rowIter = nullptr;
    GhosttyRenderStateRowCells rowCells = nullptr;
    GhosttyColorRgb defaultFg = rgbFrom24(kDefaultFgRgb);
    GhosttyColorRgb defaultBg = rgbFrom24(kDefaultBgRgb);
    bool usesHollowDefaultSentinel = false;

    ~Impl() {
        if (rowCells) ghostty_render_state_row_cells_free(rowCells);
        if (rowIter) ghostty_render_state_row_iterator_free(rowIter);
        if (renderState) ghostty_render_state_free(renderState);
        if (term) ghostty_terminal_free(term);
    }

    static void onWritePty(GhosttyTerminal, void *userdata, const uint8_t *data, size_t len) {
        auto *self = static_cast<TerminalBuffer *>(userdata);
        if (!self || !data || len == 0) return;
        std::string reply(reinterpret_cast<const char *>(data), len);
        if (self->m_pendingReplies) {
            self->m_pendingReplies->push_back(std::move(reply));
        }
    }

    static void onTitleChanged(GhosttyTerminal term, void *userdata) {
        auto *self = static_cast<TerminalBuffer *>(userdata);
        if (!self || !term) return;
        GhosttyString titleStr{nullptr, 0};
        if (ghostty_terminal_get(term, GHOSTTY_TERMINAL_DATA_TITLE, &titleStr) == GHOSTTY_SUCCESS &&
            titleStr.ptr && titleStr.len > 0) {
            const QString parsed = QString::fromUtf8(
                reinterpret_cast<const char *>(titleStr.ptr),
                static_cast<qsizetype>(titleStr.len)).trimmed();
            if (!parsed.isEmpty()) {
                self->m_title = parsed;
            }
        }
    }

    static bool onSizeQuery(GhosttyTerminal, void *userdata, GhosttySizeReportSize *outSize) {
        auto *self = static_cast<TerminalBuffer *>(userdata);
        if (!self || !outSize) return false;
        outSize->rows = static_cast<uint16_t>(std::clamp(self->m_rows, 1, 65535));
        outSize->columns = static_cast<uint16_t>(std::clamp(self->m_cols, 1, 65535));
        outSize->cell_width = static_cast<uint32_t>(std::clamp(self->m_cellPxW, 1, 512));
        outSize->cell_height = static_cast<uint32_t>(std::clamp(self->m_cellPxH, 1, 512));
        return true;
    }

    static bool onColorSchemeQuery(GhosttyTerminal, void *userdata, GhosttyColorScheme *outScheme) {
        auto *self = static_cast<TerminalBuffer *>(userdata);
        if (!self || !self->m_impl || !outScheme) return false;
        const double lum = ghostty_color_perceived_luminance(&self->m_impl->defaultBg);
        *outScheme = (lum > 0.5) ? GHOSTTY_COLOR_SCHEME_LIGHT : GHOSTTY_COLOR_SCHEME_DARK;
        return true;
    }

    static GhosttyString onXtVersion(GhosttyTerminal, void *) {
        static constexpr char kVersion[] = "Castor 0.1";
        return GhosttyString{reinterpret_cast<const uint8_t *>(kVersion), sizeof(kVersion) - 1};
    }

    static void onRenderHold(GhosttyTerminal, void *userdata, bool held) {
        auto *self = static_cast<TerminalBuffer *>(userdata);
        if (!self) return;
        if (held && !self->m_syncOutput) {
            self->syncCacheLocked();
            self->m_frozenSnapshot = self->m_cachedSnapshot;
            self->m_hasFrozenSnapshot = true;
            self->m_frozenPendingConsume = true;
        } else if (!held) {
            self->m_hasFrozenSnapshot = false;
            self->m_frozenPendingConsume = false;
            self->m_cacheDirty = true;
            self->markAllDirtyLocked();
        }
        self->m_syncOutput = held;
    }
};

uint32_t TerminalBuffer::paletteColor(int idx)
{
    if (idx < 0) return kAnsi16[7];
    if (idx < 16) return kAnsi16[idx];
    if (idx < 232) {
        const int v = idx - 16;
        auto map6 = [](int c) -> uint32_t { return c == 0 ? 0u : static_cast<uint32_t>(55 + c * 40); };
        return 0xFF000000u | (map6(v / 36) << 16) | (map6((v / 6) % 6) << 8) | map6(v % 6);
    }
    if (idx < 256) {
        const uint32_t gray = static_cast<uint32_t>(8 + (idx - 232) * 10);
        return 0xFF000000u | (gray << 16) | (gray << 8) | gray;
    }
    return kAnsi16[7];
}

int TerminalBuffer::charWidth(char32_t cp)
{
    if (cp == 0 || cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) return 0;
    if ((cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x1AB0 && cp <= 0x1AFF) ||
        (cp >= 0x1DC0 && cp <= 0x1DFF) || (cp >= 0x20D0 && cp <= 0x20FF) ||
        (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0xFE20 && cp <= 0xFE2F) ||
        cp == 0x200B || cp == 0x200C || cp == 0x200D || cp == 0xFEFF) {
        return 0;
    }
    if ((cp >= 0x1100 && cp <= 0x115F) || cp == 0x2329 || cp == 0x232A ||
        (cp >= 0x2E80 && cp <= 0x303E) || (cp >= 0x3040 && cp <= 0xA4CF) ||
        (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
        (cp >= 0xFE10 && cp <= 0xFE19) || (cp >= 0xFE30 && cp <= 0xFE6F) ||
        (cp >= 0xFF00 && cp <= 0xFF60) || (cp >= 0xFFE0 && cp <= 0xFFE6) ||
        (cp >= 0x1F300 && cp <= 0x1FAFF) || (cp >= 0x20000 && cp <= 0x3FFFD)) {
        return 2;
    }
    return 1;
}

TerminalBuffer::TerminalBuffer(int cols, int rows)
    : m_impl(std::make_unique<Impl>())
    , m_cols(std::clamp(cols, 2, 1000))
    , m_rows(std::clamp(rows, 1, 500))
{
    ghostty_terminal_new(nullptr, &m_impl->term,
                         static_cast<uint16_t>(m_cols),
                         static_cast<uint16_t>(m_rows));
    ghostty_render_state_new(nullptr, &m_impl->renderState);
    ghostty_render_state_row_iterator_new(nullptr, &m_impl->rowIter);
    ghostty_render_state_row_cells_new(nullptr, &m_impl->rowCells);

    if (m_impl->term) {
        ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_USERDATA, this);
        ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_WRITE_PTY,
                             reinterpret_cast<const void *>(&Impl::onWritePty));
        ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_TITLE_CHANGED,
                             reinterpret_cast<const void *>(&Impl::onTitleChanged));
        ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_SIZE,
                             reinterpret_cast<const void *>(&Impl::onSizeQuery));
        ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_COLOR_SCHEME,
                             reinterpret_cast<const void *>(&Impl::onColorSchemeQuery));
        ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_XTVERSION,
                             reinterpret_cast<const void *>(&Impl::onXtVersion));
        ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_RENDER_HOLD,
                             reinterpret_cast<const void *>(&Impl::onRenderHold));

        std::array<GhosttyColorRgb, 256> palette{};
        for (int i = 0; i < 256; ++i) {
            palette[static_cast<size_t>(i)] = rgbFrom24(paletteColor(i));
        }
        ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_COLOR_PALETTE, palette.data());
        ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_COLOR_FOREGROUND, &m_impl->defaultFg);
        ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_COLOR_BACKGROUND, &m_impl->defaultBg);

        const size_t maxBytes = kMaxScrollbackBytes;
        const size_t maxLines = kMaxScrollbackLines;
        ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_SCROLLBACK_MAX_BYTES, &maxBytes);
        ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_SCROLLBACK_MAX_LINES, &maxLines);

        // Use BLOCK_HOLLOW as the unset/DECSCUSR-0 sentinel so user cursorShape prefs apply unless overridden.
        const GhosttyCursorStyle hollowDefault = GHOSTTY_CURSOR_STYLE_BLOCK_HOLLOW;
        if (ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_DEFAULT_CURSOR_STYLE, &hollowDefault) ==
            GHOSTTY_SUCCESS) {
            m_impl->usesHollowDefaultSentinel = true;
            // Apply DECSCUSR 0 once so the initial cursor style adopts the sentinel.
            static constexpr uint8_t kResetCursor[] = "\x1b[0 q";
            ghostty_terminal_vt_write(m_impl->term, kResetCursor, sizeof(kResetCursor) - 1);
        } else {
            const GhosttyCursorStyle barDefault = GHOSTTY_CURSOR_STYLE_BAR;
            ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_DEFAULT_CURSOR_STYLE, &barDefault);
        }
        const bool defaultBlink = true;
        ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_DEFAULT_CURSOR_BLINK, &defaultBlink);

        static constexpr char kTermInfo[] = "xterm-256color";
        const GhosttyString tn{reinterpret_cast<const uint8_t *>(kTermInfo), sizeof(kTermInfo) - 1};
        ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_TERMINFO_NAME, &tn);

#ifdef Q_OS_WIN
        // ConPTY maintains its own active screen without scrollback; keep resize top aligned with ConPTY.
        const bool pullScrollback = false;
        ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_RESIZE_PULL_SCROLLBACK, &pullScrollback);
#endif
    }

    m_cachedSnapshot.cols = m_cols;
    m_cachedSnapshot.rows = m_rows;
    m_cachedSnapshot.title = m_title;
    m_cachedSnapshot.visibleLines.assign(
        static_cast<size_t>(m_rows),
        TermLine{std::vector<TermCell>(static_cast<size_t>(m_cols), TermCell::blank()), false});
    m_dirtyRows.assign(static_cast<size_t>(m_rows), 1u);
    m_allDirty = true;
}

TerminalBuffer::~TerminalBuffer() = default;

void TerminalBuffer::markAllDirtyLocked() const
{
    m_allDirty = true;
    m_dirtyRows.assign(static_cast<size_t>(m_rows), 1u);
}

void TerminalBuffer::clearDirtyLocked() const
{
    m_allDirty = false;
    if (m_dirtyRows.size() != static_cast<size_t>(m_rows)) {
        m_dirtyRows.assign(static_cast<size_t>(m_rows), 0u);
    } else {
        std::fill(m_dirtyRows.begin(), m_dirtyRows.end(), uint8_t{0});
    }
}

void TerminalBuffer::markRowDirtyLocked(int rowIndex) const
{
    if (rowIndex < 0 || rowIndex >= m_rows) return;
    if (m_dirtyRows.size() != static_cast<size_t>(m_rows)) {
        m_dirtyRows.assign(static_cast<size_t>(m_rows), m_allDirty ? uint8_t{1} : uint8_t{0});
    }
    m_dirtyRows[static_cast<size_t>(rowIndex)] = 1u;
}

void TerminalBuffer::setDefaultColors(uint32_t fgRgb, uint32_t bgRgb)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_impl->defaultFg = rgbFrom24(fgRgb);
    m_impl->defaultBg = rgbFrom24(bgRgb);
    if (m_impl->term) {
        ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_COLOR_FOREGROUND, &m_impl->defaultFg);
        ghostty_terminal_set(m_impl->term, GHOSTTY_TERMINAL_OPT_COLOR_BACKGROUND, &m_impl->defaultBg);
    }
    m_cacheDirty = true;
    markAllDirtyLocked();
}

void TerminalBuffer::feed(const char *data, size_t len)
{
    if (!data || len == 0) return;

    std::vector<std::string> pendingReplies;
    ReplyCallback cb;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_impl->term) {
            m_pendingReplies = &pendingReplies;
            ghostty_terminal_vt_write(m_impl->term, reinterpret_cast<const uint8_t *>(data), len);
            m_pendingReplies = nullptr;
        }
        cb = m_replyCb;
        m_cacheDirty = true;
    }
    if (cb) {
        for (const auto &r : pendingReplies) {
            cb(r);
        }
    }
}

void TerminalBuffer::setCellPixelSize(int cellPxW, int cellPxH)
{
    cellPxW = std::clamp(cellPxW, 1, 512);
    cellPxH = std::clamp(cellPxH, 1, 512);
    std::vector<std::string> pendingReplies;
    ReplyCallback cb;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_cellPxW == cellPxW && m_cellPxH == cellPxH) return;
        m_cellPxW = cellPxW;
        m_cellPxH = cellPxH;
        if (m_impl->term) {
            m_pendingReplies = &pendingReplies;
            ghostty_terminal_resize(m_impl->term,
                                    static_cast<uint16_t>(m_cols),
                                    static_cast<uint16_t>(m_rows),
                                    static_cast<uint32_t>(m_cellPxW),
                                    static_cast<uint32_t>(m_cellPxH));
            m_pendingReplies = nullptr;
        }
        cb = m_replyCb;
    }
    if (cb) {
        for (const auto &r : pendingReplies) {
            cb(r);
        }
    }
}

void TerminalBuffer::resize(int cols, int rows)
{
    cols = std::clamp(cols, 2, 1000);
    rows = std::clamp(rows, 1, 500);

    std::vector<std::string> pendingReplies;
    ReplyCallback cb;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (cols == m_cols && rows == m_rows) return;
        m_cols = cols;
        m_rows = rows;
        if (m_impl->term) {
            m_pendingReplies = &pendingReplies;
            ghostty_terminal_resize(m_impl->term,
                                    static_cast<uint16_t>(cols),
                                    static_cast<uint16_t>(rows),
                                    static_cast<uint32_t>(m_cellPxW),
                                    static_cast<uint32_t>(m_cellPxH));
            m_pendingReplies = nullptr;
        }
        m_hasFrozenSnapshot = false;
        m_frozenPendingConsume = false;
        m_syncOutput = false;
        m_cacheDirty = true;
        markAllDirtyLocked();
        cb = m_replyCb;
    }
    if (cb) {
        for (const auto &r : pendingReplies) {
            cb(r);
        }
    }
}

void TerminalBuffer::clearScreenAndScrollback()
{
    std::vector<std::string> pendingReplies;
    ReplyCallback cb;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_impl->term) {
            static constexpr uint8_t kClearSeq[] = "\x1b[2J\x1b[3J\x1b[H";
            m_pendingReplies = &pendingReplies;
            ghostty_terminal_vt_write(m_impl->term, kClearSeq, sizeof(kClearSeq) - 1);
            m_pendingReplies = nullptr;
            GhosttyTerminalScrollViewport bottom{};
            bottom.tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_BOTTOM;
            ghostty_terminal_scroll_viewport(m_impl->term, bottom);
        }
        m_hasFrozenSnapshot = false;
        m_frozenPendingConsume = false;
        m_cacheDirty = true;
        markAllDirtyLocked();
        cb = m_replyCb;
    }
    if (cb) {
        for (const auto &r : pendingReplies) {
            cb(r);
        }
    }
}

void TerminalBuffer::populateRowLocked(int rowIndex) const
{
    if (rowIndex < 0 || rowIndex >= static_cast<int>(m_cachedSnapshot.visibleLines.size())) {
        return;
    }

    TermLine &dstLine = m_cachedSnapshot.visibleLines[static_cast<size_t>(rowIndex)];
    if (static_cast<int>(dstLine.cells.size()) != m_cols) {
        dstLine.cells.resize(static_cast<size_t>(m_cols));
    }
    std::fill(dstLine.cells.begin(), dstLine.cells.end(), TermCell::blank());
    dstLine.wrapped = false;

    GhosttyRow rawRow = 0;
    if (ghostty_render_state_row_get(m_impl->rowIter, GHOSTTY_RENDER_STATE_ROW_DATA_RAW, &rawRow) == GHOSTTY_SUCCESS) {
        bool wrapped = false;
        if (ghostty_row_get(rawRow, GHOSTTY_ROW_DATA_WRAP, &wrapped) == GHOSTTY_SUCCESS) {
            dstLine.wrapped = wrapped;
        }
    }

    if (ghostty_render_state_row_get(m_impl->rowIter, GHOSTTY_RENDER_STATE_ROW_DATA_CELLS, &m_impl->rowCells) !=
        GHOSTTY_SUCCESS) {
        return;
    }

    int col = 0;
    while (ghostty_render_state_row_cells_next(m_impl->rowCells) && col < m_cols) {
        TermCell &cell = dstLine.cells[static_cast<size_t>(col)];

        GhosttyCell rawCell = 0;
        GhosttyCellWide wide = GHOSTTY_CELL_WIDE_NARROW;
        if (ghostty_render_state_row_cells_get(m_impl->rowCells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_RAW, &rawCell) ==
            GHOSTTY_SUCCESS) {
            ghostty_cell_get(rawCell, GHOSTTY_CELL_DATA_WIDE, &wide);
        }

        uint16_t attrs = TermCell::AttrDefaultFg | TermCell::AttrDefaultBg;

        GhosttyColorRgb fgRgb{};
        if (ghostty_render_state_row_cells_get(m_impl->rowCells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_FG_COLOR,
                                               &fgRgb) == GHOSTTY_SUCCESS) {
            cell.fg = argbFromRgb(fgRgb);
            attrs &= ~TermCell::AttrDefaultFg;
        } else {
            cell.fg = 0;
        }

        GhosttyColorRgb bgRgb{};
        if (ghostty_render_state_row_cells_get(m_impl->rowCells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_BG_COLOR,
                                               &bgRgb) == GHOSTTY_SUCCESS) {
            cell.bg = argbFromRgb(bgRgb);
            attrs &= ~TermCell::AttrDefaultBg;
        } else {
            cell.bg = 0;
        }

        bool hasStyling = false;
        ghostty_render_state_row_cells_get(m_impl->rowCells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_HAS_STYLING,
                                           &hasStyling);
        if (hasStyling) {
            GhosttyStyle style{};
            if (ghostty_render_state_row_cells_get(m_impl->rowCells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_STYLE,
                                                   &style) == GHOSTTY_SUCCESS) {
                if (style.flags & GHOSTTY_STYLE_FLAG_BOLD) attrs |= TermCell::AttrBold;
                if (style.flags & GHOSTTY_STYLE_FLAG_FAINT) attrs |= TermCell::AttrDim;
                if (style.flags & GHOSTTY_STYLE_FLAG_ITALIC) attrs |= TermCell::AttrItalic;
                if (GHOSTTY_STYLE_UNDERLINE(style) != 0) attrs |= TermCell::AttrUnderline;
                if (style.flags & GHOSTTY_STYLE_FLAG_INVERSE) attrs |= TermCell::AttrInverse;
                if (style.flags & GHOSTTY_STYLE_FLAG_INVISIBLE) attrs |= TermCell::AttrHidden;
                if (style.flags & GHOSTTY_STYLE_FLAG_STRIKETHROUGH) attrs |= TermCell::AttrStrikethrough;
            }
        }
        cell.attrs = attrs;

        if (wide == GHOSTTY_CELL_WIDE_SPACER_TAIL) {
            cell.codepoint = U' ';
            cell.width = 0;
            cell.grapheme.clear();
        } else {
            cell.width = (wide == GHOSTTY_CELL_WIDE_WIDE) ? 2 : 1;
            uint32_t gLen = 0;
            ghostty_render_state_row_cells_get(m_impl->rowCells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_LEN,
                                               &gLen);
            if (gLen == 0) {
                cell.codepoint = U' ';
                cell.grapheme.clear();
            } else if (gLen == 1) {
                uint32_t cp = 0;
                ghostty_cell_get(rawCell, GHOSTTY_CELL_DATA_CODEPOINT, &cp);
                cell.codepoint = (cp == 0) ? U' ' : static_cast<char32_t>(cp);
                cell.grapheme.clear();
            } else {
                uint32_t stackBuf[16];
                std::vector<uint32_t> heapBuf;
                uint32_t *ptr = stackBuf;
                size_t cap = std::size(stackBuf);
                if (gLen > cap) {
                    heapBuf.resize(gLen);
                    ptr = heapBuf.data();
                    cap = heapBuf.size();
                }
                GhosttyCodepointBuffer cpBuf{ptr, cap, 0};
                ghostty_render_state_row_cells_get(
                    m_impl->rowCells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_BUF, &cpBuf);
                const size_t actualLen = std::min(cpBuf.len, cap);
                if (actualLen > 0) {
                    cell.codepoint = static_cast<char32_t>(ptr[0]);
                    cell.grapheme = QString::fromUcs4(
                        reinterpret_cast<const char32_t *>(ptr),
                        static_cast<qsizetype>(actualLen));
                } else {
                    cell.codepoint = U' ';
                    cell.grapheme.clear();
                }
            }
        }
        ++col;
    }
}

void TerminalBuffer::updateMetadataLocked(TermRenderSnapshot &snap) const
{
    snap.cols = m_cols;
    snap.rows = m_rows;
    snap.title = m_title;

    GhosttyTerminalScreen scr = GHOSTTY_TERMINAL_SCREEN_PRIMARY;
    if (ghostty_terminal_get(m_impl->term, GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN, &scr) == GHOSTTY_SUCCESS) {
        snap.altScreen = (scr == GHOSTTY_TERMINAL_SCREEN_ALTERNATE);
    } else {
        snap.altScreen = false;
    }

    GhosttyTerminalScrollbar sb{};
    if (!snap.altScreen &&
        ghostty_terminal_get(m_impl->term, GHOSTTY_TERMINAL_DATA_SCROLLBAR, &sb) == GHOSTTY_SUCCESS &&
        sb.total > sb.len) {
        const uint64_t maxOff = sb.total - sb.len;
        snap.maxScrollOffset = static_cast<int>(std::min<uint64_t>(maxOff, 1000000));
        const uint64_t distFromBottom = (sb.offset <= maxOff) ? (maxOff - sb.offset) : 0;
        snap.scrollOffset = static_cast<int>(std::min<uint64_t>(distFromBottom, maxOff));
    } else {
        snap.maxScrollOffset = 0;
        snap.scrollOffset = 0;
    }

    GhosttyRenderStateCursor cursor = GHOSTTY_INIT_SIZED(GhosttyRenderStateCursor);
    if (ghostty_render_state_get(m_impl->renderState, GHOSTTY_RENDER_STATE_DATA_CURSOR, &cursor) == GHOSTTY_SUCCESS) {
        snap.cursorVisible = cursor.visible && cursor.viewport_has_value;
        if (cursor.viewport_has_value) {
            snap.cursorCol = std::clamp<int>(cursor.viewport_x, 0, std::max(0, m_cols - 1));
            snap.cursorRow = std::clamp<int>(cursor.viewport_y, 0, std::max(0, m_rows - 1));
        }
        snap.cursorBlink = cursor.blinking;
        switch (cursor.visual_style) {
        case GHOSTTY_CURSOR_STYLE_BLOCK:
            snap.cursorStyle = TermCursorStyle::Block;
            break;
        case GHOSTTY_CURSOR_STYLE_UNDERLINE:
            snap.cursorStyle = TermCursorStyle::Underline;
            break;
        case GHOSTTY_CURSOR_STYLE_BAR:
            snap.cursorStyle = TermCursorStyle::Bar;
            break;
        case GHOSTTY_CURSOR_STYLE_BLOCK_HOLLOW:
            snap.cursorStyle = m_impl->usesHollowDefaultSentinel ? TermCursorStyle::Default : TermCursorStyle::Block;
            break;
        default:
            snap.cursorStyle = TermCursorStyle::Default;
            break;
        }
    } else {
        snap.cursorVisible = false;
        snap.cursorStyle = TermCursorStyle::Default;
        snap.cursorBlink = true;
    }
}

void TerminalBuffer::syncCacheLocked() const
{
    if (!m_impl->term || !m_impl->renderState || !m_impl->rowIter || !m_impl->rowCells) {
        return;
    }

    if (ghostty_render_state_update(m_impl->renderState, m_impl->term) != GHOSTTY_SUCCESS) {
        return;
    }

    GhosttyRenderStateDirty dirty = GHOSTTY_RENDER_STATE_DIRTY_FULL;
    ghostty_render_state_get(m_impl->renderState, GHOSTTY_RENDER_STATE_DATA_DIRTY, &dirty);

    const bool dimsChanged =
        (m_cachedSnapshot.cols != m_cols) ||
        (m_cachedSnapshot.rows != m_rows) ||
        (static_cast<int>(m_cachedSnapshot.visibleLines.size()) != m_rows);

    const int prevCursorRow = m_cachedSnapshot.cursorRow;
    const int prevCursorCol = m_cachedSnapshot.cursorCol;
    const bool prevCursorVisible = m_cachedSnapshot.cursorVisible;

    if (dimsChanged) {
        m_cachedSnapshot.visibleLines.assign(
            static_cast<size_t>(m_rows),
            TermLine{std::vector<TermCell>(static_cast<size_t>(m_cols), TermCell::blank()), false});
        markAllDirtyLocked();
        dirty = GHOSTTY_RENDER_STATE_DIRTY_FULL;
    }

    if (m_dirtyRows.size() != static_cast<size_t>(m_rows)) {
        m_dirtyRows.assign(static_cast<size_t>(m_rows), m_allDirty ? uint8_t{1} : uint8_t{0});
    }

    if (dirty == GHOSTTY_RENDER_STATE_DIRTY_FULL) {
        markAllDirtyLocked();
        if (ghostty_render_state_get(m_impl->renderState, GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR, &m_impl->rowIter) ==
            GHOSTTY_SUCCESS) {
            int rowY = 0;
            while (ghostty_render_state_row_iterator_next(m_impl->rowIter) && rowY < m_rows) {
                populateRowLocked(rowY);
                ++rowY;
            }
        }
    } else if (dirty == GHOSTTY_RENDER_STATE_DIRTY_PARTIAL) {
        if (ghostty_render_state_get(m_impl->renderState, GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR, &m_impl->rowIter) ==
            GHOSTTY_SUCCESS) {
            uint16_t rowY = 0;
            while (ghostty_render_state_row_iterator_next_dirty(m_impl->rowIter, &rowY)) {
                if (rowY < static_cast<uint16_t>(m_rows)) {
                    populateRowLocked(static_cast<int>(rowY));
                    markRowDirtyLocked(static_cast<int>(rowY));
                }
            }
        }
    }

    updateMetadataLocked(m_cachedSnapshot);
    if (prevCursorRow != m_cachedSnapshot.cursorRow ||
        prevCursorCol != m_cachedSnapshot.cursorCol ||
        prevCursorVisible != m_cachedSnapshot.cursorVisible) {
        markRowDirtyLocked(prevCursorRow);
        markRowDirtyLocked(m_cachedSnapshot.cursorRow);
    }
    ghostty_render_state_clean(m_impl->renderState);
    m_cacheDirty = false;
}

void TerminalBuffer::copyRenderSnapshot(TermRenderSnapshot &out)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_syncOutput && m_hasFrozenSnapshot) {
        out = m_frozenSnapshot;
        out.title = m_title;
        out.allDirty = true;
        out.dirtyRows.assign(static_cast<size_t>(std::max(0, out.rows)), 1u);
        return;
    }

    if (m_cacheDirty) {
        syncCacheLocked();
    } else {
        updateMetadataLocked(m_cachedSnapshot);
    }
    out = m_cachedSnapshot;
    out.allDirty = true;
    out.dirtyRows.assign(static_cast<size_t>(std::max(0, out.rows)), 1u);
}

void TerminalBuffer::consumeRenderSnapshot(TermRenderSnapshot &out)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_syncOutput && m_hasFrozenSnapshot) {
        if (m_frozenPendingConsume || out.cols != m_frozenSnapshot.cols || out.rows != m_frozenSnapshot.rows ||
            out.visibleLines.size() != m_frozenSnapshot.visibleLines.size()) {
            out = m_frozenSnapshot;
            out.allDirty = true;
            out.dirtyRows.assign(static_cast<size_t>(std::max(0, out.rows)), 1u);
            m_frozenPendingConsume = false;
        } else {
            out.allDirty = false;
            out.dirtyRows.assign(static_cast<size_t>(std::max(0, out.rows)), 0u);
        }
        out.title = m_title;
        return;
    }

    if (m_cacheDirty) {
        syncCacheLocked();
    } else {
        updateMetadataLocked(m_cachedSnapshot);
    }

    const bool fullCopy = m_allDirty
        || out.cols != m_cachedSnapshot.cols
        || out.rows != m_cachedSnapshot.rows
        || out.visibleLines.size() != m_cachedSnapshot.visibleLines.size();

    out.cols = m_cachedSnapshot.cols;
    out.rows = m_cachedSnapshot.rows;
    out.cursorCol = m_cachedSnapshot.cursorCol;
    out.cursorRow = m_cachedSnapshot.cursorRow;
    out.cursorVisible = m_cachedSnapshot.cursorVisible;
    out.altScreen = m_cachedSnapshot.altScreen;
    out.scrollOffset = m_cachedSnapshot.scrollOffset;
    out.maxScrollOffset = m_cachedSnapshot.maxScrollOffset;
    out.title = m_cachedSnapshot.title;
    out.cursorStyle = m_cachedSnapshot.cursorStyle;
    out.cursorBlink = m_cachedSnapshot.cursorBlink;

    if (fullCopy) {
        out.visibleLines = m_cachedSnapshot.visibleLines;
        out.allDirty = true;
        out.dirtyRows.assign(static_cast<size_t>(std::max(0, out.rows)), 1u);
    } else {
        out.allDirty = false;
        out.dirtyRows = m_dirtyRows;
        const size_t rowCount = std::min(out.visibleLines.size(), m_cachedSnapshot.visibleLines.size());
        for (size_t r = 0; r < rowCount; ++r) {
            if (r < m_dirtyRows.size() && m_dirtyRows[r] != 0) {
                out.visibleLines[r] = m_cachedSnapshot.visibleLines[r];
            }
        }
    }

    clearDirtyLocked();
}

QString TerminalBuffer::cachedTitle() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_title;
}

void TerminalBuffer::cursorPosition(int &outCol, int &outRow) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_cacheDirty) {
        syncCacheLocked();
    } else {
        updateMetadataLocked(m_cachedSnapshot);
    }
    outCol = m_cachedSnapshot.cursorCol;
    outRow = m_cachedSnapshot.cursorRow;
}

std::vector<uint8_t> TerminalBuffer::dirtyRows() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_cacheDirty) {
        syncCacheLocked();
    }
    return m_dirtyRows;
}

bool TerminalBuffer::allDirty() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_cacheDirty) {
        syncCacheLocked();
    }
    return m_allDirty;
}

bool TerminalBuffer::hasDirtyRows() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_cacheDirty) {
        syncCacheLocked();
    }
    if (m_allDirty) return true;
    for (uint8_t flag : m_dirtyRows) {
        if (flag != 0) return true;
    }
    return false;
}

void TerminalBuffer::clearDirty()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    clearDirtyLocked();
}

void TerminalBuffer::scrollLines(int delta)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_impl->term || delta == 0) return;

    GhosttyTerminalScreen scr = GHOSTTY_TERMINAL_SCREEN_PRIMARY;
    if (ghostty_terminal_get(m_impl->term, GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN, &scr) == GHOSTTY_SUCCESS &&
        scr == GHOSTTY_TERMINAL_SCREEN_ALTERNATE) {
        return;
    }

    // Castor uses positive delta to scroll up into history; libghostty-vt uses negative delta for up.
    GhosttyTerminalScrollViewport behavior{};
    behavior.tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_DELTA;
    behavior.value.delta = -static_cast<intptr_t>(delta);
    ghostty_terminal_scroll_viewport(m_impl->term, behavior);
    m_cacheDirty = true;
    markAllDirtyLocked();
}

void TerminalBuffer::resetScrollOffset()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_impl->term) return;

    GhosttyTerminalScrollViewport behavior{};
    behavior.tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_BOTTOM;
    ghostty_terminal_scroll_viewport(m_impl->term, behavior);
    m_cacheDirty = true;
    markAllDirtyLocked();
}

int TerminalBuffer::scrollOffset() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_impl->term) return 0;

    GhosttyTerminalScreen scr = GHOSTTY_TERMINAL_SCREEN_PRIMARY;
    if (ghostty_terminal_get(m_impl->term, GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN, &scr) == GHOSTTY_SUCCESS &&
        scr == GHOSTTY_TERMINAL_SCREEN_ALTERNATE) {
        return 0;
    }

    GhosttyTerminalScrollbar sb{};
    if (ghostty_terminal_get(m_impl->term, GHOSTTY_TERMINAL_DATA_SCROLLBAR, &sb) == GHOSTTY_SUCCESS &&
        sb.total > sb.len) {
        const uint64_t maxOff = sb.total - sb.len;
        const uint64_t dist = (sb.offset <= maxOff) ? (maxOff - sb.offset) : 0;
        return static_cast<int>(std::min<uint64_t>(dist, maxOff));
    }
    return 0;
}

bool TerminalBuffer::appCursorKeys() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return queryMode(m_impl->term, GHOSTTY_MODE_CURSOR_KEYS);
}

bool TerminalBuffer::bracketedPaste() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return queryMode(m_impl->term, GHOSTTY_MODE_BRACKETED_PASTE);
}

bool TerminalBuffer::altScreenActive() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_impl->term) return false;
    GhosttyTerminalScreen scr = GHOSTTY_TERMINAL_SCREEN_PRIMARY;
    if (ghostty_terminal_get(m_impl->term, GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN, &scr) == GHOSTTY_SUCCESS) {
        return scr == GHOSTTY_TERMINAL_SCREEN_ALTERNATE;
    }
    return false;
}

bool TerminalBuffer::mouseTrackingEnabled() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_impl->term) return false;
    bool tracked = false;
    if (ghostty_terminal_get(m_impl->term, GHOSTTY_TERMINAL_DATA_MOUSE_TRACKING, &tracked) == GHOSTTY_SUCCESS) {
        return tracked;
    }
    return false;
}

bool TerminalBuffer::mouseMotionTracking() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return queryMode(m_impl->term, GHOSTTY_MODE_MOUSE_EVENT_BUTTON) ||
           queryMode(m_impl->term, GHOSTTY_MODE_MOUSE_EVENT_ANY);
}

bool TerminalBuffer::mouseSgrMode() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return queryMode(m_impl->term, GHOSTTY_MODE_MOUSE_FORMAT_SGR);
}

QString TerminalBuffer::extractText(int startCol, int startRow, int endCol, int endRow) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_cacheDirty) {
        syncCacheLocked();
    }

    if (startRow > endRow || (startRow == endRow && startCol > endCol)) {
        std::swap(startRow, endRow);
        std::swap(startCol, endCol);
    }

    const auto &lines = m_cachedSnapshot.visibleLines;
    const int rowCount = static_cast<int>(lines.size());
    QString out;
    for (int r = std::max(0, startRow); r <= std::min(rowCount - 1, endRow); ++r) {
        const TermLine &line = lines[static_cast<size_t>(r)];
        if (line.cells.empty()) continue;
        const int c0 = (r == startRow) ? std::max(0, startCol) : 0;
        const int c1 = (r == endRow) ? std::min(static_cast<int>(line.cells.size()) - 1, endCol)
                                     : static_cast<int>(line.cells.size()) - 1;
        QString rowStr;
        for (int c = c0; c <= c1; ++c) {
            const TermCell &cell = line.cells[static_cast<size_t>(c)];
            if (cell.width == 0) continue;
            if (!cell.grapheme.isEmpty()) {
                rowStr.append(cell.grapheme);
            } else {
                rowStr.append(QString::fromUcs4(&cell.codepoint, 1));
            }
        }
        while (rowStr.endsWith(QLatin1Char(' '))) rowStr.chop(1);
        out.append(rowStr);
        if (r < endRow && !line.wrapped) out.append(QLatin1Char('\n'));
    }
    return out;
}

void TerminalBuffer::wordBoundsAt(int col, int row, int &outStartCol, int &outEndCol) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_cacheDirty) {
        syncCacheLocked();
    }

    outStartCol = col;
    outEndCol = col;
    const auto &lines = m_cachedSnapshot.visibleLines;
    if (row < 0 || row >= static_cast<int>(lines.size())) return;

    const auto &cells = lines[static_cast<size_t>(row)].cells;
    const int lineCols = std::min(m_cols, static_cast<int>(cells.size()));
    if (col < 0 || col >= lineCols) return;

    if (cells[static_cast<size_t>(col)].width == 0 && col > 0) {
        --col;
        outStartCol = col;
        outEndCol = col;
    }

    auto isWordChar = [](char32_t cp) {
        return cp > 0x20 && cp != U'(' && cp != U')' && cp != U'[' && cp != U']' &&
               cp != U'{' && cp != U'}' && cp != U'"' && cp != U'\'' && cp != U',';
    };
    if (!isWordChar(cells[static_cast<size_t>(col)].codepoint)) return;

    while (outEndCol + 1 < lineCols && cells[static_cast<size_t>(outEndCol + 1)].width == 0) {
        ++outEndCol;
    }

    while (outStartCol > 0) {
        int prev = outStartCol - 1;
        if (cells[static_cast<size_t>(prev)].width == 0) {
            if (prev == 0) break;
            --prev;
        }
        if (!isWordChar(cells[static_cast<size_t>(prev)].codepoint)) break;
        outStartCol = prev;
    }

    while (outEndCol + 1 < lineCols) {
        const int next = outEndCol + 1;
        if (cells[static_cast<size_t>(next)].width == 0) {
            outEndCol = next;
            continue;
        }
        if (!isWordChar(cells[static_cast<size_t>(next)].codepoint)) break;
        outEndCol = next;
        while (outEndCol + 1 < lineCols && cells[static_cast<size_t>(outEndCol + 1)].width == 0) {
            ++outEndCol;
        }
    }
}
