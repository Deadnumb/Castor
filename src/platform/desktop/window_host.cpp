#include "platform/desktop/window_host.h"

#include "platform/desktop/window_backdrop.h"

#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QScreen>
#include <QSettings>
#include <QUrl>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace castor::platform {

namespace {

constexpr int kWheelDeltaStep = 120;
constexpr qint64 kZoomIdleResetMs = 300;
constexpr int kOffscreenCoordThreshold = -2000;
constexpr double kDefaultBackgroundOpacity = 0.65;
const char *kBgImageKey = "appearance/backgroundImagePath";
const char *kBgOpacityKey = "appearance/backgroundOpacity";

} // namespace

WindowHost::WindowHost(QObject *parent) : QObject(parent) {
    loadBackgroundPrefs();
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
    detachNativeWindow();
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
    cleanupAfterNativeWindowCreation();
    syncMaximizedState();
    updateMemoryStats();
}

void WindowHost::setDarkMode(bool dark) {
    if (m_darkMode == dark) {
        return;
    }
    m_darkMode = dark;
    const BackdropStyle style = m_pureAcrylic ? BackdropStyle::Acrylic : BackdropStyle::None;
    applyWindowBackdrop(m_nativeHandle, m_darkMode, m_maximized, m_windowActive, style);
    scheduleWindowRepaint();
    emit darkModeChanged();
}

void WindowHost::setPureAcrylic(bool enabled) {
    if (m_pureAcrylic == enabled) {
        return;
    }
    m_pureAcrylic = enabled;
    const BackdropStyle style = m_pureAcrylic ? BackdropStyle::Acrylic : BackdropStyle::None;
    applyWindowBackdrop(m_nativeHandle, m_darkMode, m_maximized, m_windowActive, style);
    refreshWindowBackdropAndFrame(m_nativeHandle, m_darkMode, m_maximized, m_windowActive, style,
                                  false);
    scheduleWindowRepaint();
    emit pureAcrylicChanged();
}

void WindowHost::setWindowActiveState(bool active) {
    if (!active) {
        m_zoomAngleAccum = 0;
    }
    if (m_windowActive == active) {
        return;
    }
    m_windowActive = active;
    updateWindowBorderColor(m_nativeHandle, m_darkMode, m_windowActive, m_maximized);
    emit windowActiveChanged();
}

void WindowHost::scheduleWindowRepaint() {
    if (!m_window) {
        return;
    }
    QTimer::singleShot(0, this, [this]() {
        if (m_window) {
            m_window->requestUpdate();
        }
    });
}

void WindowHost::loadBackgroundPrefs() {
    QSettings settings(QStringLiteral("Castor"), QStringLiteral("Castor"));
    const QString savedPath =
        QDir::cleanPath(settings.value(QLatin1String(kBgImageKey)).toString().trimmed());
    if (!savedPath.isEmpty() && QFileInfo::exists(savedPath)) {
        m_backgroundImagePath = savedPath;
    }
    bool ok = false;
    const double savedOpacity = settings.value(QLatin1String(kBgOpacityKey)).toDouble(&ok);
    if (ok && std::isfinite(savedOpacity)) {
        m_backgroundOpacity = std::clamp(savedOpacity, 0.05, 0.95);
    } else {
        m_backgroundOpacity = kDefaultBackgroundOpacity;
    }
}

QString WindowHost::backgroundImageUrl() const {
    if (m_backgroundImagePath.isEmpty()) {
        return QString();
    }
    return QUrl::fromLocalFile(m_backgroundImagePath).toString();
}

void WindowHost::setBackgroundImagePath(const QString &path) {
    const QString cleaned = path.trimmed().isEmpty() ? QString() : QDir::cleanPath(path.trimmed());
    if (m_backgroundImagePath == cleaned) {
        return;
    }
    m_backgroundImagePath = cleaned;
    QSettings settings(QStringLiteral("Castor"), QStringLiteral("Castor"));
    if (m_backgroundImagePath.isEmpty()) {
        settings.remove(QLatin1String(kBgImageKey));
    } else {
        settings.setValue(QLatin1String(kBgImageKey), m_backgroundImagePath);
    }
    emit backgroundImageChanged();
}

void WindowHost::setBackgroundOpacity(double opacity) {
    if (!std::isfinite(opacity)) {
        return;
    }
    const double clamped = std::clamp(opacity, 0.05, 0.95);
    if (qAbs(m_backgroundOpacity - clamped) < 0.001) {
        return;
    }
    m_backgroundOpacity = clamped;
    QSettings settings(QStringLiteral("Castor"), QStringLiteral("Castor"));
    settings.setValue(QLatin1String(kBgOpacityKey), m_backgroundOpacity);
    emit backgroundOpacityChanged();
}

void WindowHost::clearBackgroundImage() { setBackgroundImagePath(QString()); }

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
        // Suppress asynchronous UpdateRequests right after a synchronous WM_SIZE present so
        // stray ticks cannot backfill the DXGI flip queue ahead of the next drag-resize step.
        if (event->type() == QEvent::UpdateRequest && m_inSizeMove &&
            m_lastResizeSyncTimer.isValid() && m_lastResizeSyncTimer.elapsed() < 50) {
            return true;
        }
        if (event->type() == QEvent::CursorChange) {
            reapplyNativeCursor();
        }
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
