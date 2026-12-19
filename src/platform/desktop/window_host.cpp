#include "platform/desktop/window_host.h"

#include "platform/desktop/window_backdrop.h"

#include <QCoreApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QScreen>
#include <QWheelEvent>

namespace castor::platform {

namespace {

constexpr int kWheelDeltaStep = 120;
constexpr qint64 kZoomIdleResetMs = 300;
constexpr int kOffscreenCoordThreshold = -2000;

} // namespace

WindowHost::WindowHost(QObject *parent) : QObject(parent) {
    updateMemoryStats();

    // Coalesce high-frequency Ctrl+Wheel zoom steps into one layout update per frame.
    m_zoomCoalesceTimer.setSingleShot(true);
    m_zoomCoalesceTimer.setInterval(16);
    connect(&m_zoomCoalesceTimer, &QTimer::timeout, this, [this]() {
        const int steps = m_pendingZoomSteps;
        const QPointF pos = m_pendingZoomPos;
        m_pendingZoomSteps = 0;
        if (steps != 0) {
            emit scopedWheelZoomRequested(steps, pos.x(), pos.y());
            emit zoomRequested(steps);
        }
    });
}

WindowHost::~WindowHost() { detachWindow(); }

void WindowHost::detachWindow() {
    m_zoomCoalesceTimer.stop();
    m_pendingZoomSteps = 0;
    m_zoomAngleAccum = 0;

    if (m_window) {
        m_window->removeEventFilter(this);
        m_window = nullptr;
    }
    if (auto *app = QCoreApplication::instance()) {
        app->removeNativeEventFilter(this);
    }
    m_nativeHandle = 0;
}

void WindowHost::attachWindow(QQuickWindow *window) {
    if (!window) {
        return;
    }
    detachWindow();
    m_window = window;

    // Center non-offscreen windows on the single primary monitor.
    if (window->x() >= kOffscreenCoordThreshold) {
        if (QScreen *scr = QGuiApplication::primaryScreen()) {
            const QRect avail = scr->availableGeometry();
            const int initW = qMin(1440, qMax(1020, qRound(avail.width() * 0.86)));
            const int initH = qMin(880, qMax(640, qRound(avail.height() * 0.86)));
            const int cx = avail.x() + (avail.width() - initW) / 2;
            const int cy = avail.y() + (avail.height() - initH) / 2;
            window->setGeometry(cx, cy, initW, initH);
        }
    }

    m_nativeHandle = static_cast<std::uintptr_t>(window->winId());

    if (auto *app = QCoreApplication::instance()) {
        app->installNativeEventFilter(this);
    }
    window->installEventFilter(this);

    connect(window, &QWindow::windowStateChanged, this, &WindowHost::syncMaximizedState);
    connect(window, &QWindow::activeChanged, this, [this]() {
        if (!m_window) {
            return;
        }
        setWindowActiveState(m_window->isActive());
    });

    attachNativeWindow();
    syncMaximizedState();
    updateMemoryStats();
}

void WindowHost::setDarkMode(bool dark) {
    if (m_darkMode == dark) {
        return;
    }
    m_darkMode = dark;
    applyWindowBackdrop(m_nativeHandle, m_darkMode, m_maximized, m_windowActive);
    emit darkModeChanged();
}

void WindowHost::setWindowActiveState(bool active) {
    if (!active) {
        m_zoomAngleAccum = 0;
    }
    if (m_windowActive == active) {
        return;
    }
    m_windowActive = active;
    updateWindowBorderColor(m_nativeHandle, m_darkMode, m_windowActive);
    emit windowActiveChanged();
}

void WindowHost::closeWindow() {
    if (m_window) {
        m_window->close();
    }
}

void WindowHost::startSystemMove() {
    if (m_window) {
        m_window->startSystemMove();
    }
}

bool WindowHost::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_window && event) {
        if (event->type() == QEvent::KeyRelease) {
            auto *ke = static_cast<QKeyEvent *>(event);
            if (ke->key() == Qt::Key_Control) {
                m_zoomAngleAccum = 0;
            }
        } else if (event->type() == QEvent::Wheel) {
            auto *we = static_cast<QWheelEvent *>(event);
            if (!(we->modifiers() & Qt::ControlModifier)) {
                m_zoomAngleAccum = 0;
            } else {
                const int dy = we->angleDelta().y();
                if (dy != 0) {
                    if (!m_zoomLastEventTimer.isValid() ||
                        m_zoomLastEventTimer.elapsed() > kZoomIdleResetMs) {
                        m_zoomAngleAccum = 0;
                    }
                    m_zoomLastEventTimer.restart();
                    m_zoomAngleAccum += dy;
                    const int steps = m_zoomAngleAccum / kWheelDeltaStep;
                    m_zoomAngleAccum %= kWheelDeltaStep;
                    if (steps != 0) {
                        m_pendingZoomSteps += steps;
                        m_pendingZoomPos = we->position();
                        if (!m_zoomCoalesceTimer.isActive()) {
                            m_zoomCoalesceTimer.start();
                        }
                    }
                    we->accept();
                    return true;
                }
            }
        }
    }
    return QObject::eventFilter(watched, event);
}

void WindowHost::updateMemoryStats() {
    samplePrivateWorkingSetMb();
    emit memoryTextChanged();
}

} // namespace castor::platform
