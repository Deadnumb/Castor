#include "app/ui/transcript_selection_area.h"

#include <QAbstractItemModel>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLineF>
#include <QMetaMethod>
#include <QMouseEvent>
#include <QQuickWindow>
#include <QStyleHints>
#include <QtMath>

namespace {

constexpr qreal kVerticalAutoscrollMargin = 32.0;
constexpr qreal kHorizontalAutoscrollMargin = 24.0;
constexpr int kAutoscrollIntervalMs = 16;

bool isEffectivelyVisibleUpTo(QQuickItem *item, const QQuickItem *stopAncestor) {
    QQuickItem *cur = item;
    while (cur) {
        if (!cur->isVisible() || cur->opacity() <= 0.0) {
            return false;
        }
        if (cur == stopAncestor) {
            return true;
        }
        cur = cur->parentItem();
    }
    return false;
}

bool isInteractiveClassName(const QByteArray &className) {
    return className.contains("MouseArea") || className.contains("AbstractButton") ||
           className.contains("Button") || className.contains("ScrollBar") ||
           className.contains("Slider") || className.contains("TextField") ||
           className.contains("TextArea");
}

bool isInteractiveObjectName(const QString &name) {
    return name.startsWith(QLatin1String("btn_")) ||
           name.startsWith(QLatin1String("chat_trace_toggle_")) ||
           name.startsWith(QLatin1String("chat_tool_toggle_"));
}

bool isInsideAncestor(QQuickItem *item, const QQuickItem *ancestor) {
    QQuickItem *cur = item;
    while (cur) {
        if (cur == ancestor) {
            return true;
        }
        cur = cur->parentItem();
    }
    return false;
}

} // namespace

TranscriptSelectionArea::TranscriptSelectionArea(QQuickItem *parent) : QQuickItem(parent) {
    setFiltersChildMouseEvents(true);
    setAcceptedMouseButtons(Qt::LeftButton);
    setFlag(ItemHasContents, false);
    setFlag(ItemIsFocusScope, false);

    m_autoscrollTimer.setInterval(kAutoscrollIntervalMs);
    m_autoscrollTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_autoscrollTimer, &QTimer::timeout, this,
            &TranscriptSelectionArea::onAutoscrollTick);
}

TranscriptSelectionArea::~TranscriptSelectionArea() {
    m_autoscrollTimer.stop();
    disconnectModelSignals();
    for (auto &[key, unit] : m_units) {
        Q_UNUSED(key);
        if (unit) {
            unit->forceDetachFromArea(this);
        }
    }
    m_units.clear();
    m_textItemToUnit.clear();
    m_hostItemToUnit.clear();
}

void TranscriptSelectionArea::setModel(QObject *model) {
    if (m_model == model) {
        return;
    }
    disconnectModelSignals();
    m_model = model;
    reconnectModelSignals();
    clearSelection();
    emit modelChanged();
}

void TranscriptSelectionArea::setFlickable(QQuickItem *flickable) {
    if (m_flickable == flickable) {
        return;
    }
    m_flickable = flickable;
    emit flickableChanged();
}

QString TranscriptSelectionArea::selectedText() const {
    if (!hasSelection()) {
        return {};
    }
    if (m_exportDirty) {
        m_cachedExportText = buildExportText();
        m_exportDirty = false;
    }
    return m_cachedExportText;
}

void TranscriptSelectionArea::notifyContentScrolled() {
    if (m_dragging && m_movedBeyondDrag) {
        polish();
    }
}

void TranscriptSelectionArea::registerUnit(TranscriptUnitAttached *unit) {
    if (!unit) {
        return;
    }
    const castor::text::UnitKey key = unit->unitKey();
    if (!key.isValid()) {
        return;
    }
    const std::size_t prevCount = m_units.size();
    m_units[key] = unit;
    if (QQuickItem *host = unit->hostItem()) {
        m_hostItemToUnit.insert(host, unit);
    }
    if (QQuickItem *txt = unit->effectiveTextItem()) {
        m_textItemToUnit.insert(txt, unit);
    }
    if (m_units.size() != prevCount) {
        emit unitCountChanged();
    }

    // Re-apply active selection slice immediately when virtualized delegates mount.
    if (hasSelection()) {
        const int len = unitDocumentLength(unit);
        const castor::text::UnitSlice slice = m_range.sliceFor(key, len);
        applyUnitVisualSlice(unit, slice);
    } else if (unit->lastAppliedSlice().kind != castor::text::SliceKind::None) {
        applyUnitVisualSlice(unit, {});
    }
}

