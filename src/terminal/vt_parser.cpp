#include "vt_parser.h"
#include "terminal_buffer.h"

#include <QString>
#include <algorithm>
#include <cstdio>

void VtParser::reset()
{
    m_utf8Codepoint = 0;
    m_utf8Remaining = 0;
    m_state = ParseState::Ground;
    m_csiPrefix = 0;
    m_csiIntermediate = 0;
    m_escIntermediate = 0;
    m_csiParams.clear();
    m_csiSubParams.clear();
    m_inSubParam = false;
    m_curParamVal = -1;
    m_oscBuf.clear();
}

void VtParser::feed(const char *data, size_t len, TerminalBuffer &target)
{
    for (size_t i = 0; i < len; ++i) {
        processByte(static_cast<uint8_t>(data[i]), target);
    }
}

void VtParser::enterEscapeState()
{
    m_state = ParseState::Escape;
    m_escIntermediate = 0;
}

void VtParser::finalizeCsiParam()
{
    if (m_inSubParam) {
        if (!m_csiSubParams.empty()) {
            m_csiSubParams.back().push_back(m_curParamVal);
        }
        m_inSubParam = false;
    } else if (m_curParamVal >= 0 || !m_csiParams.empty()) {
        m_csiParams.push_back(m_curParamVal);
        m_csiSubParams.emplace_back();
    }
    m_curParamVal = -1;
}

int VtParser::csiParam(size_t idx, int defaultVal) const
{
    if (idx >= m_csiParams.size() || m_csiParams[idx] < 0) {
        return defaultVal;
    }
    return m_csiParams[idx];
}

