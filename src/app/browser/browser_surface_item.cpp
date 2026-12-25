#include "app/browser/browser_surface_item.h"

#include <QFocusEvent>
#include <QHoverEvent>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QQuickWindow>
#include <QSGNode>
#include <QSGSimpleTextureNode>
#include <QUrl>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace {

namespace bpb = castor::browser::pb;

// Keep CPU readback frames safely below Protocol v2's 16 MiB frame limit.
constexpr double kMaxFrameBudgetBytes = 14.0 * 1024.0 * 1024.0;

bpb::MouseButton toProtoButton(Qt::MouseButton btn)
{
    switch (btn) {
    case Qt::MiddleButton: return bpb::MOUSE_BUTTON_MIDDLE;
    case Qt::RightButton: return bpb::MOUSE_BUTTON_RIGHT;
    default: return bpb::MOUSE_BUTTON_LEFT;
    }
}

int qtKeyToVirtualKey(int key)
{
    if (key >= Qt::Key_A && key <= Qt::Key_Z) return key;
    if (key >= Qt::Key_0 && key <= Qt::Key_9) return key;
    if (key >= Qt::Key_F1 && key <= Qt::Key_F12) return 0x70 + (key - Qt::Key_F1);
    switch (key) {
    case Qt::Key_Backspace: return 0x08;
    case Qt::Key_Tab: return 0x09;
    case Qt::Key_Return:
    case Qt::Key_Enter: return 0x0D;
    case Qt::Key_Escape: return 0x1B;
    case Qt::Key_Space: return 0x20;
    case Qt::Key_PageUp: return 0x21;
    case Qt::Key_PageDown: return 0x22;
    case Qt::Key_End: return 0x23;
    case Qt::Key_Home: return 0x24;
    case Qt::Key_Left: return 0x25;
    case Qt::Key_Up: return 0x26;
    case Qt::Key_Right: return 0x27;
    case Qt::Key_Down: return 0x28;
    case Qt::Key_Insert: return 0x2D;
    case Qt::Key_Delete: return 0x2E;
    default: return 0;
    }
}

} // namespace

BrowserSurfaceItem::BrowserSurfaceItem(QQuickItem *parent)
    : QQuickItem(parent)
{
    setFlag(ItemHasContents, true);
    setFlag(ItemAcceptsInputMethod, true);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton | Qt::MiddleButton);
    setAcceptHoverEvents(true);
    setFocus(true);

    m_url = m_initialUrl;
    m_resizeTimer.setSingleShot(true);
    m_resizeTimer.setInterval(45);
    connect(&m_resizeTimer, &QTimer::timeout, this, &BrowserSurfaceItem::sendDebouncedResize);
}

BrowserSurfaceItem::~BrowserSurfaceItem()
{
    m_resizeTimer.stop();
    if (m_localId != 0) {
        castor::app::BrowserWorkerClient::instance().detachTab(m_localId, m_remoteTabId);
        m_localId = 0;
        m_remoteTabId = 0;
    }
}

void BrowserSurfaceItem::setInitialUrl(const QString &url)
{
    const QString norm = url.trimmed().isEmpty()
        ? QStringLiteral("https://www.bing.com")
        : normalizeAddressInput(url);
    if (m_initialUrl == norm) return;
    m_initialUrl = norm;
    if (!m_tabOpened) {
        m_url = norm;
        emit stateChanged();
    }
    emit initialUrlChanged();
}

void BrowserSurfaceItem::setIsActivePane(bool active)
{
    if (m_isActivePane == active) return;
    m_isActivePane = active;
    emit isActivePaneChanged();
}

