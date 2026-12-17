#include "terminal_buffer.h"

#include <algorithm>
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

} // namespace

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
    // Zero-width combining marks and format controls
    if ((cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x1AB0 && cp <= 0x1AFF) ||
        (cp >= 0x1DC0 && cp <= 0x1DFF) || (cp >= 0x20D0 && cp <= 0x20FF) ||
        (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0xFE20 && cp <= 0xFE2F) ||
        cp == 0x200B || cp == 0x200C || cp == 0x200D || cp == 0xFEFF) {
        return 0;
    }
    // East Asian Wide, Fullwidth, and Emoji blocks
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
    : m_cols(std::max(2, cols))
    , m_rows(std::max(1, rows))
{
    resetScreen(m_main, m_cols, m_rows);
    resetScreen(m_alt, m_cols, m_rows);
}

TermCell TerminalBuffer::makeBlankCell() const
{
    return TermCell::blank(m_curFg, m_curBg, m_curAttrs & (TermCell::AttrDefaultFg | TermCell::AttrDefaultBg));
}

void TerminalBuffer::resetScreen(Screen &scr, int cols, int rows)
{
    scr.grid.assign(static_cast<size_t>(rows),
                    TermLine{std::vector<TermCell>(static_cast<size_t>(cols), TermCell::blank()), false});
    scr.scrollback.clear();
    scr.cursorCol = scr.cursorRow = 0;
    scr.scrollTop = 0;
    scr.scrollBottom = rows - 1;
    scr.wrapPending = false;
    scr.savedCol = scr.savedRow = 0;
    scr.savedFg = scr.savedBg = 0;
    scr.savedAttrs = TermCell::AttrDefaultFg | TermCell::AttrDefaultBg;
    scr.savedWrap = false;
}

void TerminalBuffer::resizeScreen(Screen &scr, int newCols, int newRows)
{
    for (auto &line : scr.grid) {
        if (static_cast<int>(line.cells.size()) < newCols) {
            line.cells.resize(static_cast<size_t>(newCols), TermCell::blank());
        } else if (static_cast<int>(line.cells.size()) > newCols) {
            line.cells.resize(static_cast<size_t>(newCols));
            if (newCols > 0 && line.cells.back().width == 2) {
                line.cells.back() = TermCell::blank();
            }
        }
    }

    const int oldRows = static_cast<int>(scr.grid.size());
    if (newRows < oldRows) {
        // Trim rows below the cursor first; push excess top rows into scrollback if needed.
        const int removeCount = oldRows - newRows;
        const int trimBottom = std::min(removeCount, (oldRows - 1) - scr.cursorRow);
        const int pushTop = removeCount - trimBottom;
        for (int i = 0; i < pushTop; ++i) {
            if (!m_altScreen) {
                scr.scrollback.push_back(std::move(scr.grid.front()));
                if (scr.scrollback.size() > kMaxScrollback) scr.scrollback.pop_front();
            }
            scr.grid.erase(scr.grid.begin());
        }
        if (trimBottom > 0) scr.grid.resize(static_cast<size_t>(newRows));
        scr.cursorRow = std::max(0, scr.cursorRow - pushTop);
    } else if (newRows > oldRows) {
        int addCount = newRows - oldRows;
        if (!m_altScreen) {
            while (addCount > 0 && !scr.scrollback.empty()) {
                TermLine pulled = std::move(scr.scrollback.back());
                scr.scrollback.pop_back();
                pulled.cells.resize(static_cast<size_t>(newCols), TermCell::blank());
                scr.grid.insert(scr.grid.begin(), std::move(pulled));
                scr.cursorRow++;
                addCount--;
            }
        }
        while (addCount-- > 0) {
            scr.grid.push_back(TermLine{std::vector<TermCell>(static_cast<size_t>(newCols), TermCell::blank()), false});
        }
    }

    scr.cursorCol = std::clamp(scr.cursorCol, 0, newCols - 1);
    scr.cursorRow = std::clamp(scr.cursorRow, 0, newRows - 1);
    scr.scrollTop = 0;
    scr.scrollBottom = newRows - 1;
    scr.wrapPending = false;
}

