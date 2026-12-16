#include "terminal_buffer.h"

#include <algorithm>
#include <cstdio>

namespace {

// Crisp modern dark terminal 16-color palette (tuned to match reference UI's vibrant emerald & sharp contrast)
constexpr uint32_t kAnsi16[16] = {
    0xFF1E222A, // 0 Black
    0xFFF87171, // 1 Red
    0xFF4ADE80, // 2 Green (vibrant emerald like reference terminal)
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
        int v = idx - 16;
        int r = v / 36;
        int g = (v / 6) % 6;
        int b = v % 6;
        auto map6 = [](int c) -> uint32_t { return c == 0 ? 0u : static_cast<uint32_t>(55 + c * 40); };
        return 0xFF000000u | (map6(r) << 16) | (map6(g) << 8) | map6(b);
    }
    if (idx < 256) {
        uint32_t gray = static_cast<uint32_t>(8 + (idx - 232) * 10);
        return 0xFF000000u | (gray << 16) | (gray << 8) | gray;
    }
    return kAnsi16[7];
}

int TerminalBuffer::charWidth(char32_t cp)
{
    if (cp == 0) return 0;
    if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) return 0;
    // Combining marks (common ranges)
    if ((cp >= 0x0300 && cp <= 0x036F) ||
        (cp >= 0x1AB0 && cp <= 0x1AFF) ||
        (cp >= 0x1DC0 && cp <= 0x1DFF) ||
        (cp >= 0x20D0 && cp <= 0x20FF) ||
        (cp >= 0xFE00 && cp <= 0xFE0F) ||
        (cp >= 0xFE20 && cp <= 0xFE2F) ||
        cp == 0x200B || cp == 0x200C || cp == 0x200D || cp == 0xFEFF) {
        return 0;
    }
    // East Asian Wide & Fullwidth & common Emoji ranges
    if ((cp >= 0x1100 && cp <= 0x115F) ||
        cp == 0x2329 || cp == 0x232A ||
        (cp >= 0x2E80 && cp <= 0x303E) ||
        (cp >= 0x3040 && cp <= 0xA4CF) ||
        (cp >= 0xAC00 && cp <= 0xD7A3) ||
        (cp >= 0xF900 && cp <= 0xFAFF) ||
        (cp >= 0xFE10 && cp <= 0xFE19) ||
        (cp >= 0xFE30 && cp <= 0xFE6F) ||
        (cp >= 0xFF00 && cp <= 0xFF60) ||
        (cp >= 0xFFE0 && cp <= 0xFFE6) ||
        (cp >= 0x1F300 && cp <= 0x1FAFF) ||
        (cp >= 0x20000 && cp <= 0x3FFFD)) {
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
    uint16_t flags = (m_curAttrs & (TermCell::AttrDefaultFg | TermCell::AttrDefaultBg));
    return TermCell::blank(m_curFg, m_curBg, flags);
}

void TerminalBuffer::resetScreen(Screen &scr, int cols, int rows)
{
    scr.grid.assign(static_cast<size_t>(rows), TermLine{std::vector<TermCell>(static_cast<size_t>(cols), TermCell::blank()), false});
    scr.scrollback.clear();
    scr.cursorCol = 0;
    scr.cursorRow = 0;
    scr.scrollTop = 0;
    scr.scrollBottom = rows - 1;
    scr.wrapPending = false;
    scr.savedCol = 0;
    scr.savedRow = 0;
    scr.savedFg = 0;
    scr.savedBg = 0;
    scr.savedAttrs = TermCell::AttrDefaultFg | TermCell::AttrDefaultBg;
    scr.savedWrap = false;
}