QString BrowserSurfaceItem::normalizeAddressInput(const QString &rawInput)
{
    const QString trimmed = rawInput.trimmed();
    if (trimmed.isEmpty()) return QStringLiteral("https://www.bing.com");
    if (trimmed.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
        || trimmed.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
        || trimmed.startsWith(QLatin1String("about:"), Qt::CaseInsensitive)
        || trimmed.startsWith(QLatin1String("file://"), Qt::CaseInsensitive)) {
        return trimmed;
    }
    const bool hasSpace = trimmed.contains(QLatin1Char(' '));
    const bool looksLikeHost = !hasSpace
        && (trimmed.contains(QLatin1Char('.'))
            || trimmed.startsWith(QLatin1String("localhost"), Qt::CaseInsensitive));
    if (looksLikeHost) {
        return QStringLiteral("https://") + trimmed;
    }
    return QStringLiteral("https://www.bing.com/search?q=")
        + QString::fromUtf8(QUrl::toPercentEncoding(trimmed));
}

void BrowserSurfaceItem::navigate(const QString &input)
{
    const QString target = normalizeAddressInput(input);
    m_url = target;
    m_loading = true;
    emit stateChanged();
    if (m_remoteTabId != 0) {
        castor::app::BrowserWorkerClient::instance().navigateTab(m_remoteTabId, target);
    } else {
        m_pendingNavigateUrl = target;
        ensureTabOpened();
    }
}

void BrowserSurfaceItem::reload()
{
    const QString target = m_url.isEmpty() ? m_initialUrl : m_url;
    if (m_remoteTabId != 0) {
        m_loading = true;
        emit stateChanged();
        castor::app::BrowserWorkerClient::instance().navigateTab(m_remoteTabId, target);
    } else {
        navigate(target);
    }
}

void BrowserSurfaceItem::goBack()
{
    if (!canGoBack()) return;
    --m_historyIndex;
    m_navigatingHistory = true;
    navigate(m_history.at(m_historyIndex));
}

void BrowserSurfaceItem::goForward()
{
    if (!canGoForward()) return;
    ++m_historyIndex;
    m_navigatingHistory = true;
    navigate(m_history.at(m_historyIndex));
}

void BrowserSurfaceItem::focusPage()
{
    forceActiveFocus();
    sendFocus(true);
}

void BrowserSurfaceItem::recordHistoryUrl(const QString &url)
{
    if (url.isEmpty() || url == QLatin1String("about:blank")) return;
    if (m_navigatingHistory) {
        m_navigatingHistory = false;
        return;
    }
    if (m_historyIndex >= 0 && m_historyIndex < m_history.size()
        && m_history.at(m_historyIndex) == url) {
        return;
    }
    while (m_history.size() > m_historyIndex + 1) {
        m_history.removeLast();
    }
    m_history.append(url);
    m_historyIndex = static_cast<int>(m_history.size()) - 1;
}

double BrowserSurfaceItem::effectiveScaleFor(int logicalW, int logicalH) const
{
    const double rawDpr = window() ? std::max(1.0, window()->effectiveDevicePixelRatio()) : 1.0;
    const double area = static_cast<double>(std::max(1, logicalW)) * std::max(1, logicalH) * 4.0;
    const double maxScale = std::sqrt(kMaxFrameBudgetBytes / std::max(1.0, area));
    return std::clamp(std::min(rawDpr, maxScale), 0.5, 4.0);
}

void BrowserSurfaceItem::ensureTabOpened()
{
    if (m_tabOpened) return;
    const int w = std::max(320, static_cast<int>(std::lround(width())));
    const int h = std::max(240, static_cast<int>(std::lround(height())));
    const double dpr = effectiveScaleFor(w, h);
    m_tabOpened = true;
    m_lastSentW = w;
    m_lastSentH = h;
    m_lastSentDpr = dpr;
    const QString startUrl = m_pendingNavigateUrl.isEmpty() ? m_initialUrl : m_pendingNavigateUrl;
    m_pendingNavigateUrl.clear();
    m_url = startUrl;
    recordHistoryUrl(startUrl);
    m_localId = castor::app::BrowserWorkerClient::instance().openTab(
        this, startUrl, static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), dpr);
}

