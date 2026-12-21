#include "app/ui/transcript_selection_area.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QMetaObject>
#include <QQuickTextDocument>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QVariantList>
#include <QVariantMap>
#include <limits>
#include <vector>

namespace {

QTextDocument *textDocumentForItem(QQuickItem *item) {
    if (!item) {
        return nullptr;
    }
    const QVariant docVar = item->property("textDocument");
    if (!docVar.isValid()) {
        return nullptr;
    }
    auto *qtd = qobject_cast<QQuickTextDocument *>(docVar.value<QObject *>());
    return qtd ? qtd->textDocument() : nullptr;
}

bool itemVisibleInArea(QQuickItem *item, const QQuickItem *area) {
    QQuickItem *cur = item;
    while (cur) {
        if (!cur->isVisible() || cur->opacity() <= 0.0) {
            return false;
        }
        if (cur == area) {
            return true;
        }
        cur = cur->parentItem();
    }
    return false;
}

QRectF unitEffectiveSceneRect(TranscriptUnitAttached *unit, QQuickItem *&outVisual) {
    outVisual = nullptr;
    if (!unit) {
        return {};
    }
    QQuickItem *visual = (unit->role() == TranscriptUnit::Text) ? unit->effectiveTextItem()
                                                                : unit->hostItem();
    if (!visual) {
        visual = unit->hostItem();
    }
    if (!visual || visual->width() <= 0.0 || visual->height() <= 0.0) {
        return {};
    }
    outVisual = visual;
    QRectF rect = visual->mapRectToScene(QRectF(0.0, 0.0, visual->width(), visual->height()));
    if (QQuickItem *clip = unit->clipContainer()) {
        if (clip->width() > 0.0 && clip->height() > 0.0) {
            const QRectF clipRect =
                clip->mapRectToScene(QRectF(0.0, 0.0, clip->width(), clip->height()));
            rect = rect.intersected(clipRect);
        }
    }
    return rect;
}

QPointF clampPointToRect(const QPointF &pt, const QRectF &rect) {
    if (rect.isEmpty()) {
        return pt;
    }
    const qreal insetX = qMin<qreal>(0.5, rect.width() * 0.25);
    const qreal insetY = qMin<qreal>(0.5, rect.height() * 0.25);
    return QPointF(qBound(rect.left() + insetX, pt.x(), rect.right() - insetX),
                   qBound(rect.top() + insetY, pt.y(), rect.bottom() - insetY));
}

int positionAtUnit(TranscriptUnitAttached *unit, const QPointF &scenePos, const QRectF &effRect,
                   int docLen) {
    if (!unit || unit->role() != TranscriptUnit::Text) {
        return (scenePos.y() >= effRect.center().y()) ? 1 : 0;
    }
    QQuickItem *txt = unit->effectiveTextItem();
    if (!txt) {
        return 0;
    }
    const QPointF clamped = clampPointToRect(scenePos, effRect);
    const QPointF local = txt->mapFromScene(clamped);
    int pos = 0;
    QMetaObject::invokeMethod(txt, "positionAt", Qt::DirectConnection, Q_RETURN_ARG(int, pos),
                              Q_ARG(qreal, local.x()), Q_ARG(qreal, local.y()));
    return qBound(0, pos, docLen);
}

castor::text::UnitKey unitKeyFromMap(const QVariantMap &map, bool *ok = nullptr) {
    if (ok) {
        *ok = false;
    }
    if (map.contains(QStringLiteral("valid")) && !map.value(QStringLiteral("valid")).toBool()) {
        return {};
    }
    const qint64 seq = map.value(QStringLiteral("messageSeq")).toLongLong();
    const int uid = map.value(QStringLiteral("unitId")).toInt();
    const int sub = map.value(QStringLiteral("sub")).toInt();
    if (seq <= 0 || uid < 0 || sub < 0) {
        return {};
    }
    if (ok) {
        *ok = true;
    }
    return castor::text::UnitKey{static_cast<std::uint64_t>(seq),
                                 static_cast<std::uint32_t>(uid),
                                 static_cast<std::uint32_t>(sub)};
}

castor::text::PieceKind toPieceKind(int value) {
    switch (value) {
    case static_cast<int>(castor::text::PieceKind::Code):
        return castor::text::PieceKind::Code;
    case static_cast<int>(castor::text::PieceKind::Diff):
        return castor::text::PieceKind::Diff;
    case static_cast<int>(castor::text::PieceKind::TableCell):
        return castor::text::PieceKind::TableCell;
    case static_cast<int>(castor::text::PieceKind::AtomicCard):
        return castor::text::PieceKind::AtomicCard;
    default:
        return castor::text::PieceKind::Prose;
    }
}

} // namespace

