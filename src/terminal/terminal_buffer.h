#pragma once

#include "vt_parser.h"

#include <QColor>
#include <QString>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

struct TermCell {
    char32_t codepoint = U' ';
    uint32_t fg = 0;          // 0xAARRGGBB when AttrDefaultFg is clear
    uint32_t bg = 0;          // 0xAARRGGBB when AttrDefaultBg is clear
    uint16_t attrs = 0;       // Bitmask of Attr* flags
    uint8_t width = 1;        // 1 normal, 2 wide lead cell, 0 wide continuation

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

/**
 * Thread-safe terminal cell grid, primary/alternate screen manager, and
 * bounded scrollback ring buffer.
 *
 * Threading & lock ownership:
 * - All internal screen state, scrollback, modes, and parser state are guarded
 *   by m_mutex.
 * - feed() may run on the PTY reader thread while copyRenderSnapshot() runs on
 *   the Qt Scene Graph render thread and input/scroll queries run on the GUI
 *   thread.
 * - Device replies queued during feed() are flushed to m_replyCb after m_mutex
 *   is released so callbacks writing back to the PTY cannot deadlock.
 */
class TerminalBuffer {
public:
    using ReplyCallback = std::function<void(const std::string &)>;

    TerminalBuffer(int cols = 80, int rows = 24);

    void setReplyCallback(ReplyCallback cb) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_replyCb = std::move(cb);
    }

    void feed(const char *data, size_t len);
    void resize(int cols, int rows);
    void clearScreenAndScrollback();

    // Thread-safe snapshot for GPU rendering (respects Mode 2026 sync output).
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

    // Selection text extraction in viewport coordinates
    QString extractText(int startCol, int startRow, int endCol, int endRow) const;
    void wordBoundsAt(int col, int row, int &outStartCol, int &outEndCol) const;

    static uint32_t paletteColor(int idx);
    static int charWidth(char32_t cp);

private:
    friend class VtParser;

    struct Screen {
        std::vector<TermLine> grid;
        std::deque<TermLine> scrollback;
        int cursorCol = 0;
        int cursorRow = 0;
        int scrollTop = 0;
        int scrollBottom = 23;
        bool wrapPending = false;

        // Saved cursor state (DECSC / DECRC)
        int savedCol = 0;
        int savedRow = 0;
        uint32_t savedFg = 0;
        uint32_t savedBg = 0;
        uint16_t savedAttrs = TermCell::AttrDefaultFg | TermCell::AttrDefaultBg;
        bool savedWrap = false;
    };

    Screen &activeScreen() { return m_altScreen ? m_alt : m_main; }
    const Screen &activeScreen() const { return m_altScreen ? m_alt : m_main; }
    const TermLine *lineAtViewportRow(const Screen &scr, int row) const;

    // Unlocked grid & screen mutations invoked by VtParser while m_mutex is held
    void putChar(char32_t cp);
    void lineFeed();
    void reverseIndex();
    void scrollUpRegion(int top, int bottom, int count, bool pushScrollback);
    void scrollDownRegion(int top, int bottom, int count);
    void clearCells(TermLine &line, int fromCol, int toColExclusive);
    void eraseDisplay(int mode);
    void eraseLine(int mode);
    void insertChars(int count);
    void deleteChars(int count);
    void setScrollRegion(int top, int bottom);
    void fullReset();
    void setPrivateMode(int mode, bool enable);
    void resetScreen(Screen &scr, int cols, int rows);
    void resizeScreen(Screen &scr, int newCols, int newRows);
    void switchAltScreen(bool enable, bool saveRestoreCursor, bool clearAlt);
    void saveCursor(Screen &scr);
    void restoreCursor(Screen &scr);
    void sendReply(const std::string &reply);
    TermCell makeBlankCell() const;

    mutable std::mutex m_mutex;
    int m_cols = 80;
    int m_rows = 24;
    static constexpr size_t kMaxScrollback = 4000;

    Screen m_main;
    Screen m_alt;
    bool m_altScreen = false;
    uint64_t m_dirtyGeneration = 0;

    // Active SGR pen state
    uint32_t m_curFg = 0;
    uint32_t m_curBg = 0;
    uint16_t m_curAttrs = TermCell::AttrDefaultFg | TermCell::AttrDefaultBg;

    // Terminal modes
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

    // Frozen snapshot served while Mode 2026 synchronized output is active
    TermRenderSnapshot m_frozenSnapshot;
    bool m_hasFrozenSnapshot = false;

    VtParser m_parser;
    ReplyCallback m_replyCb;
    std::vector<std::string> *m_pendingReplies = nullptr;
};