void BrowserSurfaceItem::componentComplete()
{
    QQuickItem::componentComplete();
    if (width() > 32 && height() > 32) {
        ensureTabOpened();
    }
}

void BrowserSurfaceItem::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() == oldGeometry.size()) return;
    if (!m_tabOpened && newGeometry.width() > 32 && newGeometry.height() > 32) {
        ensureTabOpened();
        return;
    }
    if (m_remoteTabId != 0 && newGeometry.width() > 32 && newGeometry.height() > 32) {
        m_resizeTimer.start();
    }
}

void BrowserSurfaceItem::itemChange(ItemChange change, const ItemChangeData &value)
{
    QQuickItem::itemChange(change, value);
    if (change == ItemSceneChange && value.window != nullptr && m_remoteTabId != 0) {
        m_resizeTimer.start();
    }
}

void BrowserSurfaceItem::sendDebouncedResize()
{
    if (m_remoteTabId == 0) return;
    const int w = std::max(64, static_cast<int>(std::lround(width())));
    const int h = std::max(64, static_cast<int>(std::lround(height())));
    const double dpr = effectiveScaleFor(w, h);
    if (w == m_lastSentW && h == m_lastSentH && std::abs(dpr - m_lastSentDpr) < 0.01) return;
    m_lastSentW = w;
    m_lastSentH = h;
    m_lastSentDpr = dpr;
    castor::app::BrowserWorkerClient::instance().resizeTab(
        m_remoteTabId, static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), dpr);
}

void BrowserSurfaceItem::onWorkerStatus(bool ready, const QString &errorText)
{
    if (m_workerReady == ready && m_errorText == errorText) return;
    m_workerReady = ready;
    m_errorText = errorText;
    if (!errorText.isEmpty()) m_loading = false;
    emit statusChanged();
    emit stateChanged();
}

void BrowserSurfaceItem::onTabAssigned(std::uint32_t tabId)
{
    m_remoteTabId = tabId;
    m_workerReady = true;
    m_errorText.clear();
    emit statusChanged();
    if (!m_pendingNavigateUrl.isEmpty()) {
        const QString next = m_pendingNavigateUrl;
        m_pendingNavigateUrl.clear();
        castor::app::BrowserWorkerClient::instance().navigateTab(m_remoteTabId, next);
    }
    sendDebouncedResize();
    if (hasActiveFocus()) sendFocus(true);
}

void BrowserSurfaceItem::onTabStateChanged(const castor::app::BrowserTabState &state)
{
    if (!state.url.isEmpty()) {
        m_url = state.url;
        recordHistoryUrl(m_url);
    }
    if (!state.title.isEmpty()) {
        m_title = state.title;
    }
    m_loading = state.loading;
    emit stateChanged();
}

void BrowserSurfaceItem::onTabClosedByWorker()
{
    m_remoteTabId = 0;
    m_loading = false;
    emit stateChanged();
}

void BrowserSurfaceItem::onTabFrameFromIo(castor::app::BrowserFramePayload frame)
{
    {
        std::lock_guard<std::mutex> lock(m_frameMutex);
        if (frame.isPopup) {
            m_hasPendingPopup = true;
            m_pendingPopupCleared = frame.cleared;
            if (!frame.cleared) {
                m_pendingPopup = std::move(frame.image);
                m_pendingPopupX = frame.x;
                m_pendingPopupY = frame.y;
            }
        } else {
            m_pendingView = std::move(frame.image);
            m_hasPendingView = true;
        }
    }
    if (!m_frameWakePosted.exchange(true, std::memory_order_acq_rel)) {
        QPointer<BrowserSurfaceItem> self(this);
        QMetaObject::invokeMethod(this, [self]() {
            if (self) self->consumePendingFrames();
        }, Qt::QueuedConnection);
    }
}