void TerminalBuffer::resizeScreen(Screen &scr, int newCols, int newRows)
{
    // Adjust line widths cleanly without destroying text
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

    int oldRows = static_cast<int>(scr.grid.size());
    if (newRows < oldRows) {
        // Push excess top lines into scrollback if cursor would be pushed off
        int removeCount = oldRows - newRows;
        int linesBelowCursor = (oldRows - 1) - scr.cursorRow;
        int trimBottom = std::min(removeCount, linesBelowCursor);
        int pushTop = removeCount - trimBottom;

        for (int i = 0; i < pushTop; ++i) {
            if (!m_altScreen) {
                scr.scrollback.push_back(std::move(scr.grid.front()));
                if (scr.scrollback.size() > kMaxScrollback) {
                    scr.scrollback.pop_front();
                }
            }
            scr.grid.erase(scr.grid.begin());
        }
        if (trimBottom > 0) {
            scr.grid.resize(static_cast<size_t>(newRows));
        }
        scr.cursorRow = std::max(0, scr.cursorRow - pushTop);
    } else if (newRows > oldRows) {
        int addCount = newRows - oldRows;
        // Pull lines back from scrollback if available in main screen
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
        while (addCount > 0) {
            scr.grid.push_back(TermLine{std::vector<TermCell>(static_cast<size_t>(newCols), TermCell::blank()), false});
            addCount--;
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
    if (cols == m_cols && rows == m_rows) {
        return;
    }
    m_cols = cols;
    m_rows = rows;
    resizeScreen(m_main, cols, rows);
    resizeScreen(m_alt, cols, rows);
    m_scrollOffset = std::min(m_scrollOffset, static_cast<int>(m_main.scrollback.size()));
    m_hasFrozenSnapshot = false;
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
}

void TerminalBuffer::feed(const char *data, size_t len)
{
    std::vector<std::string> pendingReplies;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto oldCb = m_replyCb;
        m_replyCb = [&pendingReplies](const std::string &r) { pendingReplies.push_back(r); };
        for (size_t i = 0; i < len; ++i) {
            processByte(static_cast<uint8_t>(data[i]));
        }
        m_replyCb = std::move(oldCb);
    }
    if (m_replyCb) {
        for (const auto &r : pendingReplies) {
            m_replyCb(r);
        }
    }
}

void TerminalBuffer::sendReply(const std::string &reply)
{
    if (m_replyCb && !reply.empty()) {
        m_replyCb(reply);
    }
}

void TerminalBuffer::processByte(uint8_t b)
{
    // Anywhere C0 interrupts except inside OSC/DCS strings
    if (b == 0x18 || b == 0x1A) { // CAN / SUB
        m_state = ParseState::Ground;
        m_utf8Remaining = 0;
        return;
    }

    switch (m_state) {
    case ParseState::Ground:
        if (b == 0x1B) {
            m_utf8Remaining = 0;
            m_state = ParseState::Escape;
            m_escIntermediate = 0;
        } else if (b < 0x20 || b == 0x7F) {
            m_utf8Remaining = 0;
            executeControl(b);
        } else if (b < 0x80) {
            m_utf8Remaining = 0;
            processCodepoint(static_cast<char32_t>(b));
        } else if ((b & 0xC0) == 0x80) {
            if (m_utf8Remaining > 0) {
                m_utf8Codepoint = (m_utf8Codepoint << 6) | (b & 0x3F);
                m_utf8Remaining--;
                if (m_utf8Remaining == 0) {
                    processCodepoint(m_utf8Codepoint);
                }
            }
        } else if ((b & 0xE0) == 0xC0) {
            m_utf8Codepoint = b & 0x1F;
            m_utf8Remaining = 1;
        } else if ((b & 0xF0) == 0xE0) {
            m_utf8Codepoint = b & 0x0F;
            m_utf8Remaining = 2;
        } else if ((b & 0xF8) == 0xF0) {
            m_utf8Codepoint = b & 0x07;
            m_utf8Remaining = 3;
        } else {
            m_utf8Remaining = 0;
        }
        break;

    case ParseState::Escape:
        if (b == '[') {
            m_state = ParseState::CsiEntry;
            m_csiPrefix = 0;
            m_csiIntermediate = 0;
            m_csiParams.clear();
            m_csiSubParams.clear();
            m_inSubParam = false;
            m_curParamVal = -1;
        } else if (b == ']') {
            m_state = ParseState::OscString;
            m_oscBuf.clear();
        } else if (b == 'P' || b == 'X' || b == '^' || b == '_') {
            m_state = ParseState::DcsIgnore;
        } else if (b >= 0x20 && b <= 0x2F) {
            m_escIntermediate = b;
            m_state = ParseState::EscapeIntermediate;
        } else if (b >= 0x30 && b <= 0x7E) {
            dispatchEscape(b);
            m_state = ParseState::Ground;
        } else if (b < 0x20) {
            executeControl(b);
        } else {
            m_state = ParseState::Ground;
        }
        break;

    case ParseState::EscapeIntermediate:
        if (b >= 0x20 && b <= 0x2F) {
            m_escIntermediate = b;
        } else if (b >= 0x30 && b <= 0x7E) {
            // Charset designations (ESC ( B, etc.) are safely ignored in UTF-8 mode
            m_state = ParseState::Ground;
        } else if (b == 0x1B) {
            m_state = ParseState::Escape;
            m_escIntermediate = 0;
        } else if (b < 0x20) {
            executeControl(b);
        } else {
            m_state = ParseState::Ground;
        }
        break;

    case ParseState::CsiEntry:
        if (b >= 0x3C && b <= 0x3F) { // < = > ?
            m_csiPrefix = b;
            m_state = ParseState::CsiParam;
        } else if (b >= '0' && b <= '9') {
            m_curParamVal = b - '0';
            m_state = ParseState::CsiParam;
        } else if (b == ';') {
            m_csiParams.push_back(-1);
            m_csiSubParams.emplace_back();
            m_state = ParseState::CsiParam;
        } else if (b == ':') {
            m_csiParams.push_back(-1);
            m_csiSubParams.emplace_back();
            m_inSubParam = true;
            m_state = ParseState::CsiParam;
        } else if (b >= 0x20 && b <= 0x2F) {
            m_csiIntermediate = b;
            m_state = ParseState::CsiIntermediate;
        } else if (b >= 0x40 && b <= 0x7E) {
            dispatchCsi(b);
            m_state = ParseState::Ground;
        } else if (b == 0x1B) {
            m_state = ParseState::Escape;
        } else if (b < 0x20) {
            executeControl(b);
        } else {
            m_state = ParseState::CsiIgnore;
        }
        break;

    case ParseState::CsiParam:
        if (b >= '0' && b <= '9') {
            if (m_curParamVal < 0) m_curParamVal = 0;
            if (m_curParamVal < 100000) {
                m_curParamVal = m_curParamVal * 10 + (b - '0');
            }
        } else if (b == ';') {
            if (m_inSubParam) {
                if (!m_csiSubParams.empty()) {
                    m_csiSubParams.back().push_back(m_curParamVal);
                }
                m_inSubParam = false;
            } else {
                m_csiParams.push_back(m_curParamVal);
                m_csiSubParams.emplace_back();
            }
            m_curParamVal = -1;
        } else if (b == ':') {
            if (!m_inSubParam) {
                m_csiParams.push_back(m_curParamVal);
                m_csiSubParams.emplace_back();
                m_inSubParam = true;
            } else if (!m_csiSubParams.empty()) {
                m_csiSubParams.back().push_back(m_curParamVal);
            }
            m_curParamVal = -1;
        } else if (b >= 0x20 && b <= 0x2F) {
            if (m_inSubParam) {
                if (!m_csiSubParams.empty()) m_csiSubParams.back().push_back(m_curParamVal);
                m_inSubParam = false;
            } else if (m_curParamVal >= 0 || !m_csiParams.empty()) {
                m_csiParams.push_back(m_curParamVal);
                m_csiSubParams.emplace_back();
            }
            m_curParamVal = -1;
            m_csiIntermediate = b;
            m_state = ParseState::CsiIntermediate;
        } else if (b >= 0x40 && b <= 0x7E) {
            if (m_inSubParam) {
                if (!m_csiSubParams.empty()) m_csiSubParams.back().push_back(m_curParamVal);
                m_inSubParam = false;
            } else if (m_curParamVal >= 0 || !m_csiParams.empty()) {
                m_csiParams.push_back(m_curParamVal);
                m_csiSubParams.emplace_back();
            }
            m_curParamVal = -1;
            dispatchCsi(b);
            m_state = ParseState::Ground;
        } else if (b == 0x1B) {
            m_state = ParseState::Escape;
        } else if (b < 0x20) {
            executeControl(b);
        } else {
            m_state = ParseState::CsiIgnore;
        }
        break;

    case ParseState::CsiIntermediate:
        if (b >= 0x20 && b <= 0x2F) {
            m_csiIntermediate = b;
        } else if (b >= 0x40 && b <= 0x7E) {
            dispatchCsi(b);
            m_state = ParseState::Ground;
        } else if (b == 0x1B) {
            m_state = ParseState::Escape;
        } else if (b < 0x20) {
            executeControl(b);
        } else {
            m_state = ParseState::CsiIgnore;
        }
        break;

    case ParseState::CsiIgnore:
        if (b >= 0x40 && b <= 0x7E) {
            m_state = ParseState::Ground;
        } else if (b == 0x1B) {
            m_state = ParseState::Escape;
        }
        break;

    case ParseState::OscString:
        if (b == 0x07) {
            dispatchOsc();
            m_state = ParseState::Ground;
        } else if (b == 0x1B) {
            m_state = ParseState::OscEsc;
        } else if (m_oscBuf.size() < 4096) {
            m_oscBuf.push_back(static_cast<char>(b));
        }
        break;

    case ParseState::OscEsc:
        if (b == '\\') {
            dispatchOsc();
            m_state = ParseState::Ground;
        } else {
            m_state = ParseState::Escape;
            processByte(b);
        }
        break;

    case ParseState::DcsIgnore:
        if (b == 0x1B) {
            m_state = ParseState::DcsEsc;
        } else if (b == 0x07) {
            m_state = ParseState::Ground;
        }
        break;

    case ParseState::DcsEsc:
        if (b == '\\') {
            m_state = ParseState::Ground;
        } else {
            m_state = ParseState::DcsIgnore;
        }
        break;
    }
}

void TerminalBuffer::executeControl(uint8_t b)
{
    Screen &scr = activeScreen();
    switch (b) {
    case 0x07: // BEL
        break;
    case 0x08: // BS
        scr.wrapPending = false;
        if (scr.cursorCol > 0) {
            scr.cursorCol--;
        }
        break;
    case 0x09: // HT (Tab)
        scr.wrapPending = false;
        scr.cursorCol = std::min(m_cols - 1, ((scr.cursorCol / 8) + 1) * 8);
        break;
    case 0x0A: // LF
    case 0x0B: // VT
    case 0x0C: // FF
        lineFeed();
        break;
    case 0x0D: // CR
        scr.wrapPending = false;
        scr.cursorCol = 0;
        break;
    default:
        break;
    }
}

void TerminalBuffer::processCodepoint(char32_t cp)
{
    putChar(cp);
}

void TerminalBuffer::putChar(char32_t cp)
{
    const int w = charWidth(cp);
    if (w == 0) {
        return; // Ignore zero-width combining marks cleanly for cell grid stability
    }

    Screen &scr = activeScreen();

    if (scr.wrapPending) {
        if (m_autoWrap) {
            scr.grid[static_cast<size_t>(scr.cursorRow)].wrapped = true;
            scr.cursorCol = 0;
            lineFeed();
        }
        scr.wrapPending = false;
    }

    // If a wide character doesn't fit on the last column, wrap first
    if (w == 2 && scr.cursorCol == m_cols - 1) {
        if (m_autoWrap) {
            scr.grid[static_cast<size_t>(scr.cursorRow)].cells[static_cast<size_t>(scr.cursorCol)] = makeBlankCell();
            scr.grid[static_cast<size_t>(scr.cursorRow)].wrapped = true;
            scr.cursorCol = 0;
            lineFeed();
        } else {
            return;
        }
    }

    auto &rowCells = scr.grid[static_cast<size_t>(scr.cursorRow)].cells;
    // Clean up broken wide-char neighbors if overwriting half of a wide glyph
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
            if (scr.scrollback.size() > kMaxScrollback) {
                scr.scrollback.pop_front();
            }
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
    TermCell blank = makeBlankCell();
    for (int c = fromCol; c < toColExclusive; ++c) {
        line.cells[static_cast<size_t>(c)] = blank;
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
        if (clearAlt) {
            resetScreen(m_alt, m_cols, m_rows);
        }
        m_scrollOffset = 0;
    } else if (!enable && m_altScreen) {
        m_altScreen = false;
        if (saveRestoreCursor) restoreCursor(m_main);
        m_scrollOffset = 0;
    }
}

void TerminalBuffer::dispatchEscape(uint8_t byte)
{
    Screen &scr = activeScreen();
    switch (byte) {
    case '7': // DECSC
        saveCursor(scr);
        break;
    case '8': // DECRC
        restoreCursor(scr);
        break;
    case 'D': // IND
        lineFeed();
        break;
    case 'E': // NEL
        scr.cursorCol = 0;
        lineFeed();
        break;
    case 'M': // RI
        reverseIndex();
        break;
    case 'c': // RIS (Full Reset)
        m_altScreen = false;
        m_curFg = 0;
        m_curBg = 0;
        m_curAttrs = TermCell::AttrDefaultFg | TermCell::AttrDefaultBg;
        m_autoWrap = true;
        m_cursorVisible = true;
        m_appCursorKeys = false;
        m_bracketedPaste = false;
        m_mouseTracking = false;
        m_mouseSgr = false;
        m_syncOutput = false;
        m_scrollOffset = 0;
        resetScreen(m_main, m_cols, m_rows);
        resetScreen(m_alt, m_cols, m_rows);
        break;
    default:
        break;
    }
}

int TerminalBuffer::csiParam(size_t idx, int defaultVal) const
{
    if (idx >= m_csiParams.size() || m_csiParams[idx] < 0) {
        return defaultVal;
    }
    return m_csiParams[idx];
}

void TerminalBuffer::dispatchCsi(uint8_t finalByte)
{
    Screen &scr = activeScreen();

    if (m_csiPrefix == '?') {
        if (finalByte == 'h') {
            handlePrivateMode(true);
        } else if (finalByte == 'l') {
            handlePrivateMode(false);
        } else if (finalByte == 'n' && csiParam(0, 0) == 6) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "\x1b[?%d;%dR", scr.cursorRow + 1, scr.cursorCol + 1);
            sendReply(buf);
        }
        return;
    }

    if (m_csiPrefix == '>') {
        if (finalByte == 'c') {
            sendReply("\x1b[>0;10;1c");
        }
        return;
    }

    if (m_csiPrefix != 0) {
        return;
    }

    switch (finalByte) {
    case 'A': // CUU
        scr.wrapPending = false;
        scr.cursorRow = std::max(scr.scrollTop, scr.cursorRow - std::max(1, csiParam(0, 1)));
        break;
    case 'B': // CUD
    case 'e':
        scr.wrapPending = false;
        scr.cursorRow = std::min(scr.scrollBottom, scr.cursorRow + std::max(1, csiParam(0, 1)));
        break;
    case 'C': // CUF
    case 'a':
        scr.wrapPending = false;
        scr.cursorCol = std::min(m_cols - 1, scr.cursorCol + std::max(1, csiParam(0, 1)));
        break;
    case 'D': // CUB
        scr.wrapPending = false;
        scr.cursorCol = std::max(0, scr.cursorCol - std::max(1, csiParam(0, 1)));
        break;
    case 'E': // CNL
        scr.wrapPending = false;
        scr.cursorRow = std::min(scr.scrollBottom, scr.cursorRow + std::max(1, csiParam(0, 1)));
        scr.cursorCol = 0;
        break;
    case 'F': // CPL
        scr.wrapPending = false;
        scr.cursorRow = std::max(scr.scrollTop, scr.cursorRow - std::max(1, csiParam(0, 1)));
        scr.cursorCol = 0;
        break;
    case 'G': // CHA
    case '`':
        scr.wrapPending = false;
        scr.cursorCol = std::clamp(csiParam(0, 1) - 1, 0, m_cols - 1);
        break;
    case 'H': // CUP
    case 'f': // HVP
        scr.wrapPending = false;
        scr.cursorRow = std::clamp(csiParam(0, 1) - 1, 0, m_rows - 1);
        scr.cursorCol = std::clamp(csiParam(1, 1) - 1, 0, m_cols - 1);
        break;
    case 'd': // VPA
        scr.wrapPending = false;
        scr.cursorRow = std::clamp(csiParam(0, 1) - 1, 0, m_rows - 1);
        break;
    case 'I': { // CHT
        int n = std::max(1, csiParam(0, 1));
        scr.wrapPending = false;
        for (int i = 0; i < n; ++i) {
            scr.cursorCol = std::min(m_cols - 1, ((scr.cursorCol / 8) + 1) * 8);
        }
        break;
    }
    case 'Z': { // CBT
        int n = std::max(1, csiParam(0, 1));
        scr.wrapPending = false;
        for (int i = 0; i < n; ++i) {
            scr.cursorCol = std::max(0, ((scr.cursorCol - 1) / 8) * 8);
        }
        break;
    }
    case 'J': { // ED
        int mode = csiParam(0, 0);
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
        break;
    }
    case 'K': { // EL
        int mode = csiParam(0, 0);
        auto &line = scr.grid[static_cast<size_t>(scr.cursorRow)];
        if (mode == 0) {
            clearCells(line, scr.cursorCol, m_cols);
        } else if (mode == 1) {
            clearCells(line, 0, scr.cursorCol + 1);
        } else if (mode == 2) {
            clearCells(line, 0, m_cols);
        }
        break;
    }
    case 'X': { // ECH
        int n = std::max(1, csiParam(0, 1));
        clearCells(scr.grid[static_cast<size_t>(scr.cursorRow)], scr.cursorCol, std::min(m_cols, scr.cursorCol + n));
        break;
    }
    case 'L': { // IL
        int n = std::max(1, csiParam(0, 1));
        if (scr.cursorRow >= scr.scrollTop && scr.cursorRow <= scr.scrollBottom) {
            scrollDownRegion(scr.cursorRow, scr.scrollBottom, n);
        }
        break;
    }
    case 'M': { // DL
        int n = std::max(1, csiParam(0, 1));
        if (scr.cursorRow >= scr.scrollTop && scr.cursorRow <= scr.scrollBottom) {
            scrollUpRegion(scr.cursorRow, scr.scrollBottom, n, false);
        }
        break;
    }
    case '@': { // ICH
        int n = std::max(1, csiParam(0, 1));
        auto &cells = scr.grid[static_cast<size_t>(scr.cursorRow)].cells;
        n = std::min(n, m_cols - scr.cursorCol);
        for (int c = m_cols - 1; c >= scr.cursorCol + n; --c) {
            cells[static_cast<size_t>(c)] = cells[static_cast<size_t>(c - n)];
        }
        clearCells(scr.grid[static_cast<size_t>(scr.cursorRow)], scr.cursorCol, scr.cursorCol + n);
        break;
    }
    case 'P': { // DCH
        int n = std::max(1, csiParam(0, 1));
        auto &cells = scr.grid[static_cast<size_t>(scr.cursorRow)].cells;
        n = std::min(n, m_cols - scr.cursorCol);
        for (int c = scr.cursorCol; c < m_cols - n; ++c) {
            cells[static_cast<size_t>(c)] = cells[static_cast<size_t>(c + n)];
        }
        clearCells(scr.grid[static_cast<size_t>(scr.cursorRow)], m_cols - n, m_cols);
        break;
    }
    case 'S': { // SU
        int n = std::max(1, csiParam(0, 1));
        const bool pushHist = !m_altScreen && scr.scrollTop == 0 && scr.scrollBottom == m_rows - 1;
        scrollUpRegion(scr.scrollTop, scr.scrollBottom, n, pushHist);
        break;
    }
    case 'T': { // SD
        int n = std::max(1, csiParam(0, 1));
        scrollDownRegion(scr.scrollTop, scr.scrollBottom, n);
        break;
    }
    case 'b': { // REP
        int n = std::clamp(csiParam(0, 1), 1, 2000);
        for (int i = 0; i < n; ++i) {
            putChar(m_lastPrinted);
        }
        break;
    }
    case 'r': { // DECSTBM
        int top = std::clamp(csiParam(0, 1) - 1, 0, m_rows - 1);
        int bottom = std::clamp(csiParam(1, m_rows) - 1, 0, m_rows - 1);
        if (top < bottom) {
            scr.scrollTop = top;
            scr.scrollBottom = bottom;
            scr.cursorCol = 0;
            scr.cursorRow = 0;
            scr.wrapPending = false;
        }
        break;
    }
    case 's':
        saveCursor(scr);
        break;
    case 'u':
        restoreCursor(scr);
        break;
    case 'm':
        handleSgr();
        break;
    case 'n': {
        int p = csiParam(0, 0);
        if (p == 5) {
            sendReply("\x1b[0n");
        } else if (p == 6) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "\x1b[%d;%dR", scr.cursorRow + 1, scr.cursorCol + 1);
            sendReply(buf);
        }
        break;
    }
    case 'c':
        if (csiParam(0, 0) == 0) {
            sendReply("\x1b[?62;22c");
        }
        break;
    case 't':
        if (csiParam(0, 0) == 18) {
            char buf[48];
            std::snprintf(buf, sizeof(buf), "\x1b[8;%d;%dt", m_rows, m_cols);
            sendReply(buf);
        }
        break;
    default:
        break;
    }
}

