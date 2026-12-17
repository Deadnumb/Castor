#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class TerminalBuffer;

/**
 * Streaming UTF-8 and VT500/xterm escape sequence decoder.
 *
 * Consumes raw PTY byte streams, maintains incremental parser state across
 * arbitrary chunk boundaries, and dispatches decoded control, ESC, CSI, SGR,
 * OSC, and DSR/DA sequences directly onto a target TerminalBuffer.
 *
 * Threading: not internally synchronized; callers must hold the target
 * TerminalBuffer lock for the duration of feed() / processByte().
 */
class VtParser {
public:
    void reset();
    void feed(const char *data, size_t len, TerminalBuffer &target);
    void processByte(uint8_t byte, TerminalBuffer &target);

private:
    enum class ParseState {
        Ground,
        Escape,
        EscapeIntermediate,
        CsiEntry,
        CsiParam,
        CsiIntermediate,
        CsiIgnore,
        OscString,
        OscEsc,
        DcsIgnore,
        DcsEsc
    };

    void enterEscapeState();
    void finalizeCsiParam();
    int csiParam(size_t idx, int defaultVal) const;
    void executeControl(uint8_t byte, TerminalBuffer &target);
    void dispatchEscape(uint8_t byte, TerminalBuffer &target);
    void dispatchCsi(uint8_t finalByte, TerminalBuffer &target);
    void dispatchSgr(TerminalBuffer &target);
    void dispatchOsc(TerminalBuffer &target);

    // UTF-8 streaming accumulator
    char32_t m_utf8Codepoint = 0;
    int m_utf8Remaining = 0;

    // VT500 state machine registers
    ParseState m_state = ParseState::Ground;
    uint8_t m_csiPrefix = 0;
    uint8_t m_csiIntermediate = 0;
    uint8_t m_escIntermediate = 0;
    std::vector<int> m_csiParams;
    std::vector<std::vector<int>> m_csiSubParams;
    bool m_inSubParam = false;
    int m_curParamVal = -1;
    std::string m_oscBuf;
};