void BrowserSurfaceItem::consumePendingFrames()
{
    m_frameWakePosted.store(false, std::memory_order_release);
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(m_frameMutex);
        if (m_hasPendingView) {
            m_renderView = std::move(m_pendingView);
            m_hasPendingView = false;
            m_viewDirty = true;
            changed = true;
        }
        if (m_hasPendingPopup) {
            m_hasPendingPopup = false;
            if (m_pendingPopupCleared) {
                m_popupVisible = false;
                m_renderPopup = QImage();
            } else {
                m_renderPopup = std::move(m_pendingPopup);
                m_popupX = m_pendingPopupX;
                m_popupY = m_pendingPopupY;
                m_popupVisible = !m_renderPopup.isNull();
            }
            m_popupDirty = true;
            changed = true;
        }
    }
    if (changed) {
        if (!m_hasFrame && !m_renderView.isNull()) {
            m_hasFrame = true;
            emit hasFrameChanged();
        }
        update();
    }
}

QSGNode *BrowserSurfaceItem::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *)
{
    if (!window() || m_renderView.isNull()) {
        delete oldNode;
        return nullptr;
    }
    QSGNode *root = oldNode;
    QSGSimpleTextureNode *viewNode = nullptr;
    QSGSimpleTextureNode *popupNode = nullptr;

    if (!root) {
        root = new QSGNode();
        viewNode = new QSGSimpleTextureNode();
        viewNode->setOwnsTexture(true);
        viewNode->setFiltering(QSGTexture::Linear);
        root->appendChildNode(viewNode);
    } else {
        viewNode = static_cast<QSGSimpleTextureNode *>(root->firstChild());
        if (viewNode && viewNode->nextSibling()) {
            popupNode = static_cast<QSGSimpleTextureNode *>(viewNode->nextSibling());
        }
    }

    if (m_viewDirty || !viewNode->texture()) {
        viewNode->setTexture(window()->createTextureFromImage(m_renderView, QQuickWindow::TextureHasAlphaChannel));
        m_viewDirty = false;
    }
    viewNode->setRect(0.0, 0.0, width(), height());

    if (m_popupVisible && !m_renderPopup.isNull()) {
        if (!popupNode) {
            popupNode = new QSGSimpleTextureNode();
            popupNode->setOwnsTexture(true);
            popupNode->setFiltering(QSGTexture::Linear);
            root->appendChildNode(popupNode);
        }
        if (m_popupDirty || !popupNode->texture()) {
            popupNode->setTexture(window()->createTextureFromImage(m_renderPopup, QQuickWindow::TextureHasAlphaChannel));
            m_popupDirty = false;
        }
        const double sx = width() > 1.0 ? (static_cast<double>(m_renderView.width()) / width()) : 1.0;
        const double sy = height() > 1.0 ? (static_cast<double>(m_renderView.height()) / height()) : 1.0;
        popupNode->setRect(m_popupX / std::max(0.25, sx),
                           m_popupY / std::max(0.25, sy),
                           m_renderPopup.width() / std::max(0.25, sx),
                           m_renderPopup.height() / std::max(0.25, sy));
    } else if (popupNode) {
        root->removeChildNode(popupNode);
        delete popupNode;
        m_popupDirty = false;
    }
    return root;
}

std::uint32_t BrowserSurfaceItem::encodeModifiers(Qt::KeyboardModifiers mods, Qt::MouseButtons buttons) const
{
    std::uint32_t out = 0;
    if (mods & Qt::ShiftModifier) out |= bpb::INPUT_MODIFIER_SHIFT;
    if (mods & Qt::ControlModifier) out |= bpb::INPUT_MODIFIER_CONTROL;
    if (mods & Qt::AltModifier) out |= bpb::INPUT_MODIFIER_ALT;
    if (mods & Qt::MetaModifier) out |= bpb::INPUT_MODIFIER_COMMAND;
    if (buttons & Qt::LeftButton) out |= bpb::INPUT_MODIFIER_LEFT_BUTTON;
    if (buttons & Qt::MiddleButton) out |= bpb::INPUT_MODIFIER_MIDDLE_BUTTON;
    if (buttons & Qt::RightButton) out |= bpb::INPUT_MODIFIER_RIGHT_BUTTON;
    return out;
}

