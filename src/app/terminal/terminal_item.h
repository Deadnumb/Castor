#pragma once

#include "platform/pty/pty_process.h"
#include "runtime_terminal_transport.h"
#include "terminal_buffer.h"

#include <QColor>
#include <QFont>
#include <QQuickItem>
#include <QTimer>
#include <QtQml/qqmlregistration.h>
#include <atomic>
#include <memory>

/**
 * Interactive QQuickItem terminal controller.
 *
 * Manages PTY process lifecycle, debounced ConPTY resizes, 120 Hz VSync frame
 * coalescing, keyboard/SGR-mouse/IME/selection input, and delegates scene-graph
 * geometry and glyph-atlas rendering to TerminalSGNode in updatePaintNode().
 *
 * Threading:
 * - PTY output callbacks run on the ConPTY reader thread, feed m_buffer under
 *   its internal lock, and set m_frameDirty (release/acq_rel) for the GUI timer.
 * - All QQuickItem methods, input handlers, and timers execute on the GUI thread.
 * - updatePaintNode() executes on the Qt Quick render thread during sync.
 */
class TerminalItem : public QQuickItem {
    Q_OBJECT
    QML_NAMED_ELEMENT(CastorTerminal)
    Q_PROPERTY(QString title READ title NOTIFY titleChanged)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(int rows READ rows NOTIFY gridSizeChanged)
    Q_PROPERTY(int cols READ cols NOTIFY gridSizeChanged)
    Q_PROPERTY(int fontSize READ fontSize WRITE setFontSize NOTIFY fontSizeChanged)
    Q_PROPERTY(double zoomScale READ zoomScale WRITE setZoomScale NOTIFY zoomScaleChanged)
    Q_PROPERTY(double terminalScale READ zoomScale WRITE setZoomScale NOTIFY zoomScaleChanged)
    Q_PROPERTY(QString fontFamily READ fontFamily WRITE setFontFamily NOTIFY fontFamilyChanged)
    Q_PROPERTY(int fontWeight READ fontWeight WRITE setFontWeight NOTIFY fontWeightChanged)
    Q_PROPERTY(QString cursorShape READ cursorShape WRITE setCursorShape NOTIFY cursorShapeChanged)
    Q_PROPERTY(QString workingDirectory READ workingDirectory WRITE setWorkingDirectory NOTIFY workingDirectoryChanged)
    Q_PROPERTY(QString shellCommand READ shellCommand WRITE setShellCommand NOTIFY shellCommandChanged)
    Q_PROPERTY(bool autoStart READ autoStart WRITE setAutoStart NOTIFY autoStartChanged)
    Q_PROPERTY(QColor defaultForeground READ defaultForeground WRITE setDefaultForeground NOTIFY colorsChanged)
    Q_PROPERTY(QColor surfaceColor READ surfaceColor WRITE setSurfaceColor NOTIFY colorsChanged)
    Q_PROPERTY(QColor cursorColor READ cursorColor WRITE setCursorColor NOTIFY colorsChanged)
    Q_PROPERTY(int scrollOffset READ scrollOffset NOTIFY scrollOffsetChanged)
    Q_PROPERTY(QString runtimeSessionId READ runtimeSessionId WRITE setRuntimeSessionId NOTIFY runtimeSessionIdChanged)
    Q_PROPERTY(bool useRuntimeBackend READ useRuntimeBackend WRITE setUseRuntimeBackend NOTIFY useRuntimeBackendChanged)

public:
    explicit TerminalItem(QQuickItem *parent = nullptr);
    ~TerminalItem() override;

    QString title() const { return m_title; }
    bool running() const { return m_running; }
    int rows() const { return m_rows; }
    int cols() const { return m_cols; }

    int fontSize() const { return m_fontSize; }
    void setFontSize(int px);

    double zoomScale() const { return m_zoomScale; }
    void setZoomScale(double scale);

    QString fontFamily() const { return m_fontFamily; }
    void setFontFamily(const QString &family);

    int fontWeight() const { return m_fontWeight; }
    void setFontWeight(int weight);

    QString cursorShape() const { return m_cursorShape; }
    void setCursorShape(const QString &shape);

    QString workingDirectory() const { return m_workingDir; }
    void setWorkingDirectory(const QString &dir);

    QString shellCommand() const { return m_shellCommand; }
    void setShellCommand(const QString &cmd);

    bool autoStart() const { return m_autoStart; }
    void setAutoStart(bool v);

    QColor defaultForeground() const { return m_defaultFg; }
    void setDefaultForeground(const QColor &c);

    QColor surfaceColor() const { return m_surfaceColor; }
    void setSurfaceColor(const QColor &c);

    QColor cursorColor() const { return m_cursorColor; }
    void setCursorColor(const QColor &c);

    int scrollOffset() const;

    QString runtimeSessionId() const { return m_runtimeSessionId; }
    void setRuntimeSessionId(const QString &id);
    bool useRuntimeBackend() const { return m_useRuntimeBackend; }
    void setUseRuntimeBackend(bool on);

    // Unbinds the pane from castor-runtime without killing the remote shell,
    // letting the alive pool keep accumulating output while unmounted.
    Q_INVOKABLE void detachSession();