void VtParser::processByte(uint8_t b, TerminalBuffer &target)
{
    // CAN (0x18) and SUB (0x1A) abort any active escape sequence immediately.
    if (b == 0x18 || b == 0x1A) {
        m_state = ParseState::Ground;
        m_utf8Remaining = 0;
        return;
    }

    switch (m_state) {
    case ParseState::Ground:
        if (b == 0x1B) {
            m_utf8Remaining = 0;
            enterEscapeState();
        } else if (b < 0x20 || b == 0x7F) {
            m_utf8Remaining = 0;
            executeControl(b, target);
        } else if (b < 0x80) {
            m_utf8Remaining = 0;
            target.putChar(static_cast<char32_t>(b));
        } else if ((b & 0xC0) == 0x80) {
            if (m_utf8Remaining > 0) {
                m_utf8Codepoint = (m_utf8Codepoint << 6) | (b & 0x3F);
                if (--m_utf8Remaining == 0) target.putChar(m_utf8Codepoint);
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
            dispatchEscape(b, target);
            m_state = ParseState::Ground;
        } else if (b < 0x20) {
            executeControl(b, target);
        } else {
            m_state = ParseState::Ground;
        }
        break;

    case ParseState::EscapeIntermediate:
        if (b >= 0x20 && b <= 0x2F) {
            m_escIntermediate = b;
        } else if (b >= 0x30 && b <= 0x7E) {
            // Charset designations (e.g. ESC ( B) are no-ops in UTF-8 mode.
            m_state = ParseState::Ground;
        } else if (b == 0x1B) {
            enterEscapeState();
        } else if (b < 0x20) {
            executeControl(b, target);
        } else {
            m_state = ParseState::Ground;
        }
        break;

    case ParseState::CsiEntry:
        if (b >= 0x3C && b <= 0x3F) { // Private prefix: < = > ?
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
            dispatchCsi(b, target);
            m_state = ParseState::Ground;
        } else if (b == 0x1B) {
            enterEscapeState();
        } else if (b < 0x20) {
            executeControl(b, target);
        } else {
            m_state = ParseState::CsiIgnore;
        }
        break;

    case ParseState::CsiParam:
        if (b >= '0' && b <= '9') {
            if (m_curParamVal < 0) m_curParamVal = 0;
            if (m_curParamVal < 100000) m_curParamVal = m_curParamVal * 10 + (b - '0');
        } else if (b == ';') {
            if (m_inSubParam) {
                if (!m_csiSubParams.empty()) m_csiSubParams.back().push_back(m_curParamVal);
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
            finalizeCsiParam();
            m_csiIntermediate = b;
            m_state = ParseState::CsiIntermediate;
        } else if (b >= 0x40 && b <= 0x7E) {
            finalizeCsiParam();
            dispatchCsi(b, target);
            m_state = ParseState::Ground;
        } else if (b == 0x1B) {
            enterEscapeState();
        } else if (b < 0x20) {
            executeControl(b, target);
        } else {
            m_state = ParseState::CsiIgnore;
        }
        break;

    case ParseState::CsiIntermediate:
        if (b >= 0x20 && b <= 0x2F) {
            m_csiIntermediate = b;
        } else if (b >= 0x40 && b <= 0x7E) {
            dispatchCsi(b, target);
            m_state = ParseState::Ground;
        } else if (b == 0x1B) {
            enterEscapeState();
        } else if (b < 0x20) {
            executeControl(b, target);
        } else {
            m_state = ParseState::CsiIgnore;
        }
        break;

    case ParseState::CsiIgnore:
        if (b >= 0x40 && b <= 0x7E) m_state = ParseState::Ground;
        else if (b == 0x1B) enterEscapeState();
        break;

    case ParseState::OscString:
        if (b == 0x07) {
            dispatchOsc(target);
            m_state = ParseState::Ground;
        } else if (b == 0x1B) {
            m_state = ParseState::OscEsc;
        } else if (m_oscBuf.size() < 4096) {
            m_oscBuf.push_back(static_cast<char>(b));
        }
        break;

    case ParseState::OscEsc:
        if (b == '\\') {
            dispatchOsc(target);
            m_state = ParseState::Ground;
        } else {
            enterEscapeState();
            processByte(b, target);
        }
        break;

    case ParseState::DcsIgnore:
        if (b == 0x1B) m_state = ParseState::DcsEsc;
        else if (b == 0x07) m_state = ParseState::Ground;
        break;

    case ParseState::DcsEsc:
        m_state = (b == '\\') ? ParseState::Ground : ParseState::DcsIgnore;
        break;
    }
}

void VtParser::executeControl(uint8_t b, TerminalBuffer &target)
{
    auto &scr = target.activeScreen();
    switch (b) {
    case 0x07: // BEL
        break;
    case 0x08: // BS
        scr.wrapPending = false;
        if (scr.cursorCol > 0) scr.cursorCol--;
        break;
    case 0x09: // HT
        scr.wrapPending = false;
        scr.cursorCol = std::min(target.m_cols - 1, ((scr.cursorCol / 8) + 1) * 8);
        break;
    case 0x0A: // LF
    case 0x0B: // VT
    case 0x0C: // FF
        target.lineFeed();
        break;
    case 0x0D: // CR
        scr.wrapPending = false;
        scr.cursorCol = 0;
        break;
    default:
        break;
    }
}

void VtParser::dispatchEscape(uint8_t byte, TerminalBuffer &target)
{
    auto &scr = target.activeScreen();
    switch (byte) {
    case '7': target.saveCursor(scr); break;    // DECSC
    case '8': target.restoreCursor(scr); break; // DECRC
    case 'D': target.lineFeed(); break;         // IND
    case 'E':                                   // NEL
        scr.cursorCol = 0;
        target.lineFeed();
        break;
    case 'M': target.reverseIndex(); break;     // RI
    case 'c': target.fullReset(); break;        // RIS
    default: break;
    }
}

void VtParser::dispatchCsi(uint8_t finalByte, TerminalBuffer &target)
{
    auto &scr = target.activeScreen();

    if (m_csiPrefix == '?') {
        if (finalByte == 'h' || finalByte == 'l') {
            const bool enable = (finalByte == 'h');
            for (int p : m_csiParams) target.setPrivateMode(p, enable);
        } else if (finalByte == 'n' && csiParam(0, 0) == 6) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "\x1b[?%d;%dR", scr.cursorRow + 1, scr.cursorCol + 1);
            target.sendReply(buf);
        }
        return;
    }

    if (m_csiPrefix == '>') {
        if (finalByte == 'c') target.sendReply("\x1b[>0;10;1c");
        return;
    }

    if (m_csiPrefix != 0) return;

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
        scr.cursorCol = std::min(target.m_cols - 1, scr.cursorCol + std::max(1, csiParam(0, 1)));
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
        scr.cursorCol = std::clamp(csiParam(0, 1) - 1, 0, target.m_cols - 1);
        break;
    case 'H': // CUP
    case 'f': // HVP
        scr.wrapPending = false;
        scr.cursorRow = std::clamp(csiParam(0, 1) - 1, 0, target.m_rows - 1);
        scr.cursorCol = std::clamp(csiParam(1, 1) - 1, 0, target.m_cols - 1);
        break;
    case 'd': // VPA
        scr.wrapPending = false;
        scr.cursorRow = std::clamp(csiParam(0, 1) - 1, 0, target.m_rows - 1);
        break;
    case 'I': { // CHT
        const int n = std::max(1, csiParam(0, 1));
        scr.wrapPending = false;
        for (int i = 0; i < n; ++i) {
            scr.cursorCol = std::min(target.m_cols - 1, ((scr.cursorCol / 8) + 1) * 8);
        }
        break;
    }
    case 'Z': { // CBT
        const int n = std::max(1, csiParam(0, 1));
        scr.wrapPending = false;
        for (int i = 0; i < n; ++i) {
            scr.cursorCol = std::max(0, ((scr.cursorCol - 1) / 8) * 8);
        }
        break;
    }
    case 'J': target.eraseDisplay(csiParam(0, 0)); break;
    case 'K': target.eraseLine(csiParam(0, 0)); break;
    case 'X': // ECH
        target.clearCells(scr.grid[static_cast<size_t>(scr.cursorRow)],
                          scr.cursorCol, std::min(target.m_cols, scr.cursorCol + std::max(1, csiParam(0, 1))));
        break;
    case 'L': // IL
        if (scr.cursorRow >= scr.scrollTop && scr.cursorRow <= scr.scrollBottom) {
            target.scrollDownRegion(scr.cursorRow, scr.scrollBottom, std::max(1, csiParam(0, 1)));
        }
        break;
    case 'M': // DL
        if (scr.cursorRow >= scr.scrollTop && scr.cursorRow <= scr.scrollBottom) {
            target.scrollUpRegion(scr.cursorRow, scr.scrollBottom, std::max(1, csiParam(0, 1)), false);
        }
        break;
    case '@': target.insertChars(std::max(1, csiParam(0, 1))); break;
    case 'P': target.deleteChars(std::max(1, csiParam(0, 1))); break;
    case 'S': { // SU
        const bool pushHist = !target.m_altScreen && scr.scrollTop == 0 && scr.scrollBottom == target.m_rows - 1;
        target.scrollUpRegion(scr.scrollTop, scr.scrollBottom, std::max(1, csiParam(0, 1)), pushHist);
        break;
    }
    case 'T': target.scrollDownRegion(scr.scrollTop, scr.scrollBottom, std::max(1, csiParam(0, 1))); break;
    case 'b': { // REP
        const int n = std::clamp(csiParam(0, 1), 1, 2000);
        for (int i = 0; i < n; ++i) target.putChar(target.m_lastPrinted);
        break;
    }
    case 'r': target.setScrollRegion(csiParam(0, 1) - 1, csiParam(1, target.m_rows) - 1); break;
    case 's': target.saveCursor(scr); break;
    case 'u': target.restoreCursor(scr); break;
    case 'm': dispatchSgr(target); break;
    case 'n': { // DSR
        const int p = csiParam(0, 0);
        if (p == 5) {
            target.sendReply("\x1b[0n");
        } else if (p == 6) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "\x1b[%d;%dR", scr.cursorRow + 1, scr.cursorCol + 1);
            target.sendReply(buf);
        }
        break;
    }
    case 'c': // Primary DA
        if (csiParam(0, 0) == 0) target.sendReply("\x1b[?62;22c");
        break;
    case 't': // XTWINOPS cell-area query
        if (csiParam(0, 0) == 18) {
            char buf[48];
            std::snprintf(buf, sizeof(buf), "\x1b[8;%d;%dt", target.m_rows, target.m_cols);
            target.sendReply(buf);
        }
        break;
    default:
        break;
    }
}