void TerminalBuffer::resize(int cols, int rows)
{
    cols = std::max(2, cols);
    rows = std::max(1, rows);
    std::lock_guard<std::mutex> lock(m_mutex);
    if (cols == m_cols && rows == m_rows) return;
    m_cols = cols;
    m_rows = rows;
    resizeScreen(m_main, cols, rows);
    resizeScreen(m_alt, cols, rows);
    m_scrollOffset = std::min(m_scrollOffset, static_cast<int>(m_main.scrollback.size()));
    m_hasFrozenSnapshot = false;
    ++m_dirtyGeneration;
}

void TerminalBuffer::clearScreenAndScrollback()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    Screen &scr = activeScreen();
    for (auto &line : scr.grid) {
        clearCells(line, 0, m_cols);
        line.wrapped = false;
    }
    scr.scrollback.clear();
    scr.cursorCol = 0;
    scr.cursorRow = 0;
    scr.wrapPending = false;
    m_scrollOffset = 0;
    ++m_dirtyGeneration;
}

void TerminalBuffer::feed(const char *data, size_t len)
{
    std::vector<std::string> pendingReplies;
    ReplyCallback cb;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pendingReplies = &pendingReplies;
        m_parser.feed(data, len, *this);
        m_pendingReplies = nullptr;
        cb = m_replyCb;
        ++m_dirtyGeneration;
    }
    if (cb) {
        for (const auto &r : pendingReplies) {
            cb(r);
        }
    }
}

void TerminalBuffer::sendReply(const std::string &reply)
{
    if (reply.empty()) return;
    if (m_pendingReplies) {
        m_pendingReplies->push_back(reply);
    } else if (m_replyCb) {
        m_replyCb(reply);
    }
}

void TerminalBuffer::putChar(char32_t cp)
{
    const int w = charWidth(cp);
    if (w == 0) return;

    Screen &scr = activeScreen();
    if (scr.wrapPending) {
        if (m_autoWrap) {
            scr.grid[static_cast<size_t>(scr.cursorRow)].wrapped = true;
            scr.cursorCol = 0;
            lineFeed();
        }
        scr.wrapPending = false;
    }

    // Wrap before writing a wide glyph that cannot fit in the rightmost column.
    if (w == 2 && scr.cursorCol == m_cols - 1) {
        if (!m_autoWrap) return;
        scr.grid[static_cast<size_t>(scr.cursorRow)].cells[static_cast<size_t>(scr.cursorCol)] = makeBlankCell();
        scr.grid[static_cast<size_t>(scr.cursorRow)].wrapped = true;
        scr.cursorCol = 0;
        lineFeed();
    }

    auto &rowCells = scr.grid[static_cast<size_t>(scr.cursorRow)].cells;
    // Clear the orphaned half when overwriting part of an existing wide cell.
    if (rowCells[static_cast<size_t>(scr.cursorCol)].width == 0 && scr.cursorCol > 0) {
        rowCells[static_cast<size_t>(scr.cursorCol - 1)] = makeBlankCell();
    }
    if (rowCells[static_cast<size_t>(scr.cursorCol)].width == 2 && scr.cursorCol + 1 < m_cols) {
        rowCells[static_cast<size_t>(scr.cursorCol + 1)] = makeBlankCell();
    }

    TermCell cell;
    cell.codepoint = cp;
    cell.fg = m_curFg;
    cell.bg = m_curBg;
    cell.attrs = m_curAttrs;
    cell.width = static_cast<uint8_t>(w);
    rowCells[static_cast<size_t>(scr.cursorCol)] = cell;

    if (w == 2 && scr.cursorCol + 1 < m_cols) {
        if (rowCells[static_cast<size_t>(scr.cursorCol + 1)].width == 2 && scr.cursorCol + 2 < m_cols) {
            rowCells[static_cast<size_t>(scr.cursorCol + 2)] = makeBlankCell();
        }
        TermCell cont = cell;
        cont.codepoint = U' ';
        cont.width = 0;
        rowCells[static_cast<size_t>(scr.cursorCol + 1)] = cont;
    }

    m_lastPrinted = cp;
    if (scr.cursorCol + w >= m_cols) {
        scr.cursorCol = m_cols - 1;
        scr.wrapPending = true;
    } else {
        scr.cursorCol += w;
    }
}