    Q_INVOKABLE void startShell(const QString &workingDir = QString(), const QString &command = QString());
    Q_INVOKABLE void stopShell();
    Q_INVOKABLE void sendText(const QString &text);
    Q_INVOKABLE void copySelection();
    Q_INVOKABLE void pasteClipboard();
    Q_INVOKABLE void clearScreen();
    Q_INVOKABLE void focusTerminal();
    Q_INVOKABLE QString readScreenText() const;

signals:
    void titleChanged();
    void runningChanged();
    void gridSizeChanged();
    void fontSizeChanged();
    void zoomScaleChanged();
    void fontFamilyChanged();
    void fontWeightChanged();
    void cursorShapeChanged();
    void workingDirectoryChanged();
    void shellCommandChanged();
    void autoStartChanged();
    void colorsChanged();
    void scrollOffsetChanged();
    void runtimeSessionIdChanged();
    void useRuntimeBackendChanged();
    void processExited(int exitCode);
    void contextMenuRequested(qreal mouseX, qreal mouseY, bool hasSelection);

protected:
    void componentComplete() override;
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    bool event(QEvent *ev) override;
    void keyPressEvent(QKeyEvent *ev) override;
    void mousePressEvent(QMouseEvent *ev) override;
    void mouseMoveEvent(QMouseEvent *ev) override;
    void mouseReleaseEvent(QMouseEvent *ev) override;
    void mouseDoubleClickEvent(QMouseEvent *ev) override;
    void wheelEvent(QWheelEvent *ev) override;
    void focusInEvent(QFocusEvent *ev) override;
    void focusOutEvent(QFocusEvent *ev) override;
    void itemChange(ItemChange change, const ItemChangeData &value) override;
    void inputMethodEvent(QInputMethodEvent *ev) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;

private slots:
    void flushPendingFrame();
    void applyPendingPtyResize();
    void applySettledZoom();
    void toggleCursorBlink();
    void runDeferredAutoStart();

private:
    // Runtime-backend glue is defined in runtime_terminal_transport.cpp to keep
    // this translation unit inside its line budget.
    void ensureRuntimeTransport();
    bool startRuntimeShell(int ptyCols, int ptyRows);
    void startLocalShell(int ptyCols, int ptyRows);
    bool stopRuntimeSession();
    void runtimeAttachSucceeded(const QString &runtimeId, int streamId, int cols, int rows);
    void runtimeAttachFailed(const QString &reason);

    bool runtimeActive() const { return m_transport && m_runtimeAttached; }
    bool writeRuntimeInput(const QByteArray &bytes)
    {
        if (!runtimeActive()) return false;
        m_transport->writeInput(bytes);
        return true;
    }
    bool resizeRuntime(int cols, int rows)
    {
        if (!runtimeActive()) return false;
        m_transport->resize(cols, rows);
        return true;
    }

    void recomputeEffectiveFontSize();
    void recomputeCellMetrics();
    void applyFontMetricsChange();
    void scheduleFrameFlush();
    void updateCursorTimerState();
    void updateGridDimensions(bool immediatePty);
    void syncBufferDefaultColors();
    void sendRawBytes(const QByteArray &bytes);
    void sendMouseEvent(int buttonCode, int col, int row, bool pressed);
    QPoint pixelToCell(const QPointF &pos) const;
    bool hasSelection() const;
    void clearSelection();

    std::unique_ptr<TerminalBuffer> m_buffer;
    std::unique_ptr<PtyProcess> m_pty;
    std::unique_ptr<RuntimeTerminalTransport> m_transport;

    // Headless alive-pool linkage; empty means the local ConPTY path is used.
    QString m_runtimeSessionId;
    bool m_useRuntimeBackend = false;
    bool m_runtimeAttached = false;
    bool m_runtimeBackendDown = false;

    QString m_title = QStringLiteral("pwsh");
    QString m_workingDir;
    QString m_shellCommand;
    QString m_fontFamily = QStringLiteral("Cascadia Mono");
    int m_fontSize = 13;
    int m_effectiveFontSize = 13;
    double m_zoomScale = 1.0;
    double m_settledZoomScale = 1.0;
    int m_fontWeight = QFont::Normal;
    QString m_cursorShape = QStringLiteral("bar");
    bool m_autoStart = true;
    bool m_running = false;
    bool m_startedOnce = false;
    bool m_pendingAutoStart = false;

    int m_cols = 80;
    int m_rows = 24;
    qreal m_cellW = 8.0;
    qreal m_cellH = 18.0;
    qreal m_baseline = 14.0;
    qreal m_padX = 12.0;
    qreal m_padY = 8.0;

    QColor m_defaultFg = QColor(0xE6, 0xE8, 0xEE);
    QColor m_surfaceColor = QColor(0x13, 0x15, 0x1A);
    QColor m_cursorColor = QColor(0xE6, 0xEA, 0xF2);

    // Viewport selection and mouse-tracking handoff state
    bool m_selecting = false;
    bool m_hasSelection = false;
    QPoint m_selStart{-1, -1};
    QPoint m_selEnd{-1, -1};
    bool m_clickTrackingPress = false;
    bool m_pressSwitchedToSelect = false;
    QPoint m_pressStartCell{-1, -1};
    int m_motionTrackingButton = -1;
    QPoint m_lastMotionCell{-1, -1};

    // Active IME composition text
    QString m_preeditText;

    // Cursor blink, startup settle, zoom settle, and single-shot VSync frame coalescing timers
    bool m_cursorBlinkOn = true;
    std::atomic<bool> m_frameDirty{false};
    QTimer m_frameTimer;
    QTimer m_resizeDebounce;
    QTimer m_cursorTimer;
    QTimer m_startSettleTimer;
    QTimer m_zoomSettleTimer;
    bool m_ptyResizePending = false;
    TermRenderSnapshot m_renderSnap;
};
