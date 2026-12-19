#include "terminal_item.h"
#include "terminal_profile.h"
#include "terminal_sg_node.h"

#include <QClipboard>
#include <QFocusEvent>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMetaObject>
#include <QMouseEvent>
#include <QQuickWindow>
#include <QScreen>
#include <QSet>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace {

void registerFontFallbacks(const QString &family)
{
    const QString key = family.toLower();
    if (key.isEmpty()) return;
    static QSet<QString> s_registered;
    if (s_registered.contains(key)) return;
    s_registered.insert(key);
    QFont::insertSubstitutions(family, {
        QStringLiteral("CaskaydiaCove NFM"), QStringLiteral("CaskaydiaCove NF"),
        QStringLiteral("Segoe UI Symbol"), QStringLiteral("Microsoft YaHei UI")
    });
}

QString resolveMonoFont(const QString &preferred)
{
    const QStringList candidates = {
        preferred, QStringLiteral("Monaspace Xenon NF"), QStringLiteral("CaskaydiaCove NFM"),
        QStringLiteral("CaskaydiaCove NF"), QStringLiteral("Cascadia Mono"),
        QStringLiteral("Cascadia Code"), QStringLiteral("JetBrains Mono"),
        QStringLiteral("Consolas"), QStringLiteral("Courier New")
    };
    const QStringList families = QFontDatabase::families();
    for (const QString &cand : candidates) {
        if (cand.isEmpty()) continue;
        for (const QString &f : families) {
            if (f.compare(cand, Qt::CaseInsensitive) == 0) return f;
        }
    }
    return QStringLiteral("Consolas");
}

QByteArray encodeKeySequence(int key, Qt::KeyboardModifiers mods, const QString &text, bool appCursor)
{
    const bool ctrl = (mods & Qt::ControlModifier) != 0;
    const bool alt = (mods & Qt::AltModifier) != 0;
    const bool shift = (mods & Qt::ShiftModifier) != 0;
    const int modParam = 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (ctrl ? 4 : 0);

    if (key == Qt::Key_Return || key == Qt::Key_Enter) return alt ? QByteArray("\x1b\r") : QByteArray("\r");
    if (key == Qt::Key_Backspace) return alt ? QByteArray("\x1b\x7f") : (ctrl ? QByteArray("\x08") : QByteArray("\x7f"));
    if (key == Qt::Key_Tab) return shift ? QByteArray("\x1b[Z") : QByteArray("\t");
    if (key == Qt::Key_Backtab) return QByteArray("\x1b[Z");
    if (key == Qt::Key_Escape) return QByteArray("\x1b");

    struct KeyChar { int key; char code; bool alwaysSs3; };
    static constexpr KeyChar kNavAndFn[] = {
        {Qt::Key_Up, 'A', false},   {Qt::Key_Down, 'B', false}, {Qt::Key_Right, 'C', false},
        {Qt::Key_Left, 'D', false}, {Qt::Key_Home, 'H', false}, {Qt::Key_End, 'F', false},
        {Qt::Key_F1, 'P', true},    {Qt::Key_F2, 'Q', true},    {Qt::Key_F3, 'R', true}, {Qt::Key_F4, 'S', true}
    };
    for (const auto &e : kNavAndFn) {
        if (key == e.key) {
            if (modParam > 1) return QStringLiteral("\x1b[1;%1%2").arg(modParam).arg(QLatin1Char(e.code)).toLatin1();
            return ((e.alwaysSs3 || appCursor) ? QByteArray("\x1bO", 2) : QByteArray("\x1b[", 2)) + e.code;
        }
    }

    struct KeyNum { int key; int num; };
    static constexpr KeyNum kTilde[] = {
        {Qt::Key_Insert, 2}, {Qt::Key_Delete, 3}, {Qt::Key_PageUp, 5}, {Qt::Key_PageDown, 6},
        {Qt::Key_F5, 15}, {Qt::Key_F6, 17}, {Qt::Key_F7, 18}, {Qt::Key_F8, 19},
        {Qt::Key_F9, 20}, {Qt::Key_F10, 21}, {Qt::Key_F11, 23}, {Qt::Key_F12, 24}
    };
    for (const auto &e : kTilde) {
        if (key == e.key) {
            return (modParam > 1) ? QStringLiteral("\x1b[%1;%2~").arg(e.num).arg(modParam).toLatin1()
                                  : QStringLiteral("\x1b[%1~").arg(e.num).toLatin1();
        }
    }

    if (ctrl && !alt) {
        if (key >= Qt::Key_A && key <= Qt::Key_Z) return QByteArray(1, static_cast<char>(key - Qt::Key_A + 1));
        struct KeyByte { int key; char ch; };
        static constexpr KeyByte kCtrlBytes[] = {
            {Qt::Key_BracketLeft, '\x1b'}, {Qt::Key_Backslash, '\x1c'}, {Qt::Key_BracketRight, '\x1d'},
            {Qt::Key_AsciiCircum, '\x1e'}, {Qt::Key_6, '\x1e'},         {Qt::Key_Underscore, '\x1f'},
            {Qt::Key_Space, '\x00'},       {Qt::Key_2, '\x00'}
        };
        for (const auto &e : kCtrlBytes) {
            if (key == e.key) return QByteArray(1, e.ch);
        }
        return {};
    }

    if (!text.isEmpty()) {
        QByteArray seq;
        if (alt && !ctrl) seq.append('\x1b');
        seq.append(text.toUtf8());
        return seq;
    }
    return {};
}

} // namespace