QString TranscriptSelectionArea::normalizeDocumentText(const QString &raw) {
    QString out = raw;
    for (QChar &ch : out) {
        const ushort code = ch.unicode();
        if (code == 0x00A0) {
            ch = QLatin1Char(' ');
        } else if (code == 0x2029 || code == 0x2028) {
            ch = QLatin1Char('\n');
        }
    }
    return out;
}

int TranscriptSelectionArea::unitDocumentLength(TranscriptUnitAttached *unit) {
    if (!unit) {
        return 0;
    }
    if (unit->role() == TranscriptUnit::Atomic) {
        return 1;
    }
    QQuickItem *txt = unit->effectiveTextItem();
    if (!txt) {
        return 0;
    }
    if (QTextDocument *doc = textDocumentForItem(txt)) {
        return qMax(0, doc->characterCount() - 1);
    }
    const QVariant lenVar = txt->property("length");
    return lenVar.isValid() ? qMax(0, lenVar.toInt()) : 0;
}

TranscriptSelectionArea::EndpointSnapshot
TranscriptSelectionArea::captureSnapshot(TranscriptUnitAttached *unit) {
    EndpointSnapshot snap;
    if (!unit) {
        return snap;
    }
    snap.key = unit->unitKey();
    snap.pieceKind = unit->pieceKind();
    snap.codeLanguage = unit->codeLanguage();
    snap.tableRow = unit->tableRow();
    snap.tableCol = unit->tableCol();
    snap.exportText = unit->exportText();
    snap.valid = snap.key.isValid();

    if (unit->role() == TranscriptUnit::Atomic) {
        snap.docLen = 1;
        snap.docPlainText = unit->exportText();
        return snap;
    }
    if (QTextDocument *doc = textDocumentForItem(unit->effectiveTextItem())) {
        snap.docPlainText = normalizeDocumentText(doc->toPlainText());
        snap.docLen = static_cast<int>(snap.docPlainText.size());
    } else {
        snap.docLen = unitDocumentLength(unit);
    }
    return snap;
}

QString TranscriptSelectionArea::linkAtUnit(TranscriptUnitAttached *unit, const QPointF &scenePos) {
    if (!unit || unit->role() != TranscriptUnit::Text) {
        return {};
    }
    QQuickItem *txt = unit->effectiveTextItem();
    if (!txt) {
        return {};
    }
    const QPointF local = txt->mapFromScene(scenePos);
    QString link;
    QMetaObject::invokeMethod(txt, "linkAt", Qt::DirectConnection, Q_RETURN_ARG(QString, link),
                              Q_ARG(qreal, local.x()), Q_ARG(qreal, local.y()));
    return link;
}

bool TranscriptSelectionArea::expandUnitRange(TranscriptUnitAttached *unit, int pos,
                                              DragGranularity gran, int &outStart, int &outEnd) {
    const int docLen = unitDocumentLength(unit);
    if (!unit || unit->role() == TranscriptUnit::Atomic) {
        outStart = 0;
        outEnd = 1;
        return true;
    }
    QTextDocument *doc = textDocumentForItem(unit->effectiveTextItem());
    if (!doc || docLen <= 0) {
        outStart = 0;
        outEnd = docLen;
        return false;
    }

    const int clampedPos = qBound(0, pos, docLen);
    QTextCursor cur(doc);
    cur.setPosition(clampedPos);
    if (gran == DragGranularity::Word) {
        cur.select(QTextCursor::WordUnderCursor);
    } else if (gran == DragGranularity::Block) {
        cur.movePosition(QTextCursor::StartOfBlock);
        cur.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
    }
    outStart = qBound(0, cur.selectionStart(), docLen);
    outEnd = qBound(outStart, cur.selectionEnd(), docLen);
    if (outStart == outEnd && clampedPos < docLen) {
        outStart = clampedPos;
        outEnd = clampedPos + 1;
    }
    return true;
}