void TerminalBuffer::lineFeed()
{
    Screen &scr = activeScreen();
    scr.wrapPending = false;
    if (scr.cursorRow == scr.scrollBottom) {
        const bool pushHist = !m_altScreen && scr.scrollTop == 0 && scr.scrollBottom == m_rows - 1;
        scrollUpRegion(scr.scrollTop, scr.scrollBottom, 1, pushHist);
    } else if (scr.cursorRow < m_rows - 1) {
        scr.cursorRow++;
    }
}

void TerminalBuffer::reverseIndex()
{
    Screen &scr = activeScreen();
    scr.wrapPending = false;
    if (scr.cursorRow == scr.scrollTop) {
        scrollDownRegion(scr.scrollTop, scr.scrollBottom, 1);
    } else if (scr.cursorRow > 0) {
        scr.cursorRow--;
    }
}

void TerminalBuffer::scrollUpRegion(int top, int bottom, int count, bool pushScrollback)
{
    Screen &scr = activeScreen();
    top = std::clamp(top, 0, m_rows - 1);
    bottom = std::clamp(bottom, top, m_rows - 1);
    count = std::clamp(count, 1, bottom - top + 1);

    for (int i = 0; i < count; ++i) {
        if (pushScrollback) {
            scr.scrollback.push_back(std::move(scr.grid[static_cast<size_t>(top)]));
            if (scr.scrollback.size() > kMaxScrollback) scr.scrollback.pop_front();
            if (m_scrollOffset > 0) {
                m_scrollOffset = std::min(m_scrollOffset + 1, static_cast<int>(scr.scrollback.size()));
            }
        }
        for (int r = top; r < bottom; ++r) {
            scr.grid[static_cast<size_t>(r)] = std::move(scr.grid[static_cast<size_t>(r + 1)]);
        }
        scr.grid[static_cast<size_t>(bottom)] = TermLine{
            std::vector<TermCell>(static_cast<size_t>(m_cols), makeBlankCell()), false};
    }
}

void TerminalBuffer::scrollDownRegion(int top, int bottom, int count)
{
    Screen &scr = activeScreen();
    top = std::clamp(top, 0, m_rows - 1);
    bottom = std::clamp(bottom, top, m_rows - 1);
    count = std::clamp(count, 1, bottom - top + 1);

    for (int i = 0; i < count; ++i) {
        for (int r = bottom; r > top; --r) {
            scr.grid[static_cast<size_t>(r)] = std::move(scr.grid[static_cast<size_t>(r - 1)]);
        }
        scr.grid[static_cast<size_t>(top)] = TermLine{
            std::vector<TermCell>(static_cast<size_t>(m_cols), makeBlankCell()), false};
    }
}

void TerminalBuffer::clearCells(TermLine &line, int fromCol, int toColExclusive)
{
    fromCol = std::clamp(fromCol, 0, m_cols);
    toColExclusive = std::clamp(toColExclusive, fromCol, m_cols);
    const TermCell blank = makeBlankCell();
    for (int c = fromCol; c < toColExclusive; ++c) {
        line.cells[static_cast<size_t>(c)] = blank;
    }
}