TerminalItem::TerminalItem(QQuickItem *parent)
    : QQuickItem(parent)
    , m_buffer(std::make_unique<TerminalBuffer>(80, 24))
    , m_pty(createPlatformPty())
{
    setFlag(ItemHasContents, true);
    setFlag(ItemAcceptsInputMethod, true);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton | Qt::MiddleButton);
    setActiveFocusOnTab(true);
    setClip(true);
    setCursor(Qt::IBeamCursor);

    const TerminalPrefsData hostDefaults = TerminalProfile::detectHostDefaults();
    m_fontFamily = resolveMonoFont(hostDefaults.fontFamily);
    m_fontSize = hostDefaults.fontSizePx;
    m_effectiveFontSize = m_fontSize;
    m_fontWeight = static_cast<int>(TerminalProfile::parseWeight(hostDefaults.fontWeightName));
    m_cursorShape = hostDefaults.cursorShape;
    if (m_shellCommand.isEmpty()) m_shellCommand = hostDefaults.shellCommand;
    registerFontFallbacks(m_fontFamily);
    recomputeCellMetrics();

    m_buffer->setReplyCallback([this](const std::string &reply) {
        if (m_pty && m_pty->isRunning()) m_pty->write(reply.data(), reply.size());
    });
    syncBufferDefaultColors();

    // Single-shot 8 ms frame coalescer armed strictly when PTY output or input marks the buffer dirty.
    m_frameTimer.setSingleShot(true);
    m_frameTimer.setInterval(8);
    connect(&m_frameTimer, &QTimer::timeout, this, &TerminalItem::flushPendingFrame);

    // Debounce ConPTY resize notifications while dragging split panes.
    m_resizeDebounce.setSingleShot(true);
    m_resizeDebounce.setInterval(30);
    connect(&m_resizeDebounce, &QTimer::timeout, this, &TerminalItem::applyPendingPtyResize);

    // Defer auto-start briefly during initial split-pane layout settle so ConPTY opens at real width.
    m_startSettleTimer.setSingleShot(true);
    m_startSettleTimer.setInterval(60);
    connect(&m_startSettleTimer, &QTimer::timeout, this, &TerminalItem::runDeferredAutoStart);

    // Apply GPU preview scaling during wheel gestures and reflow crisp atlas glyphs after 90 ms idle.
    m_zoomSettleTimer.setSingleShot(true);
    m_zoomSettleTimer.setInterval(90);
    connect(&m_zoomSettleTimer, &QTimer::timeout, this, &TerminalItem::applySettledZoom);

    // Cursor blink timer runs exclusively while the terminal is focused and visible.
    m_cursorTimer.setInterval(530);
    connect(&m_cursorTimer, &QTimer::timeout, this, &TerminalItem::toggleCursorBlink);
}

TerminalItem::~TerminalItem() { stopShell(); }

void TerminalItem::componentComplete()
{
    QQuickItem::componentComplete();
    updateGridDimensions(true);
    if (m_autoStart && !m_startedOnce) {
        if (width() > 1.0 && m_cols >= 50) {
            startShell(m_workingDir, m_shellCommand);
        } else {
            m_pendingAutoStart = true;
            m_startSettleTimer.start();
        }
    }
}

void TerminalItem::runDeferredAutoStart()
{
    if (!m_pendingAutoStart || m_startedOnce) return;
    m_pendingAutoStart = false;
    startShell(m_workingDir, m_shellCommand);
}

void TerminalItem::recomputeEffectiveFontSize()
{
    m_effectiveFontSize = std::clamp(
        static_cast<int>(std::lround(m_fontSize * m_settledZoomScale)),
        8,
        48);
}

