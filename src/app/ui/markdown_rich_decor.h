#pragma once

#include <QColor>
#include <QMetaObject>
#include <QPointer>
#include <QQuickItem>
#include <QRectF>
#include <QtQml/qqmlregistration.h>
#include <vector>

class QTextDocument;

/**
 * Pure GPU scene-graph decoration backdrop for Qt Quick TextEdit Markdown blocks.
 * Renders antialiased Material 3 rounded pills behind inline <code> runs (tightly framed
 * to glyph metrics rather than full 172% line height) and crisp vector M3 task checkboxes
 * over transparent task-marker anchors, with zero offscreen FBO texture allocations.
 */
class MarkdownRichDecor : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QQuickItem *targetText READ targetText WRITE setTargetText NOTIFY targetTextChanged)
    Q_PROPERTY(QColor codeFillColor READ codeFillColor WRITE setCodeFillColor NOTIFY styleChanged)
    Q_PROPERTY(QColor codeBorderColor READ codeBorderColor WRITE setCodeBorderColor NOTIFY styleChanged)
    Q_PROPERTY(QColor checkFillColor READ checkFillColor WRITE setCheckFillColor NOTIFY styleChanged)
    Q_PROPERTY(QColor checkGlyphColor READ checkGlyphColor WRITE setCheckGlyphColor NOTIFY styleChanged)
    Q_PROPERTY(QColor uncheckedBorderColor READ uncheckedBorderColor WRITE setUncheckedBorderColor NOTIFY styleChanged)
    Q_PROPERTY(qreal cornerRadius READ cornerRadius WRITE setCornerRadius NOTIFY styleChanged)
    Q_PROPERTY(qreal codePadX READ codePadX WRITE setCodePadX NOTIFY styleChanged)
    Q_PROPERTY(qreal codePadTop READ codePadTop WRITE setCodePadTop NOTIFY styleChanged)
    Q_PROPERTY(qreal codePadBottom READ codePadBottom WRITE setCodePadBottom NOTIFY styleChanged)
    Q_PROPERTY(qreal uiScale READ uiScale WRITE setUiScale NOTIFY styleChanged)

public:
    explicit MarkdownRichDecor(QQuickItem *parent = nullptr);
    ~MarkdownRichDecor() override;

    QQuickItem *targetText() const { return m_targetText; }
    void setTargetText(QQuickItem *item);

    QColor codeFillColor() const { return m_codeFillColor; }
    void setCodeFillColor(const QColor &c);

    QColor codeBorderColor() const { return m_codeBorderColor; }
    void setCodeBorderColor(const QColor &c);

    QColor checkFillColor() const { return m_checkFillColor; }
    void setCheckFillColor(const QColor &c);

    QColor checkGlyphColor() const { return m_checkGlyphColor; }
    void setCheckGlyphColor(const QColor &c);

    QColor uncheckedBorderColor() const { return m_uncheckedBorderColor; }
    void setUncheckedBorderColor(const QColor &c);

    qreal cornerRadius() const { return m_cornerRadius; }
    void setCornerRadius(qreal r);

    qreal codePadX() const { return m_codePadX; }
    void setCodePadX(qreal px);

    qreal codePadTop() const { return m_codePadTop; }
    void setCodePadTop(qreal px);

    qreal codePadBottom() const { return m_codePadBottom; }
    void setCodePadBottom(qreal px);

    qreal uiScale() const { return m_uiScale; }
    void setUiScale(qreal s);

signals:
    void targetTextChanged();
    void styleChanged();

protected:
    void componentComplete() override;
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    void updatePolish() override;
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) override;

private:
    struct CodePill {
        QRectF rect;
    };

    struct TaskBox {
        QRectF rect;
        bool checked = false;
    };

    void detachTarget();
    void attachDocument(QTextDocument *doc);
    void scheduleRebuild();

    QPointer<QQuickItem> m_targetText;
    QPointer<QTextDocument> m_doc;
    QList<QMetaObject::Connection> m_connections;

    QColor m_codeFillColor{255, 255, 255, 18};
    QColor m_codeBorderColor{255, 255, 255, 22};
    QColor m_checkFillColor{0xBF, 0xC7, 0xD5, 255};
    QColor m_checkGlyphColor{0x29, 0x31, 0x3C, 255};
    QColor m_uncheckedBorderColor{0x92, 0x90, 0x92, 255};
    qreal m_cornerRadius = 4.5;
    qreal m_codePadX = 4.2;
    qreal m_codePadTop = 1.6;
    qreal m_codePadBottom = 1.4;
    qreal m_uiScale = 1.0;

    std::vector<CodePill> m_pills;
    std::vector<TaskBox> m_boxes;
    bool m_dirtyGeometry = true;
};
