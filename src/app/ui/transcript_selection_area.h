#pragma once

#include "core/text/transcript_selection.h"

#include <QHash>
#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QQuickItem>
#include <QString>
#include <QTimer>
#include <QtQml/qqml.h>
#include <QtQml/qqmlregistration.h>
#include <cstdint>
#include <map>

class TranscriptSelectionArea;

/**
 * Per-unit selection metadata attached to transcript text items and atomic cards.
 * Auto-registers with the nearest ancestor TranscriptSelectionArea when visible
 * and assigned a positive messageSeq.
 */
class TranscriptUnitAttached : public QObject {
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(qint64 messageSeq READ messageSeq WRITE setMessageSeq NOTIFY keyChanged)
    Q_PROPERTY(int unitId READ unitId WRITE setUnitId NOTIFY keyChanged)
    Q_PROPERTY(int sub READ sub WRITE setSub NOTIFY keyChanged)
    Q_PROPERTY(int role READ role WRITE setRole NOTIFY configChanged)
    Q_PROPERTY(int pieceKind READ pieceKind WRITE setPieceKind NOTIFY configChanged)
    Q_PROPERTY(QString exportText READ exportText WRITE setExportText NOTIFY configChanged)
    Q_PROPERTY(QString codeLanguage READ codeLanguage WRITE setCodeLanguage NOTIFY configChanged)
    Q_PROPERTY(int tableRow READ tableRow WRITE setTableRow NOTIFY configChanged)
    Q_PROPERTY(int tableCol READ tableCol WRITE setTableCol NOTIFY configChanged)
    Q_PROPERTY(QQuickItem *textItem READ textItem WRITE setTextItem NOTIFY configChanged)
    Q_PROPERTY(QQuickItem *clipContainer READ clipContainer WRITE setClipContainer NOTIFY configChanged)
    Q_PROPERTY(bool selected READ selected NOTIFY selectedChanged)

public:
    explicit TranscriptUnitAttached(QObject *parent = nullptr);
    ~TranscriptUnitAttached() override;

    qint64 messageSeq() const { return m_messageSeq; }
    void setMessageSeq(qint64 seq);

    int unitId() const { return m_unitId; }
    void setUnitId(int id);

    int sub() const { return m_sub; }
    void setSub(int sub);

    int role() const { return m_role; }
    void setRole(int role);

    int pieceKind() const { return m_pieceKind; }
    void setPieceKind(int kind);

    QString exportText() const { return m_exportText; }
    void setExportText(const QString &text);

    QString codeLanguage() const { return m_codeLanguage; }
    void setCodeLanguage(const QString &lang);

    int tableRow() const { return m_tableRow; }
    void setTableRow(int row);

    int tableCol() const { return m_tableCol; }
    void setTableCol(int col);

    QQuickItem *textItem() const { return m_textItem; }
    void setTextItem(QQuickItem *item);

    QQuickItem *clipContainer() const { return m_clipContainer; }
    void setClipContainer(QQuickItem *item);

    bool selected() const { return m_lastAppliedSlice.kind != castor::text::SliceKind::None; }

    castor::text::UnitKey unitKey() const;
    QQuickItem *hostItem() const { return m_hostItem; }
    QQuickItem *effectiveTextItem() const;
    castor::text::UnitSlice lastAppliedSlice() const { return m_lastAppliedSlice; }
    void setLastAppliedSlice(const castor::text::UnitSlice &slice);
    void forceDetachFromArea(TranscriptSelectionArea *area);
    void syncRegistration();

signals:
    void keyChanged();
    void configChanged();
    void selectedChanged();

private:
    TranscriptSelectionArea *findAncestorArea() const;
    void unregisterCurrent();
    void scheduleRegistrationRetry();

    QPointer<QQuickItem> m_hostItem;
    QPointer<QQuickItem> m_textItem;
    QPointer<QQuickItem> m_clipContainer;
    QPointer<TranscriptSelectionArea> m_area;
    qint64 m_messageSeq = 0;
    int m_unitId = 0;
    int m_sub = 0;
    int m_role = 0;
    int m_pieceKind = 0;
    QString m_exportText;
    QString m_codeLanguage;
    int m_tableRow = -1;
    int m_tableCol = -1;
    castor::text::UnitSlice m_lastAppliedSlice{};
    bool m_retryQueued = false;
};

/**
 * Attached-property namespace exposing TranscriptUnit.Role and TranscriptUnit.PieceKind.
 */
class TranscriptUnit : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("TranscriptUnit is an attached property")
    QML_ATTACHED(TranscriptUnitAttached)

public:
    enum Role {
        Text = 0,
        Atomic = 1,
    };
    Q_ENUM(Role)

    enum PieceKind {
        Prose = 0,
        Code = 1,
        Diff = 2,
        TableCell = 3,
        AtomicCard = 4,
    };
    Q_ENUM(PieceKind)

    explicit TranscriptUnit(QObject *parent = nullptr) : QObject(parent) {}

    static TranscriptUnitAttached *qmlAttachedProperties(QObject *object);
};

QML_DECLARE_TYPEINFO(TranscriptUnit, QML_HAS_ATTACHED_PROPERTIES)

/**
 * Top-level selection controller coordinating drag, click-count, Shift+Click,
 * link activation, edge auto-scroll, virtualization-safe endpoint snapshots,
 * and semantic clipboard export across all descendant TranscriptUnit items.
 */