void TerminalItem::recomputeCellMetrics()
{
    const qreal dpr = window()
        ? std::max<qreal>(1.0, window()->effectiveDevicePixelRatio())
        : std::max<qreal>(1.0, QGuiApplication::primaryScreen()
                                   ? QGuiApplication::primaryScreen()->devicePixelRatio()
                                   : 1.0);
    QFont font(m_fontFamily);
    font.setPixelSize(std::max(8, static_cast<int>(std::lround(m_effectiveFontSize * dpr))));
    font.setWeight(static_cast<QFont::Weight>(m_fontWeight));
    font.setHintingPreference(QFont::PreferFullHinting);
    font.setStyleStrategy(static_cast<QFont::StyleStrategy>(QFont::PreferAntialias | QFont::NoSubpixelAntialias));
    QFontMetricsF fm(font);

    // Snap cell metrics to integer physical pixels so glyphs map 1:1 without fractional blur.
    const qreal physCellW = std::max<qreal>(6.0, std::ceil(fm.horizontalAdvance(QLatin1Char('M'))));
    const qreal physCellH = std::max<qreal>(12.0, std::ceil(fm.height() * 1.18));
    const qreal physBase = std::round(fm.ascent() + (physCellH - fm.height()) * 0.5);

    m_cellW = physCellW / dpr;
    m_cellH = physCellH / dpr;
    m_baseline = physBase / dpr;
    m_padX = std::round(12.0 * dpr) / dpr;
    m_padY = std::round(8.0 * dpr) / dpr;
}

void TerminalItem::applyFontMetricsChange() { recomputeCellMetrics(); updateGridDimensions(false); update(); }

void TerminalItem::setFontSize(int px)
{
    px = std::clamp(px, 10, 28);
    if (m_fontSize != px) {
        m_fontSize = px;
        recomputeEffectiveFontSize();
        applyFontMetricsChange();
        emit fontSizeChanged();
    }
}

void TerminalItem::setZoomScale(double scale)
{
    const double clamped = std::clamp(scale, 0.5, 3.0);
    if (std::abs(m_zoomScale - clamped) < 0.001) {
        return;
    }
    m_zoomScale = clamped;
    m_zoomSettleTimer.start();
    update();
    emit zoomScaleChanged();
}

void TerminalItem::applySettledZoom()
{
    if (std::abs(m_settledZoomScale - m_zoomScale) < 0.001) {
        return;
    }
    m_settledZoomScale = m_zoomScale;
    recomputeEffectiveFontSize();
    applyFontMetricsChange();
}

void TerminalItem::setFontFamily(const QString &family)
{
    const QString resolved = resolveMonoFont(family);
    if (m_fontFamily != resolved) {
        m_fontFamily = resolved;
        registerFontFallbacks(m_fontFamily);
        applyFontMetricsChange();
        emit fontFamilyChanged();
    }
}

void TerminalItem::setFontWeight(int weight)
{
    weight = std::clamp(weight, static_cast<int>(QFont::Thin), static_cast<int>(QFont::Black));
    if (m_fontWeight != weight) { m_fontWeight = weight; applyFontMetricsChange(); emit fontWeightChanged(); }
}

void TerminalItem::setCursorShape(const QString &shape) { if (m_cursorShape != shape) { m_cursorShape = shape; update(); emit cursorShapeChanged(); } }
void TerminalItem::setWorkingDirectory(const QString &dir) { if (m_workingDir != dir) { m_workingDir = dir; emit workingDirectoryChanged(); } }
void TerminalItem::setShellCommand(const QString &cmd) { if (m_shellCommand != cmd) { m_shellCommand = cmd; emit shellCommandChanged(); } }
void TerminalItem::setAutoStart(bool v) { if (m_autoStart != v) { m_autoStart = v; emit autoStartChanged(); } }
void TerminalItem::setDefaultForeground(const QColor &c)
{
    if (m_defaultFg != c) {
        m_defaultFg = c;
        syncBufferDefaultColors();
        update();
        emit colorsChanged();
    }
}

void TerminalItem::setSurfaceColor(const QColor &c)
{
    if (m_surfaceColor != c) {
        m_surfaceColor = c;
        syncBufferDefaultColors();
        update();
        emit colorsChanged();
    }
}