void TranscriptSelectionArea::unregisterUnit(TranscriptUnitAttached *unit,
                                             const castor::text::UnitKey &key) {
    if (!unit) {
        return;
    }
    const std::size_t prevCount = m_units.size();
    if (key.isValid()) {
        auto it = m_units.find(key);
        if (it != m_units.end() && it->second == unit) {
            m_units.erase(it);
        }
    } else {
        for (auto it = m_units.begin(); it != m_units.end();) {
            if (it->second == unit) {
                it = m_units.erase(it);
            } else {
                ++it;
            }
        }
    }
    if (m_units.size() != prevCount) {
        emit unitCountChanged();
    }

    if (QQuickItem *host = unit->hostItem()) {
        if (m_hostItemToUnit.value(host) == unit) {
            m_hostItemToUnit.remove(host);
        }
    }
    for (auto it = m_textItemToUnit.begin(); it != m_textItemToUnit.end();) {
        if (it.value() == unit) {
            it = m_textItemToUnit.erase(it);
        } else {
            ++it;
        }
    }
    if (unit->lastAppliedSlice().kind != castor::text::SliceKind::None) {
        applyUnitVisualSlice(unit, {});
    }
}

void TranscriptSelectionArea::updateUnitTextItemIndex(TranscriptUnitAttached *unit) {
    if (!unit) {
        return;
    }
    for (auto it = m_textItemToUnit.begin(); it != m_textItemToUnit.end();) {
        if (it.value() == unit) {
            it = m_textItemToUnit.erase(it);
        } else {
            ++it;
        }
    }
    if (QQuickItem *txt = unit->effectiveTextItem()) {
        m_textItemToUnit.insert(txt, unit);
    }
}

void TranscriptSelectionArea::disconnectModelSignals() {
    for (const auto &conn : m_modelConnections) {
        QObject::disconnect(conn);
    }
    m_modelConnections.clear();
}

void TranscriptSelectionArea::reconnectModelSignals() {
    if (!m_model) {
        return;
    }
    const QMetaObject *mo = m_model->metaObject();
    const QByteArray mutatedSig =
        QMetaObject::normalizedSignature("messageContentMutated(qint64,bool)");
    if (mo->indexOfSignal(mutatedSig.constData()) >= 0) {
        m_modelConnections.append(
            connect(m_model, SIGNAL(messageContentMutated(qint64,bool)), this,
                    SLOT(onMessageContentMutated(qint64,bool))));
    }
    if (auto *aim = qobject_cast<QAbstractItemModel *>(m_model)) {
        m_modelConnections.append(
            connect(aim, &QAbstractItemModel::modelReset, this,
                    &TranscriptSelectionArea::onModelStructureReset));
        m_modelConnections.append(
            connect(aim, &QAbstractItemModel::rowsRemoved, this,
                    [this](const QModelIndex &, int, int) { onModelStructureReset(); }));
    }
}

void TranscriptSelectionArea::onMessageContentMutated(qint64 messageSeq, bool fullReset) {
    if (fullReset) {
        clearSelection();
        return;
    }
    if (!hasSelection() || messageSeq <= 0) {
        return;
    }
    const std::uint64_t seq = static_cast<std::uint64_t>(messageSeq);
    const std::uint64_t startSeq = m_range.start().key.messageSeq;
    const std::uint64_t endSeq = m_range.end().key.messageSeq;
    if (seq >= startSeq && seq <= endSeq) {
        clearSelection();
    }
}

void TranscriptSelectionArea::onModelStructureReset() { clearSelection(); }

bool TranscriptSelectionArea::isInteractiveControl(QQuickItem *item) const {
    if (!item) {
        return false;
    }
    if (m_textItemToUnit.contains(item)) {
        return false;
    }
    if (isInteractiveObjectName(item->objectName())) {
        return true;
    }
    return isInteractiveClassName(QByteArray(item->metaObject()->className()));
}