TranscriptSelectionArea::HitResult
TranscriptSelectionArea::hitTestScenePos(const QPointF &scenePos) const {
    struct Candidate {
        TranscriptUnitAttached *unit = nullptr;
        castor::text::UnitKey key;
        QRectF rect;
    };
    std::vector<Candidate> visible;
    visible.reserve(m_units.size());

    TranscriptUnitAttached *directUnit = nullptr;
    QRectF directRect;
    qreal directArea = std::numeric_limits<qreal>::max();

    for (const auto &[key, unit] : m_units) {
        if (!unit || !key.isValid()) {
            continue;
        }
        QQuickItem *visual = nullptr;
        const QRectF effRect = unitEffectiveSceneRect(unit, visual);
        if (!visual || effRect.isEmpty() || !itemVisibleInArea(visual, this)) {
            continue;
        }
        visible.push_back(Candidate{unit, key, effRect});
        if (effRect.contains(scenePos)) {
            const qreal area = effRect.width() * effRect.height();
            if (area <= directArea) {
                directArea = area;
                directUnit = unit;
                directRect = effRect;
            }
        }
    }

    HitResult res;
    if (directUnit) {
        const int len = unitDocumentLength(directUnit);
        res.valid = true;
        res.unit = directUnit;
        res.key = directUnit->unitKey();
        res.unitLength = len;
        res.offset = positionAtUnit(directUnit, scenePos, directRect, len);
        res.directHit = true;
        return res;
    }

    if (visible.empty()) {
        return res;
    }

    // Prefer units sharing the pointer's vertical band (handles table rows and side margins).
    const Candidate *bestBand = nullptr;
    qreal bestBandDx = std::numeric_limits<qreal>::max();
    for (const Candidate &c : visible) {
        if (scenePos.y() >= c.rect.top() && scenePos.y() <= c.rect.bottom()) {
            const qreal dx = (scenePos.x() < c.rect.left())
                                 ? (c.rect.left() - scenePos.x())
                                 : qMax<qreal>(0.0, scenePos.x() - c.rect.right());
            if (dx < bestBandDx) {
                bestBandDx = dx;
                bestBand = &c;
            }
        }
    }
    if (bestBand) {
        const int len = unitDocumentLength(bestBand->unit);
        res.valid = true;
        res.unit = bestBand->unit;
        res.key = bestBand->key;
        res.unitLength = len;
        res.offset = positionAtUnit(bestBand->unit, scenePos, bestBand->rect, len);
        return res;
    }

    if (scenePos.y() <= visible.front().rect.top()) {
        const Candidate &c = visible.front();
        res.valid = true;
        res.unit = c.unit;
        res.key = c.key;
        res.unitLength = unitDocumentLength(c.unit);
        res.offset = 0;
        return res;
    }

    if (scenePos.y() >= visible.back().rect.bottom()) {
        const Candidate &c = visible.back();
        const int len = unitDocumentLength(c.unit);
        res.valid = true;
        res.unit = c.unit;
        res.key = c.key;
        res.unitLength = len;
        res.offset = len;
        return res;
    }

    // Vertical gap between mounted units: snap to the nearer vertical edge.
    const Candidate *prev = nullptr;
    const Candidate *next = nullptr;
    for (const Candidate &c : visible) {
        if (c.rect.bottom() <= scenePos.y()) {
            prev = &c;
        } else if (c.rect.top() >= scenePos.y() && !next) {
            next = &c;
            break;
        }
    }
    if (prev && next) {
        const qreal distPrev = scenePos.y() - prev->rect.bottom();
        const qreal distNext = next->rect.top() - scenePos.y();
        const Candidate &chosen = (distPrev <= distNext) ? *prev : *next;
        const int len = unitDocumentLength(chosen.unit);
        res.valid = true;
        res.unit = chosen.unit;
        res.key = chosen.key;
        res.unitLength = len;
        res.offset = (distPrev <= distNext) ? len : 0;
        return res;
    }

    const Candidate &fallback = prev ? *prev : visible.front();
    const int len = unitDocumentLength(fallback.unit);
    res.valid = true;
    res.unit = fallback.unit;
    res.key = fallback.key;
    res.unitLength = len;
    res.offset = prev ? len : 0;
    return res;
}

bool TranscriptSelectionArea::queryModelUnitBounds(castor::text::UnitKey &outFirst,
                                                   castor::text::UnitKey &outLast) const {
    if (!m_model) {
        return false;
    }
    const QMetaObject *mo = m_model->metaObject();
    if (mo->indexOfMethod("firstUnitKeyMap()") < 0 || mo->indexOfMethod("lastUnitKeyMap()") < 0) {
        return false;
    }
    QVariantMap firstMap;
    QVariantMap lastMap;
    if (!QMetaObject::invokeMethod(m_model, "firstUnitKeyMap", Qt::DirectConnection,
                                   Q_RETURN_ARG(QVariantMap, firstMap)) ||
        !QMetaObject::invokeMethod(m_model, "lastUnitKeyMap", Qt::DirectConnection,
                                   Q_RETURN_ARG(QVariantMap, lastMap))) {
        return false;
    }
    bool okFirst = false;
    bool okLast = false;
    outFirst = unitKeyFromMap(firstMap, &okFirst);
    outLast = unitKeyFromMap(lastMap, &okLast);
    return okFirst && okLast;
}