void TerminalItem::syncBufferDefaultColors()
{
    if (!m_buffer) return;
    const uint32_t fgRgb = (static_cast<uint32_t>(m_defaultFg.red()) << 16)
                         | (static_cast<uint32_t>(m_defaultFg.green()) << 8)
                         | static_cast<uint32_t>(m_defaultFg.blue());
    const uint32_t bgRgb = (static_cast<uint32_t>(m_surfaceColor.red()) << 16)
                         | (static_cast<uint32_t>(m_surfaceColor.green()) << 8)
                         | static_cast<uint32_t>(m_surfaceColor.blue());
    m_buffer->setDefaultColors(fgRgb, bgRgb);
}

void TerminalItem::setCursorColor(const QColor &c) { if (m_cursorColor != c) { m_cursorColor = c; update(); emit colorsChanged(); } }
int TerminalItem::scrollOffset() const { return m_buffer ? m_buffer->scrollOffset() : 0; }

void TerminalItem::startShell(const QString &workingDir, const QString &command)
{
    m_pendingAutoStart = false;
    m_startSettleTimer.stop();
    m_startedOnce = true;
    if (!workingDir.isEmpty()) m_workingDir = workingDir;
    if (!command.isEmpty()) m_shellCommand = command;
    updateGridDimensions(true);

    // Avoid starting ConPTY narrower than 50 columns so PowerShell PSReadLine initializes cleanly.
    const int ptyCols = (m_cols < 50) ? std::max(80, m_cols) : m_cols;
    const int ptyRows = (height() <= 1.0 || m_rows < 6) ? std::max(24, m_rows) : m_rows;
    if (ptyCols != m_cols || ptyRows != m_rows) {
        m_buffer->resize(ptyCols, ptyRows);
    }

    const bool ok = m_pty->start(
        m_shellCommand, m_workingDir, ptyCols, ptyRows,
        [this](const char *data, size_t len) {
            m_buffer->feed(data, len);
            scheduleFrameFlush();
        },
        [this](int exitCode) {
            QMetaObject::invokeMethod(this, [this, exitCode]() {
                if (m_running) {
                    m_running = false;
                    emit runningChanged();
                }
                emit processExited(exitCode);
                const QByteArray notice =
                    QStringLiteral("\r\n\x1b[90m[Process exited with code %1]\x1b[0m\r\n").arg(exitCode).toUtf8();
                m_buffer->feed(notice.constData(), static_cast<size_t>(notice.size()));
                update();
            }, Qt::QueuedConnection);
        });

    if (ok && (ptyCols != m_cols || ptyRows != m_rows) && width() > 1.0 && height() > 1.0) {
        m_buffer->resize(m_cols, m_rows);
        m_ptyResizePending = true;
        m_resizeDebounce.start(350);
    }

    if (m_running != ok) {
        m_running = ok;
        emit runningChanged();
    }
    update();
}

void TerminalItem::stopShell()
{
    if (m_pty) m_pty->stop();
    if (m_running) {
        m_running = false;
        emit runningChanged();
    }
}

void TerminalItem::sendText(const QString &text)
{
    if (text.isEmpty()) return;
    m_buffer->resetScrollOffset();
    emit scrollOffsetChanged();
    sendRawBytes(text.toUtf8());
}

void TerminalItem::scheduleFrameFlush()
{
    if (!m_frameDirty.exchange(true, std::memory_order_acq_rel)) {
        QMetaObject::invokeMethod(this, [this]() {
            if (!m_frameTimer.isActive()) {
                m_frameTimer.start();
            }
        }, Qt::QueuedConnection);
    }
}

void TerminalItem::updateCursorTimerState()
{
    if (hasActiveFocus() && isVisible()) {
        if (!m_cursorTimer.isActive()) {
            m_cursorTimer.start();
        }
    } else {
        m_cursorTimer.stop();
        m_cursorBlinkOn = true;
    }
}

void TerminalItem::sendRawBytes(const QByteArray &bytes)
{
    if (bytes.isEmpty()) return;
    m_cursorBlinkOn = true;
    if (hasActiveFocus() && isVisible()) {
        m_cursorTimer.start();
    }
    if (m_pty && m_pty->isRunning()) m_pty->write(bytes.constData(), static_cast<size_t>(bytes.size()));
}

void TerminalItem::copySelection()
{
    if (!hasSelection()) return;
    const QString text = m_buffer->extractText(m_selStart.x(), m_selStart.y(), m_selEnd.x(), m_selEnd.y());
    if (!text.isEmpty()) {
        if (auto *cb = QGuiApplication::clipboard()) cb->setText(text);
    }
}