void TerminalBuffer::handlePrivateMode(bool enable)
{
    for (int p : m_csiParams) {
        switch (p) {
        case 1:
            m_appCursorKeys = enable;
            break;
        case 7:
            m_autoWrap = enable;
            break;
        case 25:
            m_cursorVisible = enable;
            break;
        case 47:
        case 1047:
            switchAltScreen(enable, false, true);
            break;
        case 1049:
            switchAltScreen(enable, true, true);
            break;
        case 1000:
        case 1002:
        case 1003:
            m_mouseTracking = enable;
            break;
        case 1006:
            m_mouseSgr = enable;
            break;
        case 2004:
            m_bracketedPaste = enable;
            break;
        case 2026: // Synchronized Output (BSU / ESU)
            if (enable && !m_syncOutput) {
                // Freeze last good screen until ESU arrives
                m_frozenSnapshot.cols = m_cols;
                m_frozenSnapshot.rows = m_rows;
                const Screen &scr = activeScreen();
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
        default:
            break;
        }
    }
}

void TerminalBuffer::handleSgr()
{
    if (m_csiParams.empty()) {
        m_curFg = 0;
        m_curBg = 0;
        m_curAttrs = TermCell::AttrDefaultFg | TermCell::AttrDefaultBg;
        return;
    }

    for (size_t i = 0; i < m_csiParams.size(); ++i) {
        int p = m_csiParams[i] < 0 ? 0 : m_csiParams[i];
        const auto &subs = (i < m_csiSubParams.size()) ? m_csiSubParams[i] : std::vector<int>{};

        if (p == 0) {
            m_curFg = 0;
            m_curBg = 0;
            m_curAttrs = TermCell::AttrDefaultFg | TermCell::AttrDefaultBg;
        } else if (p == 1) {
            m_curAttrs |= TermCell::AttrBold;
        } else if (p == 2) {
            m_curAttrs |= TermCell::AttrDim;
        } else if (p == 3) {
            m_curAttrs |= TermCell::AttrItalic;
        } else if (p == 4) {
            m_curAttrs |= TermCell::AttrUnderline;
        } else if (p == 7) {
            m_curAttrs |= TermCell::AttrInverse;
        } else if (p == 8) {
            m_curAttrs |= TermCell::AttrHidden;
        } else if (p == 9) {
            m_curAttrs |= TermCell::AttrStrikethrough;
        } else if (p == 22) {
            m_curAttrs &= ~(TermCell::AttrBold | TermCell::AttrDim);
        } else if (p == 23) {
            m_curAttrs &= ~TermCell::AttrItalic;
        } else if (p == 24) {
            m_curAttrs &= ~TermCell::AttrUnderline;
        } else if (p == 27) {
            m_curAttrs &= ~TermCell::AttrInverse;
        } else if (p == 28) {
            m_curAttrs &= ~TermCell::AttrHidden;
        } else if (p == 29) {
            m_curAttrs &= ~TermCell::AttrStrikethrough;
        } else if (p >= 30 && p <= 37) {
            m_curFg = paletteColor(p - 30);
            m_curAttrs &= ~TermCell::AttrDefaultFg;
        } else if (p == 39) {
            m_curFg = 0;
            m_curAttrs |= TermCell::AttrDefaultFg;
        } else if (p >= 40 && p <= 47) {
            m_curBg = paletteColor(p - 40);
            m_curAttrs &= ~TermCell::AttrDefaultBg;
        } else if (p == 49) {
            m_curBg = 0;
            m_curAttrs |= TermCell::AttrDefaultBg;
        } else if (p >= 90 && p <= 97) {
            m_curFg = paletteColor(8 + (p - 90));
            m_curAttrs &= ~TermCell::AttrDefaultFg;
        } else if (p >= 100 && p <= 107) {
            m_curBg = paletteColor(8 + (p - 100));
            m_curAttrs &= ~TermCell::AttrDefaultBg;
        } else if (p == 38 || p == 48) {
            const bool isFg = (p == 38);
            auto setCol = [&](uint32_t argb) {
                if (isFg) {
                    m_curFg = argb;
                    m_curAttrs &= ~TermCell::AttrDefaultFg;
                } else {
                    m_curBg = argb;
                    m_curAttrs &= ~TermCell::AttrDefaultBg;
                }
            };

            // Colon sub-parameter form: 38:5:n or 38:2:cs:r:g:b / 38:2:r:g:b
            if (!subs.empty()) {
                int mode = subs[0];
                if (mode == 5 && subs.size() >= 2) {
                    setCol(paletteColor(std::clamp(subs[1], 0, 255)));
                } else if (mode == 2 && subs.size() >= 4) {
                    size_t off = (subs.size() >= 5) ? 2 : 1;
                    uint32_t r = static_cast<uint32_t>(std::clamp(subs[off], 0, 255));
                    uint32_t g = static_cast<uint32_t>(std::clamp(subs[off + 1], 0, 255));
                    uint32_t b = static_cast<uint32_t>(std::clamp(subs[off + 2], 0, 255));
                    setCol(0xFF000000u | (r << 16) | (g << 8) | b);
                }
            } else if (i + 1 < m_csiParams.size()) {
                int mode = m_csiParams[i + 1];
                if (mode == 5 && i + 2 < m_csiParams.size()) {
                    setCol(paletteColor(std::clamp(m_csiParams[i + 2], 0, 255)));
                    i += 2;
                } else if (mode == 2 && i + 4 < m_csiParams.size()) {
                    uint32_t r = static_cast<uint32_t>(std::clamp(m_csiParams[i + 2], 0, 255));
                    uint32_t g = static_cast<uint32_t>(std::clamp(m_csiParams[i + 3], 0, 255));
                    uint32_t b = static_cast<uint32_t>(std::clamp(m_csiParams[i + 4], 0, 255));
                    setCol(0xFF000000u | (r << 16) | (g << 8) | b);
                    i += 4;
                }
            }
        }
    }
}

void TerminalBuffer::dispatchOsc()
{
    auto sep = m_oscBuf.find(';');
    if (sep == std::string::npos) return;
    std::string code = m_oscBuf.substr(0, sep);
    std::string body = m_oscBuf.substr(sep + 1);
    if (code == "0" || code == "2") {
        QString title = QString::fromUtf8(body.data(), static_cast<qsizetype>(body.size())).trimmed();
        if (!title.isEmpty()) {
            m_title = title;
        }
    } else if (code == "10" && body == "?") {
        sendReply("\x1b]10;rgb:e5e5/e7e7/ebeb\x1b\\");
    } else if (code == "11" && body == "?") {
        sendReply("\x1b]11;rgb:0f0f/1111/1616\x1b\\");
    }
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
        int virtualIdx = histSize - offset + r;
        if (virtualIdx < histSize) {
            TermLine line = scr.scrollback[static_cast<size_t>(virtualIdx)];
            line.cells.resize(static_cast<size_t>(m_cols), TermCell::blank());
            out.visibleLines.push_back(std::move(line));
        } else {
            int gridIdx = virtualIdx - histSize;
            if (gridIdx >= 0 && gridIdx < m_rows) {
                out.visibleLines.push_back(scr.grid[static_cast<size_t>(gridIdx)]);
            } else {
                out.visibleLines.push_back(TermLine{std::vector<TermCell>(static_cast<size_t>(m_cols), TermCell::blank()), false});
            }
        }
    }
}