void BrowserSurfaceItem::sendMouse(bpb::MouseEventType type,
                                   Qt::MouseButton button,
                                   const QPointF &pos,
                                   int clickCount,
                                   Qt::KeyboardModifiers mods,
                                   Qt::MouseButtons buttons)
{
    if (m_remoteTabId == 0) return;
    bpb::InputEvent ev;
    ev.set_tab_id(m_remoteTabId);
    auto *m = ev.mutable_mouse_event();
    m->set_type(type);
    m->set_button(toProtoButton(button));
    m->set_x(pos.x());
    m->set_y(pos.y());
    m->set_click_count(clickCount);
    m->set_modifiers(encodeModifiers(mods, buttons));
    castor::app::BrowserWorkerClient::instance().sendInput(ev);
}

void BrowserSurfaceItem::sendFocus(bool focused)
{
    if (m_remoteTabId == 0) return;
    bpb::InputEvent ev;
    ev.set_tab_id(m_remoteTabId);
    ev.mutable_focus_event()->set_focused(focused);
    castor::app::BrowserWorkerClient::instance().sendInput(ev);
}

void BrowserSurfaceItem::mousePressEvent(QMouseEvent *ev)
{
    emit interactionActivated();
    forceActiveFocus();
    sendFocus(true);
    sendMouse(bpb::MOUSE_EVENT_TYPE_PRESSED, ev->button(), ev->position(), 1, ev->modifiers(), ev->buttons());
    ev->accept();
}

void BrowserSurfaceItem::mouseReleaseEvent(QMouseEvent *ev)
{
    sendMouse(bpb::MOUSE_EVENT_TYPE_RELEASED, ev->button(), ev->position(), 1, ev->modifiers(), ev->buttons());
    ev->accept();
}

void BrowserSurfaceItem::mouseDoubleClickEvent(QMouseEvent *ev)
{
    emit interactionActivated();
    sendMouse(bpb::MOUSE_EVENT_TYPE_PRESSED, ev->button(), ev->position(), 2, ev->modifiers(), ev->buttons());
    ev->accept();
}

void BrowserSurfaceItem::mouseMoveEvent(QMouseEvent *ev)
{
    sendMouse(bpb::MOUSE_EVENT_TYPE_MOVED, Qt::NoButton, ev->position(), 0, ev->modifiers(), ev->buttons());
    ev->accept();
}

void BrowserSurfaceItem::hoverMoveEvent(QHoverEvent *ev)
{
    sendMouse(bpb::MOUSE_EVENT_TYPE_MOVED, Qt::NoButton, ev->position(), 0, ev->modifiers(), Qt::NoButton);
    ev->accept();
}

void BrowserSurfaceItem::wheelEvent(QWheelEvent *ev)
{
    if (m_remoteTabId == 0) return;
    bpb::InputEvent input;
    input.set_tab_id(m_remoteTabId);
    auto *w = input.mutable_wheel_event();
    const QPoint delta = !ev->pixelDelta().isNull() ? ev->pixelDelta() : ev->angleDelta();
    w->set_delta_x(delta.x());
    w->set_delta_y(delta.y());
    w->set_x(ev->position().x());
    w->set_y(ev->position().y());
    w->set_modifiers(encodeModifiers(ev->modifiers(), ev->buttons()));
    castor::app::BrowserWorkerClient::instance().sendInput(input);
    ev->accept();
}