void TerminalItem::pasteClipboard()
{
    auto *cb = QGuiApplication::clipboard();
    if (!cb) return;
    QString text = cb->text();
    if (text.isEmpty()) return;
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\r"));
    text.replace(QStringLiteral("\n"), QStringLiteral("\r"));
    m_buffer->resetScrollOffset();
    emit scrollOffsetChanged();

    const QByteArray utf8 = text.toUtf8();
    if (m_buffer->bracketedPaste()) {
        QByteArray wrapped;
        wrapped.reserve(utf8.size() + 16);
        wrapped.append("\x1b[200~").append(utf8).append("\x1b[201~");
        sendRawBytes(wrapped);
    } else {
        sendRawBytes(utf8);
    }
}

void TerminalItem::clearScreen()
{
    m_buffer->clearScreenAndScrollback();
    clearSelection();
    emit scrollOffsetChanged();
    if (m_pty && m_pty->isRunning()) sendRawBytes(QByteArray("\x0c", 1));
    update();
}

void TerminalItem::focusTerminal()
{
    forceActiveFocus(Qt::MouseFocusReason);
    m_cursorBlinkOn = true;
    updateCursorTimerState();
    update();
}

QString TerminalItem::readScreenText() const { return m_buffer ? m_buffer->extractText(0, 0, m_cols - 1, m_rows - 1) : QString(); }

void TerminalItem::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        updateGridDimensions(false);
        if (m_pendingAutoStart && !m_startedOnce && width() > 1.0 && m_cols >= 50) {
            m_pendingAutoStart = false;
            m_startSettleTimer.stop();
            startShell(m_workingDir, m_shellCommand);
        }
        update();
    }
}

void TerminalItem::updateGridDimensions(bool immediatePty)
{
    if (width() <= 1.0 || height() <= 1.0) return;

    const qreal availW = std::max<qreal>(m_cellW * 4, width() - m_padX * 2.0);
    const qreal availH = std::max<qreal>(m_cellH * 2, height() - m_padY * 2.0);
    const int newCols = std::clamp(static_cast<int>(std::floor(availW / m_cellW)), 10, 400);
    const int newRows = std::clamp(static_cast<int>(std::floor(availH / m_cellH)), 3, 200);
    if (newCols == m_cols && newRows == m_rows) return;

    m_cols = newCols;
    m_rows = newRows;
    m_buffer->resize(m_cols, m_rows);
    clearSelection();
    emit gridSizeChanged();

    if (immediatePty) {
        m_ptyResizePending = false;
        m_resizeDebounce.stop();
        if (m_pty && m_pty->isRunning()) m_pty->resize(m_cols, m_rows);
    } else {
        m_ptyResizePending = true;
        m_resizeDebounce.start(30);
    }
}

void TerminalItem::applyPendingPtyResize()
{
    if (!m_ptyResizePending) return;
    m_ptyResizePending = false;
    if (m_pty && m_pty->isRunning()) m_pty->resize(m_cols, m_rows);
}

void TerminalItem::flushPendingFrame()
{
    if (!m_frameDirty.exchange(false, std::memory_order_acq_rel)) return;
    const QString nextTitle = m_buffer->cachedTitle();
    if (!nextTitle.isEmpty() && nextTitle != m_title) {
        m_title = nextTitle;
        emit titleChanged();
    }
    update();
}

void TerminalItem::toggleCursorBlink()
{
    if (!hasActiveFocus() || !isVisible()) {
        m_cursorTimer.stop();
        m_cursorBlinkOn = true;
        return;
    }
    m_cursorBlinkOn = !m_cursorBlinkOn;
    update();
}

bool TerminalItem::event(QEvent *ev)
{
    // Intercept Tab and Shift+Tab before Qt Quick focus traversal steals shell completion.
    if (ev->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(ev);
        if (ke->key() == Qt::Key_Tab || ke->key() == Qt::Key_Backtab) {
            keyPressEvent(ke);
            return true;
        }
    }
    return QQuickItem::event(ev);
}