void TerminalBuffer::scrollLines(int delta)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_altScreen) return;
    const int maxOff = static_cast<int>(m_main.scrollback.size());
    m_scrollOffset = std::clamp(m_scrollOffset + delta, 0, maxOff);
}

void TerminalBuffer::resetScrollOffset()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_scrollOffset = 0;
}

int TerminalBuffer::scrollOffset() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_scrollOffset;
}

bool TerminalBuffer::appCursorKeys() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_appCursorKeys;
}

bool TerminalBuffer::bracketedPaste() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_bracketedPaste;
}

bool TerminalBuffer::altScreenActive() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_altScreen;
}

bool TerminalBuffer::mouseTrackingEnabled() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_mouseTracking;
}

bool TerminalBuffer::mouseSgrMode() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_mouseSgr;
}

QString TerminalBuffer::extractText(int startCol, int startRow, int endCol, int endRow) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (startRow > endRow || (startRow == endRow && startCol > endCol)) {
        std::swap(startRow, endRow);
        std::swap(startCol, endCol);
    }

    const Screen &scr = activeScreen();
    const int histSize = m_altScreen ? 0 : static_cast<int>(scr.scrollback.size());
    const int offset = m_altScreen ? 0 : std::clamp(m_scrollOffset, 0, histSize);

    auto lineAt = [&](int r) -> const TermLine * {
        int virtualIdx = histSize - offset + r;
        if (!m_altScreen && virtualIdx >= 0 && virtualIdx < histSize) {
            return &scr.scrollback[static_cast<size_t>(virtualIdx)];
        }
        int gridIdx = virtualIdx - histSize;
        if (gridIdx >= 0 && gridIdx < m_rows) {
            return &scr.grid[static_cast<size_t>(gridIdx)];
        }
        return nullptr;
    };

    QString out;
    for (int r = std::max(0, startRow); r <= std::min(m_rows - 1, endRow); ++r) {
        const TermLine *line = lineAt(r);
        if (!line) continue;
        int c0 = (r == startRow) ? std::max(0, startCol) : 0;
        int c1 = (r == endRow) ? std::min(static_cast<int>(line->cells.size()) - 1, endCol)
                               : static_cast<int>(line->cells.size()) - 1;
        QString rowStr;
        for (int c = c0; c <= c1; ++c) {
            const TermCell &cell = line->cells[static_cast<size_t>(c)];
            if (cell.width == 0) continue;
            rowStr.append(QString::fromUcs4(&cell.codepoint, 1));
        }
        while (rowStr.endsWith(QLatin1Char(' '))) {
            rowStr.chop(1);
        }
        out.append(rowStr);
        if (r < endRow && !line->wrapped) {
            out.append(QLatin1Char('\n'));
        }
    }
    return out;
}

void TerminalBuffer::wordBoundsAt(int col, int row, int &outStartCol, int &outEndCol) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    outStartCol = col;
    outEndCol = col;
    if (row < 0 || row >= m_rows || col < 0 || col >= m_cols) return;

    const Screen &scr = activeScreen();
    const auto &cells = scr.grid[static_cast<size_t>(row)].cells;
    auto isWordChar = [](char32_t cp) {
        return cp > 0x20 && cp != U'(' && cp != U')' && cp != U'[' && cp != U']' &&
               cp != U'{' && cp != U'}' && cp != U'"' && cp != U'\'' && cp != U',';
    };
    if (!isWordChar(cells[static_cast<size_t>(col)].codepoint)) return;
    while (outStartCol > 0 && isWordChar(cells[static_cast<size_t>(outStartCol - 1)].codepoint)) {
        outStartCol--;
    }
    while (outEndCol + 1 < m_cols && isWordChar(cells[static_cast<size_t>(outEndCol + 1)].codepoint)) {
        outEndCol++;
    }
}