bool TranscriptSelectionArea::shouldConsumePress(QQuickItem *target,
                                                 TranscriptUnitAttached **outUnit) const {
    if (outUnit) {
        *outUnit = nullptr;
    }
    if (!target) {
        return false;
    }

    TranscriptUnitAttached *hitUnit = nullptr;
    QQuickItem *cur = target;
    while (cur && cur != this) {
        if (isInteractiveControl(cur)) {
            return false;
        }
        if (!hitUnit) {
            if (TranscriptUnitAttached *u = m_textItemToUnit.value(cur, nullptr)) {
                hitUnit = u;
            } else if (TranscriptUnitAttached *h = m_hostItemToUnit.value(cur, nullptr)) {
                hitUnit = h;
            }
        }
        cur = cur->parentItem();
    }

    if (hitUnit) {
        if (outUnit) {
            *outUnit = hitUnit;
        }
        return true;
    }

    if (target == this) {
        return true;
    }
    if (m_flickable) {
        if (target == m_flickable) {
            return true;
        }
        if (auto *contentItem = m_flickable->property("contentItem").value<QQuickItem *>()) {
            if (isInsideAncestor(target, contentItem)) {
                return true;
            }
        }
    }
    return false;
}

bool TranscriptSelectionArea::childMouseEventFilter(QQuickItem *item, QEvent *event) {
    if (!event) {
        return QQuickItem::childMouseEventFilter(item, event);
    }
    if (event->type() == QEvent::MouseButtonDblClick) {
        auto *mouseEv = static_cast<QMouseEvent *>(event);
        if (mouseEv->button() == Qt::LeftButton && shouldConsumePress(item, nullptr)) {
            mouseEv->accept();
            return true;
        }
        return false;
    }
    if (event->type() != QEvent::MouseButtonPress) {
        return QQuickItem::childMouseEventFilter(item, event);
    }
    auto *mouseEv = static_cast<QMouseEvent *>(event);
    if (mouseEv->button() != Qt::LeftButton) {
        return false;
    }

    TranscriptUnitAttached *pressedUnit = nullptr;
    if (!shouldConsumePress(item, &pressedUnit)) {
        return false;
    }

    mouseEv->setExclusiveGrabber(mouseEv->point(0), this);
    setKeepMouseGrab(true);
    mouseEv->accept();

    forceActiveFocus(Qt::MouseFocusReason);
    emit interactionActivated();

    handlePress(mouseEv->scenePosition(), mouseEv->modifiers(), mouseEv->timestamp());
    return true;
}

void TranscriptSelectionArea::mousePressEvent(QMouseEvent *event) {
    if (!event || event->button() != Qt::LeftButton) {
        if (event) {
            event->ignore();
        }
        return;
    }
    event->setExclusiveGrabber(event->point(0), this);
    setKeepMouseGrab(true);
    event->accept();

    forceActiveFocus(Qt::MouseFocusReason);
    emit interactionActivated();

    handlePress(event->scenePosition(), event->modifiers(), event->timestamp());
}

void TranscriptSelectionArea::mouseDoubleClickEvent(QMouseEvent *event) {
    if (event && event->button() == Qt::LeftButton) {
        event->accept();
        return;
    }
    QQuickItem::mouseDoubleClickEvent(event);
}