QVariantList
TranscriptSelectionArea::queryModelExportUnits(const castor::text::UnitKey &startKey,
                                               const castor::text::UnitKey &endKey) const {
    if (!m_model) {
        return {};
    }
    const QByteArray sig =
        QMetaObject::normalizedSignature("exportUnitsInRange(qint64,int,int,qint64,int,int)");
    if (m_model->metaObject()->indexOfMethod(sig.constData()) < 0) {
        return {};
    }
    QVariantList out;
    QMetaObject::invokeMethod(
        m_model, "exportUnitsInRange", Qt::DirectConnection, Q_RETURN_ARG(QVariantList, out),
        Q_ARG(qint64, static_cast<qint64>(startKey.messageSeq)),
        Q_ARG(int, static_cast<int>(startKey.unitId)), Q_ARG(int, static_cast<int>(startKey.sub)),
        Q_ARG(qint64, static_cast<qint64>(endKey.messageSeq)),
        Q_ARG(int, static_cast<int>(endKey.unitId)), Q_ARG(int, static_cast<int>(endKey.sub)));
    return out;
}

QString TranscriptSelectionArea::buildExportText() const {
    if (!hasSelection()) {
        return {};
    }
    const castor::text::SelectionEndpoint startEp = m_range.start();
    const castor::text::SelectionEndpoint endEp = m_range.end();
    const castor::text::UnitKey startKey = startEp.key;
    const castor::text::UnitKey endKey = endEp.key;

    std::map<castor::text::UnitKey, castor::text::ExportPiece> pieceMap;

    const QVariantList modelUnits = queryModelExportUnits(startKey, endKey);
    for (const QVariant &v : modelUnits) {
        const QVariantMap map = v.toMap();
        bool ok = false;
        const castor::text::UnitKey key = unitKeyFromMap(map, &ok);
        if (!ok || key < startKey || key > endKey) {
            continue;
        }
        castor::text::ExportPiece piece;
        piece.key = key;
        piece.kind = toPieceKind(map.value(QStringLiteral("pieceKind")).toInt());
        piece.fullUnit = true;
        piece.text = map.value(QStringLiteral("text")).toString().toStdString();
        piece.language = map.value(QStringLiteral("language")).toString().toStdString();
        piece.tableRow = map.value(QStringLiteral("tableRow"), -1).toInt();
        piece.tableCol = map.value(QStringLiteral("tableCol"), -1).toInt();
        pieceMap[key] = std::move(piece);
    }

    // Merge mounted units absent from the model (e.g. expanded reasoning or tool output).
    for (auto it = m_units.lower_bound(startKey); it != m_units.end() && it->first <= endKey; ++it) {
        const castor::text::UnitKey key = it->first;
        TranscriptUnitAttached *unit = it->second;
        if (!unit || pieceMap.contains(key)) {
            continue;
        }
        castor::text::ExportPiece piece;
        piece.key = key;
        piece.kind = toPieceKind(unit->pieceKind());
        piece.fullUnit = true;
        QString txt = unit->exportText();
        if (txt.isEmpty() && unit->role() == TranscriptUnit::Text) {
            if (QTextDocument *doc = textDocumentForItem(unit->effectiveTextItem())) {
                txt = normalizeDocumentText(doc->toPlainText());
            }
        }
        piece.text = txt.toStdString();
        piece.language = unit->codeLanguage().toStdString();
        piece.tableRow = unit->tableRow();
        piece.tableCol = unit->tableCol();
        pieceMap[key] = std::move(piece);
    }

    auto resolveEndpoint = [&](const castor::text::UnitKey &key) {
        QString docText;
        int docLen = 0;
        const EndpointSnapshot *snap = nullptr;
        if (m_anchorSnapshot.valid && m_anchorSnapshot.key == key) {
            snap = &m_anchorSnapshot;
        } else if (m_focusSnapshot.valid && m_focusSnapshot.key == key) {
            snap = &m_focusSnapshot;
        }

        TranscriptUnitAttached *mounted = nullptr;
        if (auto it = m_units.find(key); it != m_units.end()) {
            mounted = it->second;
        }

        if (mounted && mounted->role() == TranscriptUnit::Atomic) {
            docLen = 1;
        } else if (mounted) {
            if (QTextDocument *doc = textDocumentForItem(mounted->effectiveTextItem())) {
                docText = normalizeDocumentText(doc->toPlainText());
                docLen = static_cast<int>(docText.size());
            } else {
                docLen = unitDocumentLength(mounted);
            }
        } else if (snap) {
            docText = snap->docPlainText;
            docLen = snap->docLen;
        } else if (auto pit = pieceMap.find(key); pit != pieceMap.end()) {
            docText = QString::fromStdString(pit->second.text);
            docLen = static_cast<int>(docText.size());
        }

        const castor::text::UnitSlice slice = m_range.sliceFor(key, docLen);
        if (slice.kind == castor::text::SliceKind::None || slice.isEmpty()) {
            pieceMap.erase(key);
            return;
        }

        auto pit = pieceMap.find(key);
        if (pit == pieceMap.end()) {
            castor::text::ExportPiece created;
            created.key = key;
            if (mounted) {
                created.kind = toPieceKind(mounted->pieceKind());
                created.text = mounted->exportText().toStdString();
                created.language = mounted->codeLanguage().toStdString();
                created.tableRow = mounted->tableRow();
                created.tableCol = mounted->tableCol();
            } else if (snap) {
                created.kind = toPieceKind(snap->pieceKind);
                created.text = snap->exportText.toStdString();
                created.language = snap->codeLanguage.toStdString();
                created.tableRow = snap->tableRow;
                created.tableCol = snap->tableCol;
            }
            pit = pieceMap.emplace(key, std::move(created)).first;
        }

        if (slice.kind == castor::text::SliceKind::Partial &&
            !(mounted && mounted->role() == TranscriptUnit::Atomic) &&
            pit->second.kind != castor::text::PieceKind::AtomicCard) {
            const int s = qBound(0, slice.start, static_cast<int>(docText.size()));
            const int e = qBound(s, slice.end, static_cast<int>(docText.size()));
            QString frag = docText.mid(s, e - s);
            frag.remove(QChar(0x2009));
            frag.remove(QChar(0x200A));
            pit->second.fullUnit = false;
            pit->second.text = frag.toStdString();
        } else {
            pit->second.fullUnit = true;
            if (pit->second.text.empty() && !docText.isEmpty()) {
                QString fullClean = docText;
                fullClean.remove(QChar(0x2009));
                fullClean.remove(QChar(0x200A));
                pit->second.text = fullClean.toStdString();
            }
        }
    };

    resolveEndpoint(startKey);
    if (endKey != startKey) {
        resolveEndpoint(endKey);
    }

    std::vector<castor::text::ExportPiece> pieces;
    pieces.reserve(pieceMap.size());
    for (auto &[key, piece] : pieceMap) {
        Q_UNUSED(key);
        pieces.push_back(std::move(piece));
    }
    return QString::fromStdString(castor::text::stitchTranscriptExport(pieces));
}