void TerminalItem::keyPressEvent(QKeyEvent *ev)
{
    const int key = ev->key();
    const Qt::KeyboardModifiers mods = ev->modifiers();
    const bool ctrl = (mods & Qt::ControlModifier) != 0;
    const bool alt = (mods & Qt::AltModifier) != 0;
    const bool shift = (mods & Qt::ShiftModifier) != 0;

    if (key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt ||
        key == Qt::Key_Meta || key == Qt::Key_CapsLock || key == Qt::Key_NumLock) {
        ev->ignore();
        return;
    }

    if (ctrl && shift && (key == Qt::Key_C || key == Qt::Key_V)) {
        if (key == Qt::Key_C) copySelection();
        else pasteClipboard();
        ev->accept();
        return;
    }
    // Ctrl+C copies when a selection is active; otherwise it sends SIGINT (\x03) to the PTY.
    if (ctrl && !shift && !alt && key == Qt::Key_C && hasSelection()) {
        copySelection();
        clearSelection();
        update();
        ev->accept();
        return;
    }

    if (shift && !ctrl && !alt && (key == Qt::Key_PageUp || key == Qt::Key_PageDown)) {
        const int page = std::max(1, m_rows - 2);
        m_buffer->scrollLines(key == Qt::Key_PageUp ? page : -page);
        emit scrollOffsetChanged();
        update();
        ev->accept();
        return;
    }

    if (m_buffer->scrollOffset() > 0) {
        m_buffer->resetScrollOffset();
        emit scrollOffsetChanged();
    }
    if (hasSelection()) {
        clearSelection();
        update();
    }

    // Let window-level zoom shortcuts (Ctrl+=, Ctrl++, Ctrl+-, Ctrl+0) bubble up.
    if (ctrl && !alt && !shift &&
        (key == Qt::Key_Plus || key == Qt::Key_Equal || key == Qt::Key_Minus || key == Qt::Key_0)) {
        ev->ignore();
        return;
    }

    // On primary screen at a shell prompt, preserve visible lines in scrollback before Ctrl+L clears.
    if (ctrl && !shift && !alt && key == Qt::Key_L &&
        !m_buffer->altScreenActive() && !m_buffer->mouseTrackingEnabled()) {
        static constexpr char kScrollClear[] = "\x1b[22J";
        m_buffer->feed(kScrollClear, sizeof(kScrollClear) - 1);
    }

    const QByteArray seq = encodeKeySequence(key, mods, ev->text(), m_buffer->appCursorKeys());
    if (!seq.isEmpty()) {
        sendRawBytes(seq);
        ev->accept();
    } else {
        ev->ignore();
    }
}

void TerminalItem::inputMethodEvent(QInputMethodEvent *ev)
{
    m_preeditText = ev->preeditString();
    const QString commit = ev->commitString();
    if (!commit.isEmpty()) {
        m_preeditText.clear();
        sendText(commit);
    }
    update();
    ev->accept();
}

QVariant TerminalItem::inputMethodQuery(Qt::InputMethodQuery query) const
{
    if (query == Qt::ImEnabled) return true;
    if (query == Qt::ImCursorRectangle) {
        int curCol = 0;
        int curRow = 0;
        m_buffer->cursorPosition(curCol, curRow);
        return QRectF(m_padX + curCol * m_cellW, m_padY + curRow * m_cellH, m_cellW, m_cellH);
    }
    if (query == Qt::ImFont) {
        QFont f(m_fontFamily);
        f.setPixelSize(m_effectiveFontSize);
        return f;
    }
    return QQuickItem::inputMethodQuery(query);
}

QPoint TerminalItem::pixelToCell(const QPointF &pos) const
{
    const int col = std::clamp(static_cast<int>(std::floor((pos.x() - m_padX) / m_cellW)), 0, m_cols - 1);
    const int row = std::clamp(static_cast<int>(std::floor((pos.y() - m_padY) / m_cellH)), 0, m_rows - 1);
    return QPoint(col, row);
}

bool TerminalItem::hasSelection() const { return m_hasSelection && m_selStart != m_selEnd; }

void TerminalItem::clearSelection()
{
    m_selecting = m_hasSelection = false;
    m_selStart = m_selEnd = QPoint(-1, -1);
}

void TerminalItem::sendMouseEvent(int buttonCode, int col, int row, bool pressed)
{
    if (m_buffer->mouseSgrMode()) {
        sendRawBytes(QStringLiteral("\x1b[<%1;%2;%3%4")
                         .arg(buttonCode)
                         .arg(col + 1)
                         .arg(row + 1)
                         .arg(pressed ? QLatin1Char('M') : QLatin1Char('m'))
                         .toLatin1());
        return;
    }
    // X10 / normal mouse encoding fallback (1-based coordinates + 32, clamped to single byte).
    const int cb = pressed ? (32 + buttonCode) : (32 + 3);
    const int cx = 32 + std::clamp(col + 1, 1, 223);
    const int cy = 32 + std::clamp(row + 1, 1, 223);
    QByteArray pkt(6, '\0');
    pkt[0] = '\x1b';
    pkt[1] = '[';
    pkt[2] = 'M';
    pkt[3] = static_cast<char>(cb);
    pkt[4] = static_cast<char>(cx);
    pkt[5] = static_cast<char>(cy);
    sendRawBytes(pkt);
}

