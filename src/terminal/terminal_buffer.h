#pragma once

#include <QColor>
#include <QString>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <vector>

struct TermCell {
    char32_t codepoint = U' ';
    uint32_t fg = 0;          // 0xAARRGGBB when !defaultFg
    uint32_t bg = 0;          // 0xAARRGGBB when !defaultBg
    uint16_t attrs = 0;       // bit flags
    uint8_t width = 1;        // 1 normal, 2 wide lead, 0 wide continuation

    static constexpr uint16_t AttrDefaultFg      = 1u << 0;
    static constexpr uint16_t AttrDefaultBg      = 1u << 1;
    static constexpr uint16_t AttrBold           = 1u << 2;
    static constexpr uint16_t AttrDim            = 1u << 3;
    static constexpr uint16_t AttrItalic         = 1u << 4;
    static constexpr uint16_t AttrUnderline      = 1u << 5;
    static constexpr uint16_t AttrInverse        = 1u << 6;
    static constexpr uint16_t AttrHidden         = 1u << 7;
    static constexpr uint16_t AttrStrikethrough  = 1u << 8;

    static TermCell blank(uint32_t fgColor = 0, uint32_t bgColor = 0,
                          uint16_t flags = AttrDefaultFg | AttrDefaultBg) {
        TermCell c;
        c.codepoint = U' ';
        c.fg = fgColor;
        c.bg = bgColor;
        c.attrs = flags;
        c.width = 1;
        return c;
    }
};

struct TermLine {
    std::vector<TermCell> cells;
    bool wrapped = false;
};

struct TermRenderSnapshot {
    int cols = 80;
    int rows = 24;
    int cursorCol = 0;
    int cursorRow = 0;
    bool cursorVisible = true;
    bool altScreen = false;
    int scrollOffset = 0;
    int maxScrollOffset = 0;
    QString title;
    std::vector<TermLine> visibleLines;
};

class TerminalBuffer {
public:
    using ReplyCallback = std::function<void(const std::string &)>;

    TerminalBuffer(int cols = 80, int rows = 24);

    void setReplyCallback(ReplyCallback cb) { m_replyCb = std::move(cb); }

    void feed(const char *data, size_t len);
    void resize(int cols, int rows);
    void clearScreenAndScrollback();

    // Thread-safe snapshot for GPU rendering (respects Mode 2026 sync output)
    void copyRenderSnapshot(TermRenderSnapshot &out);

    // Scrollback navigation
    void scrollLines(int delta);
    void resetScrollOffset();
    int scrollOffset() const;

    // Input mode flags
    bool appCursorKeys() const;
    bool bracketedPaste() const;
    bool altScreenActive() const;
    bool mouseTrackingEnabled() const;
    bool mouseSgrMode() const;

    // Selection text extraction (viewport coordinates)
    QString extractText(int startCol, int startRow, int endCol, int endRow) const;
    void wordBoundsAt(int col, int row, int &outStartCol, int &outEndCol) const;

    static uint32_t paletteColor(int idx);
    static int charWidth(char32_t cp);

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

    struct Screen {
        std::vector<TermLine> grid;
        std::deque<TermLine> scrollback;
        int cursorCol = 0;
        int cursorRow = 0;
        int scrollTop = 0;
        int scrollBottom = 23;
        bool wrapPending = false;

        // Saved cursor state (DECSC)
        int savedCol = 0;
        int savedRow = 0;
        uint32_t savedFg = 0;
        uint32_t savedBg = 0;
        uint16_t savedAttrs = TermCell::AttrDefaultFg | TermCell::AttrDefaultBg;
        bool savedWrap = false;
    };

    Screen &activeScreen() { return m_altScreen ? m_alt : m_main; }
    const Screen &activeScreen() const { return m_altScreen ? m_alt : m_main; }

    void processByte(uint8_t byte);
    void processCodepoint(char32_t cp);
    void executeControl(uint8_t byte);
    void dispatchEscape(uint8_t byte);
    void dispatchCsi(uint8_t finalByte);
    void dispatchOsc();
    void handleSgr();
    void handlePrivateMode(bool enable);

    void putChar(char32_t cp);
    void lineFeed();
    void reverseIndex();
    void scrollUpRegion(int top, int bottom, int count, bool pushScrollback);
    void scrollDownRegion(int top, int bottom, int count);
    void clearCells(TermLine &line, int fromCol, int toColExclusive);
    void resetScreen(Screen &scr, int cols, int rows);
    void resizeScreen(Screen &scr, int newCols, int newRows);
    void switchAltScreen(bool enable, bool saveRestoreCursor, bool clearAlt);
    void saveCursor(Screen &scr);
    void restoreCursor(Screen &scr);
    TermCell makeBlankCell() const;
    int csiParam(size_t idx, int defaultVal) const;
    void sendReply(const std::string &reply);

    mutable std::mutex m_mutex;
    int m_cols = 80;
    int m_rows = 24;
    static constexpr size_t kMaxScrollback = 4000;

    Screen m_main;
    Screen m_alt;
    bool m_altScreen = false;

    // Current SGR state
    uint32_t m_curFg = 0;
    uint32_t m_curBg = 0;
    uint16_t m_curAttrs = TermCell::AttrDefaultFg | TermCell::AttrDefaultBg;

    // Modes
    bool m_autoWrap = true;
    bool m_cursorVisible = true;
    bool m_appCursorKeys = false;
    bool m_bracketedPaste = false;
    bool m_mouseTracking = false;
    bool m_mouseSgr = false;
    bool m_syncOutput = false;
    int m_scrollOffset = 0;
    char32_t m_lastPrinted = U' ';
    QString m_title = QStringLiteral("pwsh");

    // Snapshot cached while Mode 2026 synchronized output is active
    TermRenderSnapshot m_frozenSnapshot;
    bool m_hasFrozenSnapshot = false;

    // UTF-8 streaming decoder
    char32_t m_utf8Codepoint = 0;
    int m_utf8Remaining = 0;

    // VT500 parser state
    ParseState m_state = ParseState::Ground;
    uint8_t m_csiPrefix = 0;
    uint8_t m_csiIntermediate = 0;
    uint8_t m_escIntermediate = 0;
    std::vector<int> m_csiParams;
    std::vector<std::vector<int>> m_csiSubParams;
    bool m_inSubParam = false;
    int m_curParamVal = -1;
    std::string m_oscBuf;

    ReplyCallback m_replyCb;
};