QString TranscriptSelectionArea::copySelection() {
    const QString text = selectedText();
    if (text.isEmpty()) {
        return {};
    }
    if (QClipboard *cb = QGuiApplication::clipboard()) {
        cb->setText(text);
    }
    return text;
}

void TranscriptSelectionArea::selectAll() {
    castor::text::UnitKey firstKey;
    castor::text::UnitKey lastKey;
    if (!queryModelUnitBounds(firstKey, lastKey)) {
        if (m_units.empty()) {
            return;
        }
        firstKey = m_units.begin()->first;
        lastKey = m_units.rbegin()->first;
    }

    int lastLen = 1;
    if (auto it = m_units.find(lastKey); it != m_units.end() && it->second) {
        lastLen = unitDocumentLength(it->second);
    } else {
        const QVariantList tail = queryModelExportUnits(lastKey, lastKey);
        if (!tail.isEmpty()) {
            lastLen = qMax(1, static_cast<int>(
                                  tail.last().toMap().value(QStringLiteral("text")).toString().size()));
        }
    }

    m_range.anchor = {firstKey, 0};
    m_range.focus = {lastKey, lastLen};
    m_anchorBaseStart = m_range.anchor;
    m_anchorBaseEnd = m_range.anchor;
    m_anchorSnapshot = (m_units.contains(firstKey)) ? captureSnapshot(m_units[firstKey])
                                                    : EndpointSnapshot{};
    m_focusSnapshot =
        (m_units.contains(lastKey)) ? captureSnapshot(m_units[lastKey]) : EndpointSnapshot{};
    applySelectionDiff();
    markSelectionDirty();
}