void VtParser::dispatchSgr(TerminalBuffer &target)
{
    auto resetPen = [&]() {
        target.m_curFg = 0;
        target.m_curBg = 0;
        target.m_curAttrs = TermCell::AttrDefaultFg | TermCell::AttrDefaultBg;
    };

    if (m_csiParams.empty()) {
        resetPen();
        return;
    }

    for (size_t i = 0; i < m_csiParams.size(); ++i) {
        const int p = m_csiParams[i] < 0 ? 0 : m_csiParams[i];
        const auto &subs = (i < m_csiSubParams.size()) ? m_csiSubParams[i] : std::vector<int>{};

        switch (p) {
        case 0:  resetPen(); break;
        case 1:  target.m_curAttrs |= TermCell::AttrBold; break;
        case 2:  target.m_curAttrs |= TermCell::AttrDim; break;
        case 3:  target.m_curAttrs |= TermCell::AttrItalic; break;
        case 4:  target.m_curAttrs |= TermCell::AttrUnderline; break;
        case 7:  target.m_curAttrs |= TermCell::AttrInverse; break;
        case 8:  target.m_curAttrs |= TermCell::AttrHidden; break;
        case 9:  target.m_curAttrs |= TermCell::AttrStrikethrough; break;
        case 22: target.m_curAttrs &= ~(TermCell::AttrBold | TermCell::AttrDim); break;
        case 23: target.m_curAttrs &= ~TermCell::AttrItalic; break;
        case 24: target.m_curAttrs &= ~TermCell::AttrUnderline; break;
        case 27: target.m_curAttrs &= ~TermCell::AttrInverse; break;
        case 28: target.m_curAttrs &= ~TermCell::AttrHidden; break;
        case 29: target.m_curAttrs &= ~TermCell::AttrStrikethrough; break;
        case 39:
            target.m_curFg = 0;
            target.m_curAttrs |= TermCell::AttrDefaultFg;
            break;
        case 49:
            target.m_curBg = 0;
            target.m_curAttrs |= TermCell::AttrDefaultBg;
            break;
        case 38:
        case 48: {
            const bool isFg = (p == 38);
            auto setCol = [&](uint32_t argb) {
                if (isFg) {
                    target.m_curFg = argb;
                    target.m_curAttrs &= ~TermCell::AttrDefaultFg;
                } else {
                    target.m_curBg = argb;
                    target.m_curAttrs &= ~TermCell::AttrDefaultBg;
                }
            };
            // Colon sub-parameter form: 38:5:n or 38:2[:cs]:r:g:b
            if (!subs.empty()) {
                const int mode = subs[0];
                if (mode == 5 && subs.size() >= 2) {
                    setCol(TerminalBuffer::paletteColor(std::clamp(subs[1], 0, 255)));
                } else if (mode == 2 && subs.size() >= 4) {
                    const size_t off = (subs.size() >= 5) ? 2 : 1;
                    const uint32_t r = static_cast<uint32_t>(std::clamp(subs[off], 0, 255));
                    const uint32_t g = static_cast<uint32_t>(std::clamp(subs[off + 1], 0, 255));
                    const uint32_t b = static_cast<uint32_t>(std::clamp(subs[off + 2], 0, 255));
                    setCol(0xFF000000u | (r << 16) | (g << 8) | b);
                }
            } else if (i + 1 < m_csiParams.size()) {
                // Semicolon parameter form: 38;5;n or 38;2;r;g;b
                const int mode = m_csiParams[i + 1];
                if (mode == 5 && i + 2 < m_csiParams.size()) {
                    setCol(TerminalBuffer::paletteColor(std::clamp(m_csiParams[i + 2], 0, 255)));
                    i += 2;
                } else if (mode == 2 && i + 4 < m_csiParams.size()) {
                    const uint32_t r = static_cast<uint32_t>(std::clamp(m_csiParams[i + 2], 0, 255));
                    const uint32_t g = static_cast<uint32_t>(std::clamp(m_csiParams[i + 3], 0, 255));
                    const uint32_t b = static_cast<uint32_t>(std::clamp(m_csiParams[i + 4], 0, 255));
                    setCol(0xFF000000u | (r << 16) | (g << 8) | b);
                    i += 4;
                }
            }
            break;
        }
        default:
            if (p >= 30 && p <= 37) {
                target.m_curFg = TerminalBuffer::paletteColor(p - 30);
                target.m_curAttrs &= ~TermCell::AttrDefaultFg;
            } else if (p >= 40 && p <= 47) {
                target.m_curBg = TerminalBuffer::paletteColor(p - 40);
                target.m_curAttrs &= ~TermCell::AttrDefaultBg;
            } else if (p >= 90 && p <= 97) {
                target.m_curFg = TerminalBuffer::paletteColor(8 + (p - 90));
                target.m_curAttrs &= ~TermCell::AttrDefaultFg;
            } else if (p >= 100 && p <= 107) {
                target.m_curBg = TerminalBuffer::paletteColor(8 + (p - 100));
                target.m_curAttrs &= ~TermCell::AttrDefaultBg;
            }
            break;
        }
    }
}

void VtParser::dispatchOsc(TerminalBuffer &target)
{
    const auto sep = m_oscBuf.find(';');
    if (sep == std::string::npos) return;
    const std::string code = m_oscBuf.substr(0, sep);
    const std::string body = m_oscBuf.substr(sep + 1);
    if (code == "0" || code == "2") {
        const QString title = QString::fromUtf8(body.data(), static_cast<qsizetype>(body.size())).trimmed();
        if (!title.isEmpty()) target.m_title = title;
    } else if (code == "10" && body == "?") {
        target.sendReply("\x1b]10;rgb:e5e5/e7e7/ebeb\x1b\\");
    } else if (code == "11" && body == "?") {
        target.sendReply("\x1b]11;rgb:0f0f/1111/1616\x1b\\");
    }
}