void TranscriptSelectionArea::handlePress(const QPointF &scenePos, Qt::KeyboardModifiers mods,
                                          quint64 timestampMs) {
    const QStyleHints *hints = QGuiApplication::styleHints();
    const quint64 dblInterval =
        hints ? static_cast<quint64>(hints->mouseDoubleClickInterval()) : 400;
    const qreal dragDist = hints ? static_cast<qreal>(hints->startDragDistance()) : 6.0;

    const qreal clickDelta = QLineF(scenePos, m_lastClickScenePos).length();
    if (m_lastClickTimestampMs > 0 && timestampMs >= m_lastClickTimestampMs &&
        (timestampMs - m_lastClickTimestampMs) <= dblInterval &&
        clickDelta <= qMax(dragDist * 2.0, 12.0)) {
        m_clickCount = (m_clickCount % 3) + 1;
    } else {
        m_clickCount = 1;
    }
    m_lastClickTimestampMs = timestampMs;
    m_lastClickScenePos = scenePos;
    m_pressScenePos = scenePos;
    m_lastDragScenePos = scenePos;
    m_movedBeyondDrag = false;
    m_pressedLink.clear();
    m_activeClipContainer = nullptr;

    const HitResult hit = hitTestScenePos(scenePos);
    if (!hit.valid) {
        if (!(mods & Qt::ShiftModifier)) {
            clearSelection();
        }
        return;
    }

    m_activeClipContainer = hit.unit ? hit.unit->clipContainer() : nullptr;

    if (m_clickCount == 1 && hit.directHit && hit.unit &&
        hit.unit->role() == TranscriptUnit::Text) {
        m_pressedLink = linkAtUnit(hit.unit, scenePos);
    }

    const bool extending = (mods & Qt::ShiftModifier) && m_range.anchor.isValid();
    if (extending) {
        m_granularity = DragGranularity::Char;
        m_range.focus = {hit.key, hit.offset};
        m_focusSnapshot = captureSnapshot(hit.unit);
        applySelectionDiff();
        markSelectionDirty();
    } else if (m_clickCount == 2 || m_clickCount == 3) {
        m_granularity = (m_clickCount == 2) ? DragGranularity::Word : DragGranularity::Block;
        int startOff = 0;
        int endOff = hit.unitLength;
        expandUnitRange(hit.unit, hit.offset, m_granularity, startOff, endOff);
        m_anchorBaseStart = {hit.key, startOff};
        m_anchorBaseEnd = {hit.key, endOff};
        m_range.anchor = m_anchorBaseStart;
        m_range.focus = m_anchorBaseEnd;
        m_anchorSnapshot = captureSnapshot(hit.unit);
        m_focusSnapshot = m_anchorSnapshot;
        applySelectionDiff();
        markSelectionDirty();
    } else {
        m_granularity = DragGranularity::Char;
        m_anchorBaseStart = {hit.key, hit.offset};
        m_anchorBaseEnd = {hit.key, hit.offset};
        m_range.anchor = m_anchorBaseStart;
        m_range.focus = m_anchorBaseEnd;
        m_anchorSnapshot = captureSnapshot(hit.unit);
        m_focusSnapshot = m_anchorSnapshot;
        applySelectionDiff();
        markSelectionDirty();
    }

    const bool wasDragging = m_dragging;
    m_dragging = true;
    if (!wasDragging) {
        emit draggingChanged();
    }
}

void TranscriptSelectionArea::mouseMoveEvent(QMouseEvent *event) {
    if (!m_dragging) {
        event->ignore();
        return;
    }
    m_lastDragScenePos = event->scenePosition();
    const QStyleHints *hints = QGuiApplication::styleHints();
    const qreal dragDist = hints ? static_cast<qreal>(hints->startDragDistance()) : 6.0;
    if (!m_movedBeyondDrag && QLineF(m_lastDragScenePos, m_pressScenePos).length() >= dragDist) {
        m_movedBeyondDrag = true;
    }
    if (m_movedBeyondDrag) {
        updateAutoscrollTimer();
        polish();
    }
    event->accept();
}

void TranscriptSelectionArea::mouseReleaseEvent(QMouseEvent *event) {
    if (!m_dragging) {
        event->ignore();
        return;
    }
    m_lastDragScenePos = event->scenePosition();
    const QStyleHints *hints = QGuiApplication::styleHints();
    const qreal dragDist = hints ? static_cast<qreal>(hints->startDragDistance()) : 6.0;
    if (!m_movedBeyondDrag && QLineF(m_lastDragScenePos, m_pressScenePos).length() >= dragDist) {
        m_movedBeyondDrag = true;
    }
    if (m_movedBeyondDrag) {
        flushDragUpdate();
    }
    const bool activateLink = !m_movedBeyondDrag && m_clickCount == 1 && !m_pressedLink.isEmpty();
    const QString url = m_pressedLink;
    m_pressedLink.clear();
    stopDragging();
    event->accept();
    if (activateLink) {
        emit linkActivated(url);
    }
}

void TranscriptSelectionArea::mouseUngrabEvent() {
    m_pressedLink.clear();
    stopDragging();
    QQuickItem::mouseUngrabEvent();
}

void TranscriptSelectionArea::stopDragging() {
    m_autoscrollTimer.stop();
    m_autoscrollActive = false;
    m_activeClipContainer = nullptr;
    setKeepMouseGrab(false);
    if (m_dragging) {
        m_dragging = false;
        emit draggingChanged();
    }
}

