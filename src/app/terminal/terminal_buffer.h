#pragma once

#include <QColor>
#include <QString>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

enum class TermCursorStyle : uint8_t {
    Default = 0,
    Block = 1,
    Underline = 2,
    Bar = 3,
};

struct TermCell {
    char32_t codepoint = U' ';
    uint32_t fg = 0;          // 0xAARRGGBB when AttrDefaultFg is clear
    uint32_t bg = 0;          // 0xAARRGGBB when AttrDefaultBg is clear
    uint16_t attrs = 0;       // Bitmask of Attr* flags
    uint8_t width = 1;        // 1 normal, 2 wide lead cell, 0 wide continuation
    QString grapheme;         // Non-empty only for multi-codepoint grapheme clusters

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
    std::vector<uint8_t> dirtyRows;
    bool allDirty = true;
    TermCursorStyle cursorStyle = TermCursorStyle::Default;
    bool cursorBlink = true;
};

/**
 * Thread-safe terminal state engine backed by libghostty-vt.
 *
 * Threading & lock ownership:
 * - All libghostty-vt terminal and render-state handles are guarded by m_mutex.
 * - feed() runs on the PTY reader thread while copyRenderSnapshot() runs on the
 *   Qt Scene Graph render thread and input/scroll queries run on the GUI thread.
 * - Device replies queued during feed() are flushed to m_replyCb after m_mutex
 *   is released so callbacks writing back to the PTY cannot deadlock.
 */
class TerminalBuffer {
public:
    using ReplyCallback = std::function<void(const std::string &)>;

    TerminalBuffer(int cols = 80, int rows = 24);
    ~TerminalBuffer();

    TerminalBuffer(const TerminalBuffer &) = delete;
    TerminalBuffer &operator=(const TerminalBuffer &) = delete;

    void setReplyCallback(ReplyCallback cb) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_replyCb = std::move(cb);
    }

    void setDefaultColors(uint32_t fgRgb, uint32_t bgRgb);
    void setCellPixelSize(int cellPxW, int cellPxH);

    void feed(const char *data, size_t len);
    void resize(int cols, int rows);
    void clearScreenAndScrollback();

    // Thread-safe snapshot for GPU rendering (respects Mode 2026 sync output).
    void copyRenderSnapshot(TermRenderSnapshot &out);
    // Copies only rows marked dirty since the last consume call and clears dirty flags.
    void consumeRenderSnapshot(TermRenderSnapshot &out);

    // Lightweight metadata queries that avoid copying the cell grid.
    QString cachedTitle() const;
    void cursorPosition(int &outCol, int &outRow) const;

    // Dirty-row state tracking
    std::vector<uint8_t> dirtyRows() const;
    bool allDirty() const;
    bool hasDirtyRows() const;
    void clearDirty();

    // Scrollback navigation
    void scrollLines(int delta);
    void resetScrollOffset();
    int scrollOffset() const;

    // Input mode flags
    bool appCursorKeys() const;
    bool bracketedPaste() const;
    bool altScreenActive() const;
    bool mouseTrackingEnabled() const;
    bool mouseMotionTracking() const;
    bool mouseSgrMode() const;

    // Selection text extraction in viewport coordinates
    QString extractText(int startCol, int startRow, int endCol, int endRow) const;
    void wordBoundsAt(int col, int row, int &outStartCol, int &outEndCol) const;

    static uint32_t paletteColor(int idx);
    static int charWidth(char32_t cp);

private:
    struct Impl;

    void syncCacheLocked() const;
    void populateRowLocked(int rowIndex) const;
    void updateMetadataLocked(TermRenderSnapshot &snap) const;
    void markAllDirtyLocked() const;
    void clearDirtyLocked() const;
    void markRowDirtyLocked(int rowIndex) const;

    mutable std::mutex m_mutex;
    std::unique_ptr<Impl> m_impl;
    int m_cols = 80;
    int m_rows = 24;
    int m_cellPxW = 8;
    int m_cellPxH = 18;
    QString m_title = QStringLiteral("pwsh");

    bool m_syncOutput = false;
    TermRenderSnapshot m_frozenSnapshot;
    bool m_hasFrozenSnapshot = false;
    mutable bool m_frozenPendingConsume = false;
    mutable TermRenderSnapshot m_cachedSnapshot;
    mutable bool m_cacheDirty = true;
    mutable std::vector<uint8_t> m_dirtyRows;
    mutable bool m_allDirty = true;

    ReplyCallback m_replyCb;
    std::vector<std::string> *m_pendingReplies = nullptr;
};