void TerminalItem::mousePressEvent(QMouseEvent *ev)
{
    forceActiveFocus(Qt::MouseFocusReason);
    const QPoint cell = pixelToCell(ev->position());
    const bool shift = (ev->modifiers() & Qt::ShiftModifier) != 0;
    const bool trackMouse = m_buffer->mouseTrackingEnabled() && !shift;

    if (ev->button() == Qt::RightButton) {
        if (trackMouse && m_buffer->mouseMotionTracking()) {
            m_motionTrackingButton = 2;
            m_lastMotionCell = cell;
            sendMouseEvent(2, cell.x(), cell.y(), true);
        } else if (hasSelection()) {
            copySelection();
            clearSelection();
            update();
        } else {
            pasteClipboard();
        }
        ev->accept();
        return;
    }
    if (ev->button() == Qt::MiddleButton) {
        if (trackMouse) {
            if (m_buffer->mouseMotionTracking()) {
                m_motionTrackingButton = 1;
                m_lastMotionCell = cell;
            }
            sendMouseEvent(1, cell.x(), cell.y(), true);
        } else {
            pasteClipboard();
        }
        ev->accept();
        return;
    }
    if (ev->button() == Qt::LeftButton) {
        if (trackMouse) {
            if (m_buffer->mouseMotionTracking()) {
                m_motionTrackingButton = 0;
                m_lastMotionCell = cell;
                m_clickTrackingPress = false;
                m_pressSwitchedToSelect = false;
                sendMouseEvent(0, cell.x(), cell.y(), true);
            } else {
                // Click-only tracking (?1000h): forward press, and switch to local selection on >=2 cell drag.
                m_clickTrackingPress = true;
                m_pressSwitchedToSelect = false;
                m_pressStartCell = cell;
                sendMouseEvent(0, cell.x(), cell.y(), true);
            }
        } else {
            m_clickTrackingPress = false;
            m_pressSwitchedToSelect = false;
            m_motionTrackingButton = -1;
            m_selecting = true;
            m_hasSelection = false;
            m_selStart = m_selEnd = cell;
            update();
        }
        ev->accept();
        return;
    }
    QQuickItem::mousePressEvent(ev);
}

void TerminalItem::mouseMoveEvent(QMouseEvent *ev)
{
    const QPoint cell = pixelToCell(ev->position());

    if (m_motionTrackingButton >= 0 && m_buffer->mouseMotionTracking() &&
        !(ev->modifiers() & Qt::ShiftModifier)) {
        if (cell != m_lastMotionCell) {
            m_lastMotionCell = cell;
            sendMouseEvent(32 + m_motionTrackingButton, cell.x(), cell.y(), true);
        }
        ev->accept();
        return;
    }

    if (m_clickTrackingPress && !m_pressSwitchedToSelect && (ev->buttons() & Qt::LeftButton)) {
        const int dist = std::abs(cell.x() - m_pressStartCell.x()) + std::abs(cell.y() - m_pressStartCell.y());
        if (dist >= 2) {
            // Release the click cleanly at the press origin before taking over for local text selection.
            sendMouseEvent(0, m_pressStartCell.x(), m_pressStartCell.y(), false);
            m_pressSwitchedToSelect = true;
            m_selecting = true;
            m_selStart = m_pressStartCell;
            m_selEnd = cell;
            m_hasSelection = true;
            update();
        }
        ev->accept();
        return;
    }

    if (m_selecting && (ev->buttons() & Qt::LeftButton)) {
        if (cell != m_selEnd) {
            m_selEnd = cell;
            m_hasSelection = (m_selStart != m_selEnd);
            update();
        }
        ev->accept();
        return;
    }
    QQuickItem::mouseMoveEvent(ev);
}

void TerminalItem::mouseReleaseEvent(QMouseEvent *ev)
{
    const QPoint cell = pixelToCell(ev->position());

    if (m_motionTrackingButton >= 0) {
        const int btn = m_motionTrackingButton;
        m_motionTrackingButton = -1;
        sendMouseEvent(btn, cell.x(), cell.y(), false);
        ev->accept();
        return;
    }

    if (ev->button() == Qt::MiddleButton && m_buffer->mouseTrackingEnabled() &&
        !(ev->modifiers() & Qt::ShiftModifier)) {
        sendMouseEvent(1, cell.x(), cell.y(), false);
        ev->accept();
        return;
    }

    if (ev->button() == Qt::LeftButton) {
        if (m_pressSwitchedToSelect) {
            m_selecting = false;
            m_clickTrackingPress = false;
            m_pressSwitchedToSelect = false;
        } else if (m_clickTrackingPress) {
            m_clickTrackingPress = false;
            sendMouseEvent(0, cell.x(), cell.y(), false);
        } else {
            m_selecting = false;
        }
        ev->accept();
        return;
    }
    QQuickItem::mouseReleaseEvent(ev);
}