void TerminalBuffer::eraseDisplay(int mode)
{
    Screen &scr = activeScreen();
    if (mode == 0) {
        clearCells(scr.grid[static_cast<size_t>(scr.cursorRow)], scr.cursorCol, m_cols);
        for (int r = scr.cursorRow + 1; r < m_rows; ++r) {
            clearCells(scr.grid[static_cast<size_t>(r)], 0, m_cols);
            scr.grid[static_cast<size_t>(r)].wrapped = false;
        }
    } else if (mode == 1) {
        for (int r = 0; r < scr.cursorRow; ++r) {
            clearCells(scr.grid[static_cast<size_t>(r)], 0, m_cols);
            scr.grid[static_cast<size_t>(r)].wrapped = false;
        }
        clearCells(scr.grid[static_cast<size_t>(scr.cursorRow)], 0, scr.cursorCol + 1);
    } else if (mode == 2) {
        for (int r = 0; r < m_rows; ++r) {
            clearCells(scr.grid[static_cast<size_t>(r)], 0, m_cols);
            scr.grid[static_cast<size_t>(r)].wrapped = false;
        }
    } else if (mode == 3) {
        scr.scrollback.clear();
        m_scrollOffset = 0;
    }
}

void TerminalBuffer::eraseLine(int mode)
{
    Screen &scr = activeScreen();
    auto &line = scr.grid[static_cast<size_t>(scr.cursorRow)];
    if (mode == 0) clearCells(line, scr.cursorCol, m_cols);
    else if (mode == 1) clearCells(line, 0, scr.cursorCol + 1);
    else if (mode == 2) clearCells(line, 0, m_cols);
}

void TerminalBuffer::insertChars(int count)
{
    Screen &scr = activeScreen();
    auto &line = scr.grid[static_cast<size_t>(scr.cursorRow)];
    const int n = std::min(count, m_cols - scr.cursorCol);
    for (int c = m_cols - 1; c >= scr.cursorCol + n; --c) {
        line.cells[static_cast<size_t>(c)] = line.cells[static_cast<size_t>(c - n)];
    }
    clearCells(line, scr.cursorCol, scr.cursorCol + n);
}

void TerminalBuffer::deleteChars(int count)
{
    Screen &scr = activeScreen();
    auto &line = scr.grid[static_cast<size_t>(scr.cursorRow)];
    const int n = std::min(count, m_cols - scr.cursorCol);
    for (int c = scr.cursorCol; c < m_cols - n; ++c) {
        line.cells[static_cast<size_t>(c)] = line.cells[static_cast<size_t>(c + n)];
    }
    clearCells(line, m_cols - n, m_cols);
}

void TerminalBuffer::setScrollRegion(int top, int bottom)
{
    Screen &scr = activeScreen();
    top = std::clamp(top, 0, m_rows - 1);
    bottom = std::clamp(bottom, 0, m_rows - 1);
    if (top < bottom) {
        scr.scrollTop = top;
        scr.scrollBottom = bottom;
        scr.cursorCol = 0;
        scr.cursorRow = 0;
        scr.wrapPending = false;
    }
}

void TerminalBuffer::fullReset()
{
    m_altScreen = false;
    m_curFg = m_curBg = 0;
    m_curAttrs = TermCell::AttrDefaultFg | TermCell::AttrDefaultBg;
    m_autoWrap = m_cursorVisible = true;
    m_appCursorKeys = m_bracketedPaste = m_mouseTracking = m_mouseSgr = false;
    m_syncOutput = m_hasFrozenSnapshot = false;
    m_scrollOffset = 0;
    resetScreen(m_main, m_cols, m_rows);
    resetScreen(m_alt, m_cols, m_rows);
}