class TranscriptSelectionArea : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject *model READ model WRITE setModel NOTIFY modelChanged)
    Q_PROPERTY(QQuickItem *flickable READ flickable WRITE setFlickable NOTIFY flickableChanged)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectionChanged)
    Q_PROPERTY(bool dragging READ dragging NOTIFY draggingChanged)
    Q_PROPERTY(int unitCount READ unitCount NOTIFY unitCountChanged)
    Q_PROPERTY(QString selectedText READ selectedText NOTIFY selectionChanged)

public:
    struct EndpointSnapshot {
        castor::text::UnitKey key;
        QString docPlainText;
        int docLen = 0;
        int pieceKind = 0;
        QString codeLanguage;
        int tableRow = -1;
        int tableCol = -1;
        QString exportText;
        bool valid = false;
    };

    struct HitResult {
        bool valid = false;
        TranscriptUnitAttached *unit = nullptr;
        castor::text::UnitKey key;
        std::int32_t offset = 0;
        int unitLength = 0;
        bool directHit = false;
        QString link;
    };

    explicit TranscriptSelectionArea(QQuickItem *parent = nullptr);
    ~TranscriptSelectionArea() override;

    QObject *model() const { return m_model; }
    void setModel(QObject *model);

    QQuickItem *flickable() const { return m_flickable; }
    void setFlickable(QQuickItem *flickable);

    bool hasSelection() const { return m_range.isValid() && !m_range.isEmpty(); }
    bool dragging() const { return m_dragging; }
    int unitCount() const { return static_cast<int>(m_units.size()); }
    QString selectedText() const;

    Q_INVOKABLE QString copySelection();
    Q_INVOKABLE void selectAll();
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE void notifyContentScrolled();

    void registerUnit(TranscriptUnitAttached *unit);
    void unregisterUnit(TranscriptUnitAttached *unit, const castor::text::UnitKey &key);
    void updateUnitTextItemIndex(TranscriptUnitAttached *unit);

signals:
    void modelChanged();
    void flickableChanged();
    void selectionChanged();
    void draggingChanged();
    void unitCountChanged();
    void autoscrollStarted();
    void linkActivated(const QString &url);
    void typeAheadRequested(const QString &text);
    void interactionActivated();

protected:
    bool childMouseEventFilter(QQuickItem *item, QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseUngrabEvent() override;
    void keyPressEvent(QKeyEvent *event) override;
    void updatePolish() override;

private slots:
    void onMessageContentMutated(qint64 messageSeq,
                                 int minUnitId,
                                 int maxUnitId,
                                 bool fullMessageReset);
    void onModelStructureReset();
    void onAutoscrollTick();

private:
    enum class DragGranularity {
        Char = 0,
        Word = 1,
        Block = 2,
    };

    bool isInteractiveControl(QQuickItem *item) const;
    bool shouldConsumePress(QQuickItem *target, TranscriptUnitAttached **outUnit) const;
    void handlePress(const QPointF &scenePos, Qt::KeyboardModifiers mods, quint64 timestampMs);
    void flushDragUpdate();
    void applySelectionDiff(bool forceTextReapply = false);
    void scheduleDeferredVisualReapply();
    void applyUnitVisualSlice(TranscriptUnitAttached *unit, const castor::text::UnitSlice &slice);
    void clearAllVisualSlices();
    void markSelectionDirty(bool emitSignal = true);
    void stopDragging();
    void updateAutoscrollTimer();
    void reconnectModelSignals();
    void disconnectModelSignals();

    // Implemented in transcript_selection_export.cpp
    static QString normalizeDocumentText(const QString &raw);
    static int unitDocumentLength(TranscriptUnitAttached *unit);
    static EndpointSnapshot captureSnapshot(TranscriptUnitAttached *unit);
    static QString linkAtUnit(TranscriptUnitAttached *unit, const QPointF &scenePos);
    static bool expandUnitRange(TranscriptUnitAttached *unit, int pos, DragGranularity gran,
                                int &outStart, int &outEnd);
    HitResult hitTestScenePos(const QPointF &scenePos) const;
    QString buildExportText() const;
    bool queryModelUnitBounds(castor::text::UnitKey &outFirst,
                              castor::text::UnitKey &outLast) const;
    QVariantList queryModelExportUnits(const castor::text::UnitKey &startKey,
                                       const castor::text::UnitKey &endKey) const;

    QPointer<QObject> m_model;
    QPointer<QQuickItem> m_flickable;
    QList<QMetaObject::Connection> m_modelConnections;

    std::map<castor::text::UnitKey, TranscriptUnitAttached *> m_units;
    QHash<QQuickItem *, TranscriptUnitAttached *> m_textItemToUnit;
    QHash<QQuickItem *, TranscriptUnitAttached *> m_hostItemToUnit;

    castor::text::SelectionRange m_range{};
    castor::text::SelectionEndpoint m_anchorBaseStart{};
    castor::text::SelectionEndpoint m_anchorBaseEnd{};
    EndpointSnapshot m_anchorSnapshot;
    EndpointSnapshot m_focusSnapshot;

    bool m_dragging = false;
    bool m_movedBeyondDrag = false;
    bool m_autoscrollActive = false;
    DragGranularity m_granularity = DragGranularity::Char;
    int m_clickCount = 0;
    quint64 m_lastClickTimestampMs = 0;
    QPointF m_lastClickScenePos;
    QPointF m_pressScenePos;
    QPointF m_lastDragScenePos;
    QString m_pressedLink;
    QPointer<QQuickItem> m_activeClipContainer;
    QTimer m_autoscrollTimer;

    mutable bool m_exportDirty = true;
    mutable QString m_cachedExportText;
    bool m_lastHasSelection = false;
    bool m_deferredReapplyQueued = false;
};