void BrowserSurfaceItem::keyPressEvent(QKeyEvent *ev)
{
    if (m_remoteTabId == 0) return;
    const std::uint32_t mods = encodeModifiers(ev->modifiers(), Qt::NoButton);
    const int vk = ev->nativeVirtualKey() != 0 ? static_cast<int>(ev->nativeVirtualKey()) : qtKeyToVirtualKey(ev->key());
    const int sc = static_cast<int>(ev->nativeScanCode());

    bpb::InputEvent down;
    down.set_tab_id(m_remoteTabId);
    auto *kd = down.mutable_key_event();
    kd->set_type(bpb::KEY_EVENT_TYPE_RAW_KEYDOWN);
    kd->set_key(vk);
    kd->set_native_key_code(sc);
    kd->set_modifiers(mods);
    castor::app::BrowserWorkerClient::instance().sendInput(down);

    const QString text = ev->text();
    const bool hasPrintable = !text.isEmpty() && !(ev->modifiers() & (Qt::ControlModifier | Qt::AltModifier))
        && (text.at(0) >= QChar(0x20) || text.at(0) == QLatin1Char('\r'));
    if (hasPrintable) {
        bpb::InputEvent ch;
        ch.set_tab_id(m_remoteTabId);
        auto *kc = ch.mutable_key_event();
        kc->set_type(bpb::KEY_EVENT_TYPE_CHAR);
        kc->set_text(text.toUtf8().toStdString());
        kc->set_native_key_code(sc);
        kc->set_modifiers(mods);
        castor::app::BrowserWorkerClient::instance().sendInput(ch);
    }
    ev->accept();
}

void BrowserSurfaceItem::keyReleaseEvent(QKeyEvent *ev)
{
    if (m_remoteTabId == 0) return;
    const int vk = ev->nativeVirtualKey() != 0 ? static_cast<int>(ev->nativeVirtualKey()) : qtKeyToVirtualKey(ev->key());
    bpb::InputEvent up;
    up.set_tab_id(m_remoteTabId);
    auto *ku = up.mutable_key_event();
    ku->set_type(bpb::KEY_EVENT_TYPE_KEYUP);
    ku->set_key(vk);
    ku->set_native_key_code(static_cast<int>(ev->nativeScanCode()));
    ku->set_modifiers(encodeModifiers(ev->modifiers(), Qt::NoButton));
    castor::app::BrowserWorkerClient::instance().sendInput(up);
    ev->accept();
}

void BrowserSurfaceItem::focusInEvent(QFocusEvent *ev)
{
    QQuickItem::focusInEvent(ev);
    sendFocus(true);
}

void BrowserSurfaceItem::focusOutEvent(QFocusEvent *ev)
{
    QQuickItem::focusOutEvent(ev);
    sendFocus(false);
}

void BrowserSurfaceItem::inputMethodEvent(QInputMethodEvent *ev)
{
    if (m_remoteTabId == 0) return;
    if (!ev->commitString().isEmpty()) {
        bpb::InputEvent commit;
        commit.set_tab_id(m_remoteTabId);
        commit.mutable_text_commit()->set_text(ev->commitString().toUtf8().toStdString());
        castor::app::BrowserWorkerClient::instance().sendInput(commit);
    }
    if (!ev->preeditString().isEmpty()) {
        bpb::InputEvent comp;
        comp.set_tab_id(m_remoteTabId);
        auto *ime = comp.mutable_ime_composition();
        ime->set_text(ev->preeditString().toUtf8().toStdString());
        ime->set_selection_start(static_cast<std::int32_t>(ev->preeditString().size()));
        ime->set_selection_end(static_cast<std::int32_t>(ev->preeditString().size()));
        castor::app::BrowserWorkerClient::instance().sendInput(comp);
    }
    ev->accept();
}

QVariant BrowserSurfaceItem::inputMethodQuery(Qt::InputMethodQuery query) const
{
    if (query == Qt::ImEnabled) return true;
    return QQuickItem::inputMethodQuery(query);
}