void TerminalBuffer::setPrivateMode(int mode, bool enable)
{
    switch (mode) {
    case 1: m_appCursorKeys = enable; break;
    case 7: m_autoWrap = enable; break;
    case 25: m_cursorVisible = enable; break;
    case 47:
    case 1047: switchAltScreen(enable, false, true); break;
    case 1049: switchAltScreen(enable, true, true); break;
    case 1000:
    case 1002:
    case 1003: m_mouseTracking = enable; break;
    case 1006: m_mouseSgr = enable; break;
    case 2004: m_bracketedPaste = enable; break;
    case 2026: // Synchronized Output (BSU / ESU)
        if (enable && !m_syncOutput) {
            const Screen &scr = activeScreen();
            m_frozenSnapshot.cols = m_cols;
            m_frozenSnapshot.rows = m_rows;
            m_frozenSnapshot.cursorCol = scr.cursorCol;
            m_frozenSnapshot.cursorRow = scr.cursorRow;
            m_frozenSnapshot.cursorVisible = m_cursorVisible;
            m_frozenSnapshot.altScreen = m_altScreen;
            m_frozenSnapshot.visibleLines = scr.grid;
            m_hasFrozenSnapshot = true;
        } else if (!enable) {
            m_hasFrozenSnapshot = false;
        }
        m_syncOutput = enable;
        break;
    default: break;
    }
}

void TerminalBuffer::saveCursor(Screen &scr)
{
    scr.savedCol = scr.cursorCol;
    scr.savedRow = scr.cursorRow;
    scr.savedFg = m_curFg;
    scr.savedBg = m_curBg;
    scr.savedAttrs = m_curAttrs;
    scr.savedWrap = scr.wrapPending;
}

void TerminalBuffer::restoreCursor(Screen &scr)
{
    scr.cursorCol = std::clamp(scr.savedCol, 0, m_cols - 1);
    scr.cursorRow = std::clamp(scr.savedRow, 0, m_rows - 1);
    m_curFg = scr.savedFg;
    m_curBg = scr.savedBg;
    m_curAttrs = scr.savedAttrs;
    scr.wrapPending = scr.savedWrap;
}

void TerminalBuffer::switchAltScreen(bool enable, bool saveRestoreCursor, bool clearAlt)
{
    if (enable && !m_altScreen) {
        if (saveRestoreCursor) saveCursor(m_main);
        m_altScreen = true;
        if (clearAlt) resetScreen(m_alt, m_cols, m_rows);
        m_scrollOffset = 0;
    } else if (!enable && m_altScreen) {
        m_altScreen = false;
        if (saveRestoreCursor) restoreCursor(m_main);
        m_scrollOffset = 0;
    }
}

const TermLine *TerminalBuffer::lineAtViewportRow(const Screen &scr, int row) const
{
    if (row < 0 || row >= m_rows) return nullptr;
    const int histSize = m_altScreen ? 0 : static_cast<int>(scr.scrollback.size());
    const int offset = m_altScreen ? 0 : std::clamp(m_scrollOffset, 0, histSize);
    const int virtualIdx = histSize - offset + row;
    if (!m_altScreen && virtualIdx >= 0 && virtualIdx < histSize) {
        return &scr.scrollback[static_cast<size_t>(virtualIdx)];
    }
    const int gridIdx = virtualIdx - histSize;
    if (gridIdx >= 0 && gridIdx < static_cast<int>(scr.grid.size())) {
        return &scr.grid[static_cast<size_t>(gridIdx)];
    }
    return nullptr;
}