void TranscriptSelectionArea::keyPressEvent(QKeyEvent *event) {
    if (event->matches(QKeySequence::Copy)) {
        copySelection();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::SelectAll)) {
        selectAll();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Escape) {
        clearSelection();
        event->accept();
        return;
    }
    const Qt::KeyboardModifiers mods = event->modifiers();
    const QString text = event->text();
    if (!text.isEmpty() && !(mods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) &&
        text.at(0).isPrint()) {
        emit typeAheadRequested(text);
        event->accept();
        return;
    }
    QQuickItem::keyPressEvent(event);
}

void TranscriptSelectionArea::updatePolish() { flushDragUpdate(); }

void TranscriptSelectionArea::flushDragUpdate() {
    if (!m_dragging || !m_movedBeyondDrag) {
        return;
    }
    const HitResult hit = hitTestScenePos(m_lastDragScenePos);
    if (!hit.valid) {
        return;
    }
    m_activeClipContainer = hit.unit ? hit.unit->clipContainer() : nullptr;

    castor::text::SelectionEndpoint newAnchor = m_range.anchor;
    castor::text::SelectionEndpoint newFocus = {hit.key, hit.offset};
    if (m_granularity == DragGranularity::Word || m_granularity == DragGranularity::Block) {
        int s = 0;
        int e = hit.unitLength;
        expandUnitRange(hit.unit, hit.offset, m_granularity, s, e);
        const castor::text::SelectionEndpoint segStart{hit.key, s};
        const castor::text::SelectionEndpoint segEnd{hit.key, e};
        if (segStart < m_anchorBaseStart) {
            newAnchor = m_anchorBaseEnd;
            newFocus = segStart;
        } else {
            newAnchor = m_anchorBaseStart;
            newFocus = segEnd;
        }
    }

    if (newAnchor == m_range.anchor && newFocus == m_range.focus) {
        return;
    }
    m_range.anchor = newAnchor;
    m_range.focus = newFocus;
    m_focusSnapshot = captureSnapshot(hit.unit);
    applySelectionDiff();
    markSelectionDirty();
}

void TranscriptSelectionArea::updateAutoscrollTimer() {
    if (m_dragging && m_movedBeyondDrag) {
        if (!m_autoscrollTimer.isActive()) {
            m_autoscrollTimer.start();
        }
    } else if (m_autoscrollTimer.isActive()) {
        m_autoscrollTimer.stop();
        m_autoscrollActive = false;
    }
}