void TerminalItem::mouseDoubleClickEvent(QMouseEvent *ev)
{
    if (ev->button() == Qt::LeftButton) {
        const bool shift = (ev->modifiers() & Qt::ShiftModifier) != 0;
        if (!shift && m_buffer->mouseMotionTracking()) {
            const QPoint cell = pixelToCell(ev->position());
            sendMouseEvent(0, cell.x(), cell.y(), true);
            ev->accept();
            return;
        }
        const QPoint cell = pixelToCell(ev->position());
        int c0 = cell.x(), c1 = cell.x();
        m_buffer->wordBoundsAt(cell.x(), cell.y(), c0, c1);
        m_clickTrackingPress = false;
        m_pressSwitchedToSelect = false;
        m_selecting = false;
        m_hasSelection = true;
        m_selStart = QPoint(c0, cell.y());
        m_selEnd = QPoint(c1, cell.y());
        update();
        ev->accept();
        return;
    }
    QQuickItem::mouseDoubleClickEvent(ev);
}

void TerminalItem::wheelEvent(QWheelEvent *ev)
{
    const int dy = ev->angleDelta().y();
    if (dy == 0) { ev->ignore(); return; }

    const bool shift = (ev->modifiers() & Qt::ShiftModifier) != 0;

    // Forward wheel events whenever mouse tracking is active (primary or alt screen) unless Shift overrides.
    if (m_buffer->mouseTrackingEnabled() && !shift) {
        const QPoint cell = pixelToCell(ev->position());
        sendMouseEvent(dy > 0 ? 64 : 65, cell.x(), cell.y(), true);
        ev->accept();
        return;
    }

    if (m_buffer->altScreenActive() && !shift) {
        const QByteArray arrow = (dy > 0)
            ? (m_buffer->appCursorKeys() ? QByteArray("\x1bOA") : QByteArray("\x1b[A"))
            : (m_buffer->appCursorKeys() ? QByteArray("\x1bOB") : QByteArray("\x1b[B"));
        for (int i = 0; i < 3; ++i) sendRawBytes(arrow);
        ev->accept();
        return;
    }

    m_buffer->scrollLines(dy > 0 ? 3 : -3);
    emit scrollOffsetChanged();
    update();
    ev->accept();
}

void TerminalItem::focusInEvent(QFocusEvent *ev)
{
    QQuickItem::focusInEvent(ev);
    m_cursorBlinkOn = true;
    updateCursorTimerState();
    update();
}

void TerminalItem::focusOutEvent(QFocusEvent *ev)
{
    QQuickItem::focusOutEvent(ev);
    m_cursorBlinkOn = true;
    updateCursorTimerState();
    update();
}

void TerminalItem::itemChange(ItemChange change, const ItemChangeData &value)
{
    QQuickItem::itemChange(change, value);
    if (change == ItemVisibleHasChanged) {
        updateCursorTimerState();
    }
}

QSGNode *TerminalItem::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *)
{
    auto *root = static_cast<TerminalSGNode *>(oldNode);
    if (!root) root = new TerminalSGNode();
    QQuickWindow *win = window();
    if (!win) return root;

    const qreal dpr = std::max<qreal>(1.0, win->effectiveDevicePixelRatio());
    m_buffer->setCellPixelSize(
        static_cast<int>(std::lround(m_cellW * dpr)),
        static_cast<int>(std::lround(m_cellH * dpr)));
    m_buffer->consumeRenderSnapshot(m_renderSnap);

    const qreal previewScale = (m_settledZoomScale > 0.001)
        ? (m_zoomScale / m_settledZoomScale)
        : 1.0;

    TerminalFrameState frame{
        m_fontFamily, m_effectiveFontSize, m_fontWeight,
        m_cellW, m_cellH, m_baseline, m_padX, m_padY,
        width(), height(),
        m_defaultFg, m_cursorColor, m_cursorShape,
        hasActiveFocus(), m_cursorBlinkOn,
        hasSelection(), m_selStart, m_selEnd,
        m_preeditText,
        m_surfaceColor,
        previewScale
    };
    root->syncFrame(win, m_renderSnap, frame);
    return root;
}