void TerminalBuffer::copyRenderSnapshot(TermRenderSnapshot &out)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_syncOutput && m_hasFrozenSnapshot) {
        out = m_frozenSnapshot;
        out.title = m_title;
        return;
    }

    const Screen &scr = activeScreen();
    out.cols = m_cols;
    out.rows = m_rows;
    out.cursorCol = scr.cursorCol;
    out.cursorRow = scr.cursorRow;
    out.cursorVisible = m_cursorVisible && (m_scrollOffset == 0);
    out.altScreen = m_altScreen;
    out.title = m_title;

    if (m_altScreen || m_scrollOffset <= 0 || scr.scrollback.empty()) {
        out.scrollOffset = 0;
        out.maxScrollOffset = m_altScreen ? 0 : static_cast<int>(scr.scrollback.size());
        out.visibleLines = scr.grid;
        return;
    }

    const int histSize = static_cast<int>(scr.scrollback.size());
    const int offset = std::clamp(m_scrollOffset, 0, histSize);
    out.scrollOffset = offset;
    out.maxScrollOffset = histSize;
    out.visibleLines.clear();
    out.visibleLines.reserve(static_cast<size_t>(m_rows));

    for (int r = 0; r < m_rows; ++r) {
        if (const TermLine *srcLine = lineAtViewportRow(scr, r)) {
            TermLine line = *srcLine;
            if (static_cast<int>(line.cells.size()) != m_cols) {
                line.cells.resize(static_cast<size_t>(m_cols), TermCell::blank());
            }
            out.visibleLines.push_back(std::move(line));
        } else {
            out.visibleLines.push_back(
                TermLine{std::vector<TermCell>(static_cast<size_t>(m_cols), TermCell::blank()), false});
        }
    }
}

void TerminalBuffer::scrollLines(int delta)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_altScreen) return;
    m_scrollOffset = std::clamp(m_scrollOffset + delta, 0, static_cast<int>(m_main.scrollback.size()));
    ++m_dirtyGeneration;
}

void TerminalBuffer::resetScrollOffset()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_scrollOffset = 0;
    ++m_dirtyGeneration;
}

int TerminalBuffer::scrollOffset() const { std::lock_guard<std::mutex> lock(m_mutex); return m_scrollOffset; }
bool TerminalBuffer::appCursorKeys() const { std::lock_guard<std::mutex> lock(m_mutex); return m_appCursorKeys; }
bool TerminalBuffer::bracketedPaste() const { std::lock_guard<std::mutex> lock(m_mutex); return m_bracketedPaste; }
bool TerminalBuffer::altScreenActive() const { std::lock_guard<std::mutex> lock(m_mutex); return m_altScreen; }
bool TerminalBuffer::mouseTrackingEnabled() const { std::lock_guard<std::mutex> lock(m_mutex); return m_mouseTracking; }
bool TerminalBuffer::mouseSgrMode() const { std::lock_guard<std::mutex> lock(m_mutex); return m_mouseSgr; }

QString TerminalBuffer::extractText(int startCol, int startRow, int endCol, int endRow) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (startRow > endRow || (startRow == endRow && startCol > endCol)) {
        std::swap(startRow, endRow);
        std::swap(startCol, endCol);
    }

    const Screen &scr = activeScreen();

    QString out;
    for (int r = std::max(0, startRow); r <= std::min(m_rows - 1, endRow); ++r) {
        const TermLine *line = lineAtViewportRow(scr, r);
        if (!line) continue;
        const int c0 = (r == startRow) ? std::max(0, startCol) : 0;
        const int c1 = (r == endRow) ? std::min(static_cast<int>(line->cells.size()) - 1, endCol)
                                     : static_cast<int>(line->cells.size()) - 1;
        QString rowStr;
        for (int c = c0; c <= c1; ++c) {
            const TermCell &cell = line->cells[static_cast<size_t>(c)];
            if (cell.width == 0) continue;
            rowStr.append(QString::fromUcs4(&cell.codepoint, 1));
        }
        while (rowStr.endsWith(QLatin1Char(' '))) rowStr.chop(1);
        out.append(rowStr);
        if (r < endRow && !line->wrapped) out.append(QLatin1Char('\n'));
    }
    return out;
}

void TerminalBuffer::wordBoundsAt(int col, int row, int &outStartCol, int &outEndCol) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    outStartCol = col;
    outEndCol = col;
    const TermLine *line = lineAtViewportRow(activeScreen(), row);
    if (!line) return;

    const auto &cells = line->cells;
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