void TranscriptSelectionArea::onAutoscrollTick() {
    if (!m_dragging || !m_movedBeyondDrag) {
        m_autoscrollTimer.stop();
        m_autoscrollActive = false;
        return;
    }

    bool scrolled = false;

    if (m_flickable && isEffectivelyVisibleUpTo(m_flickable, nullptr)) {
        const QRectF flickRect =
            m_flickable->mapRectToScene(QRectF(0, 0, m_flickable->width(), m_flickable->height()));
        qreal deltaY = 0.0;
        if (m_lastDragScenePos.y() < flickRect.top() + kVerticalAutoscrollMargin) {
            const qreal pen = (flickRect.top() + kVerticalAutoscrollMargin) - m_lastDragScenePos.y();
            deltaY = -qBound(2.0, pen * 0.35, 36.0);
        } else if (m_lastDragScenePos.y() > flickRect.bottom() - kVerticalAutoscrollMargin) {
            const qreal pen =
                m_lastDragScenePos.y() - (flickRect.bottom() - kVerticalAutoscrollMargin);
            deltaY = qBound(2.0, pen * 0.35, 36.0);
        }
        if (qAbs(deltaY) > 0.0) {
            const qreal originY = m_flickable->property("originY").toReal();
            const qreal topMargin = m_flickable->property("topMargin").toReal();
            const qreal bottomMargin = m_flickable->property("bottomMargin").toReal();
            const qreal contentHeight = m_flickable->property("contentHeight").toReal();
            const qreal contentY = m_flickable->property("contentY").toReal();
            const qreal minY = originY - topMargin;
            const qreal maxY =
                qMax(minY, originY + contentHeight - m_flickable->height() + bottomMargin);
            const qreal newY = qBound(minY, contentY + deltaY, maxY);
            if (qAbs(newY - contentY) > 0.25) {
                if (!m_autoscrollActive) {
                    m_autoscrollActive = true;
                    emit autoscrollStarted();
                }
                m_flickable->setProperty("contentY", newY);
                scrolled = true;
            }
        }
    }

    if (m_activeClipContainer && isEffectivelyVisibleUpTo(m_activeClipContainer, this)) {
        const qreal cw = m_activeClipContainer->property("contentWidth").toReal();
        const qreal w = m_activeClipContainer->width();
        if (cw > w + 0.5) {
            const QRectF clipRect =
                m_activeClipContainer->mapRectToScene(QRectF(0, 0, w, m_activeClipContainer->height()));
            qreal deltaX = 0.0;
            if (m_lastDragScenePos.x() < clipRect.left() + kHorizontalAutoscrollMargin) {
                const qreal pen =
                    (clipRect.left() + kHorizontalAutoscrollMargin) - m_lastDragScenePos.x();
                deltaX = -qBound(2.0, pen * 0.35, 28.0);
            } else if (m_lastDragScenePos.x() > clipRect.right() - kHorizontalAutoscrollMargin) {
                const qreal pen =
                    m_lastDragScenePos.x() - (clipRect.right() - kHorizontalAutoscrollMargin);
                deltaX = qBound(2.0, pen * 0.35, 28.0);
            }
            if (qAbs(deltaX) > 0.0) {
                const qreal cx = m_activeClipContainer->property("contentX").toReal();
                const qreal maxX = qMax(0.0, cw - w);
                const qreal newX = qBound(0.0, cx + deltaX, maxX);
                if (qAbs(newX - cx) > 0.25) {
                    m_activeClipContainer->setProperty("contentX", newX);
                    scrolled = true;
                }
            }
        }
    }

    if (scrolled) {
        polish();
    }
}

void TranscriptSelectionArea::applySelectionDiff() {
    for (auto &[key, unit] : m_units) {
        if (!unit) {
            continue;
        }
        const int len = unitDocumentLength(unit);
        const castor::text::UnitSlice next =
            hasSelection() ? m_range.sliceFor(key, len) : castor::text::UnitSlice{};
        if (next != unit->lastAppliedSlice()) {
            applyUnitVisualSlice(unit, next);
        }
    }
}

void TranscriptSelectionArea::applyUnitVisualSlice(TranscriptUnitAttached *unit,
                                                   const castor::text::UnitSlice &slice) {
    if (!unit) {
        return;
    }
    if (unit->role() == TranscriptUnit::Text) {
        if (QQuickItem *txt = unit->effectiveTextItem()) {
            if (slice.kind == castor::text::SliceKind::None || slice.isEmpty()) {
                QMetaObject::invokeMethod(txt, "deselect", Qt::DirectConnection);
            } else {
                const int len = unitDocumentLength(unit);
                const int start = (slice.kind == castor::text::SliceKind::Full)
                                      ? 0
                                      : qBound(0, slice.start, len);
                const int end = (slice.kind == castor::text::SliceKind::Full)
                                    ? len
                                    : qBound(0, slice.end, len);
                if (start < end) {
                    QMetaObject::invokeMethod(txt, "select", Qt::DirectConnection,
                                              Q_ARG(int, start), Q_ARG(int, end));
                } else {
                    QMetaObject::invokeMethod(txt, "deselect", Qt::DirectConnection);
                }
            }
        }
    }
    unit->setLastAppliedSlice(slice);
}

void TranscriptSelectionArea::clearAllVisualSlices() {
    for (auto &[key, unit] : m_units) {
        Q_UNUSED(key);
        if (unit && unit->lastAppliedSlice().kind != castor::text::SliceKind::None) {
            applyUnitVisualSlice(unit, {});
        }
    }
}

void TranscriptSelectionArea::markSelectionDirty(bool emitSignal) {
    m_exportDirty = true;
    const bool nowHas = hasSelection();
    if (emitSignal && (nowHas || m_lastHasSelection)) {
        m_lastHasSelection = nowHas;
        emit selectionChanged();
    } else {
        m_lastHasSelection = nowHas;
    }
}
