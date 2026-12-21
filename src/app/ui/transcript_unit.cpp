#include "app/ui/transcript_selection_area.h"

#include <QMetaObject>
#include <QQuickWindow>

TranscriptUnitAttached::TranscriptUnitAttached(QObject *parent)
    : QObject(parent), m_hostItem(qobject_cast<QQuickItem *>(parent)) {
    if (m_hostItem) {
        connect(m_hostItem, &QQuickItem::parentChanged, this,
                &TranscriptUnitAttached::syncRegistration);
        connect(m_hostItem, &QQuickItem::windowChanged, this,
                [this](QQuickWindow *) { syncRegistration(); });
        connect(m_hostItem, &QQuickItem::visibleChanged, this,
                &TranscriptUnitAttached::syncRegistration);
        connect(m_hostItem, &QObject::destroyed, this, [this]() {
            unregisterCurrent();
            m_hostItem = nullptr;
        });
    }
    QMetaObject::invokeMethod(this, [this]() { syncRegistration(); }, Qt::QueuedConnection);
}

TranscriptUnitAttached::~TranscriptUnitAttached() { unregisterCurrent(); }

void TranscriptUnitAttached::setMessageSeq(qint64 seq) {
    if (m_messageSeq == seq) {
        return;
    }
    unregisterCurrent();
    m_messageSeq = seq;
    emit keyChanged();
    syncRegistration();
}

void TranscriptUnitAttached::setUnitId(int id) {
    if (m_unitId == id) {
        return;
    }
    unregisterCurrent();
    m_unitId = id;
    emit keyChanged();
    syncRegistration();
}

void TranscriptUnitAttached::setSub(int sub) {
    if (m_sub == sub) {
        return;
    }
    unregisterCurrent();
    m_sub = sub;
    emit keyChanged();
    syncRegistration();
}

void TranscriptUnitAttached::setRole(int role) {
    if (m_role == role) {
        return;
    }
    m_role = role;
    emit configChanged();
}

void TranscriptUnitAttached::setPieceKind(int kind) {
    if (m_pieceKind == kind) {
        return;
    }
    m_pieceKind = kind;
    emit configChanged();
}

void TranscriptUnitAttached::setExportText(const QString &text) {
    if (m_exportText == text) {
        return;
    }
    m_exportText = text;
    emit configChanged();
}

void TranscriptUnitAttached::setCodeLanguage(const QString &lang) {
    if (m_codeLanguage == lang) {
        return;
    }
    m_codeLanguage = lang;
    emit configChanged();
}

void TranscriptUnitAttached::setTableRow(int row) {
    if (m_tableRow == row) {
        return;
    }
    m_tableRow = row;
    emit configChanged();
}

void TranscriptUnitAttached::setTableCol(int col) {
    if (m_tableCol == col) {
        return;
    }
    m_tableCol = col;
    emit configChanged();
}

void TranscriptUnitAttached::setTextItem(QQuickItem *item) {
    if (m_textItem == item) {
        return;
    }
    m_textItem = item;
    if (m_area) {
        m_area->updateUnitTextItemIndex(this);
    }
    emit configChanged();
}

void TranscriptUnitAttached::setClipContainer(QQuickItem *item) {
    if (m_clipContainer == item) {
        return;
    }
    m_clipContainer = item;
    emit configChanged();
}

castor::text::UnitKey TranscriptUnitAttached::unitKey() const {
    if (m_messageSeq <= 0 || m_unitId < 0 || m_sub < 0) {
        return {};
    }
    return castor::text::UnitKey{static_cast<std::uint64_t>(m_messageSeq),
                                 static_cast<std::uint32_t>(m_unitId),
                                 static_cast<std::uint32_t>(m_sub)};
}

QQuickItem *TranscriptUnitAttached::effectiveTextItem() const {
    if (m_textItem) {
        return m_textItem;
    }
    if (m_hostItem && m_hostItem->metaObject()->indexOfProperty("textDocument") >= 0) {
        return m_hostItem;
    }
    return nullptr;
}

void TranscriptUnitAttached::setLastAppliedSlice(const castor::text::UnitSlice &slice) {
    if (m_lastAppliedSlice == slice) {
        return;
    }
    const bool wasSelected = selected();
    m_lastAppliedSlice = slice;
    if (wasSelected != selected()) {
        emit selectedChanged();
    }
}

void TranscriptUnitAttached::forceDetachFromArea(TranscriptSelectionArea *area) {
    if (m_area == area) {
        m_area = nullptr;
        setLastAppliedSlice({});
    }
}

TranscriptSelectionArea *TranscriptUnitAttached::findAncestorArea() const {
    if (!m_hostItem) {
        return nullptr;
    }
    QQuickItem *cur = m_hostItem->parentItem();
    while (cur) {
        if (auto *area = qobject_cast<TranscriptSelectionArea *>(cur)) {
            return area;
        }
        cur = cur->parentItem();
    }
    return nullptr;
}

void TranscriptUnitAttached::unregisterCurrent() {
    if (m_area) {
        m_area->unregisterUnit(this, unitKey());
        m_area = nullptr;
        setLastAppliedSlice({});
    }
}

void TranscriptUnitAttached::scheduleRegistrationRetry() {
    if (m_retryQueued || !m_hostItem) {
        return;
    }
    m_retryQueued = true;
    QMetaObject::invokeMethod(
        this,
        [this]() {
            m_retryQueued = false;
            syncRegistration();
        },
        Qt::QueuedConnection);
}

void TranscriptUnitAttached::syncRegistration() {
    if (!m_hostItem || m_messageSeq <= 0) {
        unregisterCurrent();
        return;
    }
    TranscriptSelectionArea *target = findAncestorArea();
    if (!target) {
        unregisterCurrent();
        if (m_hostItem->window()) {
            scheduleRegistrationRetry();
        }
        return;
    }
    if (m_area && m_area != target) {
        unregisterCurrent();
    }
    m_area = target;
    target->registerUnit(this);
}

TranscriptUnitAttached *TranscriptUnit::qmlAttachedProperties(QObject *object) {
    return new TranscriptUnitAttached(object);
}