void TranscriptSelectionArea::clearSelection() {
    stopDragging();
    const bool hadSelection = m_range.isValid() || m_lastHasSelection;
    m_range = {};
    m_anchorBaseStart = {};
    m_anchorBaseEnd = {};
    m_anchorSnapshot = {};
    m_focusSnapshot = {};
    m_clickCount = 0;
    m_lastClickTimestampMs = 0;
    m_pressedLink.clear();
    clearAllVisualSlices();
    markSelectionDirty(hadSelection);
}

void TranscriptSelectionArea::onMessageContentMutated(qint64 messageSeq,
                                                      int minUnitId,
                                                      int maxUnitId,
                                                      bool fullMessageReset) {
    if ((!hasSelection() && !m_dragging) || messageSeq <= 0) {
        return;
    }
    const std::uint64_t seq = static_cast<std::uint64_t>(messageSeq);
    const std::uint32_t minUid = static_cast<std::uint32_t>(qMax(0, minUnitId));
    const std::uint32_t maxUid = static_cast<std::uint32_t>(qMax(minUnitId, maxUnitId));

    if (m_range.isValid()) {
        const castor::text::UnitKey startKey = m_range.start().key;
        const castor::text::UnitKey endKey = m_range.end().key;
        if (seq < startKey.messageSeq || seq > endKey.messageSeq) {
            return;
        }
        if (seq == startKey.messageSeq && maxUid < startKey.unitId) {
            return;
        }
        if (seq == endKey.messageSeq && minUid > endKey.unitId) {
            return;
        }
    } else if (!m_dragging) {
        return;
    }

    auto clampEndpoint = [&](castor::text::SelectionEndpoint &ep, EndpointSnapshot &snap,
                             bool updateSnap) {
        if (!ep.isValid() || ep.key.messageSeq != seq || ep.key.unitId < minUid ||
            ep.key.unitId > maxUid) {
            return true;
        }
        if (auto it = m_units.find(ep.key); it != m_units.end() && it->second) {
            const int len = unitDocumentLength(it->second);
            ep.offset = qBound(0, ep.offset, len);
            if (updateSnap) {
                snap = captureSnapshot(it->second);
            }
            return true;
        }
        return false;
    };

    const bool anchorAlive = clampEndpoint(m_range.anchor, m_anchorSnapshot, true);
    const bool focusAlive = clampEndpoint(m_range.focus, m_focusSnapshot, true);
    (void)clampEndpoint(m_anchorBaseStart, m_anchorSnapshot, false);
    (void)clampEndpoint(m_anchorBaseEnd, m_anchorSnapshot, false);

    if (fullMessageReset && !m_dragging && (!anchorAlive || !focusAlive)) {
        scheduleDeferredVisualReapply();
        return;
    }

    if (m_dragging && m_movedBeyondDrag) {
        polish();
    }
    applySelectionDiff(true);
    scheduleDeferredVisualReapply();
    markSelectionDirty();
}

void TranscriptSelectionArea::applySelectionDiff(bool forceTextReapply) {
    for (auto &[key, unit] : m_units) {
        if (!unit) {
            continue;
        }
        const int len = unitDocumentLength(unit);
        const castor::text::UnitSlice next =
            hasSelection() ? m_range.sliceFor(key, len) : castor::text::UnitSlice{};
        const bool shouldForce = forceTextReapply && unit->role() == TranscriptUnit::Text &&
                                 next.kind != castor::text::SliceKind::None && !next.isEmpty();
        if (shouldForce || next != unit->lastAppliedSlice()) {
            applyUnitVisualSlice(unit, next);
        }
    }
}

void TranscriptSelectionArea::scheduleDeferredVisualReapply() {
    if (m_deferredReapplyQueued) {
        return;
    }
    m_deferredReapplyQueued = true;
    QMetaObject::invokeMethod(
        this,
        [this]() {
            m_deferredReapplyQueued = false;
            if (m_dragging && m_movedBeyondDrag) {
                flushDragUpdate();
            }
            if (hasSelection()) {
                applySelectionDiff(true);
                markSelectionDirty();
            }
        },
        Qt::QueuedConnection);
}
