#pragma once

#include "core/json/markdown_style_docs.h"
#include "core/text/syntax_html.h"

#include <QFileSystemWatcher>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>

namespace castor::text {

// Resolved Markdown prose palette, syntax palette, and typography metrics for one polarity.
struct MarkdownRenderStyle {
    QString heading;
    QString body;
    QString quote;
    QString strong;
    QString italic;
    QString codeBg;
    QString codeFg;
    QString link;
    QString border;
    QString borderSoft;
    QString borderStrong;
    QString tableHeaderBg;
    QString marker;
    QString nestedMarker;
    QString taskChecked;
    QString taskUnchecked;
    SyntaxPalette syntax;
    castor::json::MarkdownTypographyDoc typography;
};

/**
 * Thread-safe process-wide registry holding the active Markdown style sheet.
 * Loads bundled defaults from `qrc:/themes/markdown-style.json` (with repo-file
 * fallback for headless tests) and merges optional user overrides from
 * `<dataDir>/markdown-style.json`.
 */
class MarkdownStyleRegistry {
public:
    static void setDataDir(const QString &dataDir);
    static QString configPath();
    static bool reload();
    static bool setPreset(const QString &preset);
    static bool resetUserOverride();
    static QString activePreset();
    static MarkdownRenderStyle activeStyle(bool dark);
    static castor::json::MarkdownTypographyDoc activeTypography();
};

/**
 * QML-facing controller for config-driven Markdown styling and live file hot-reload.
 * Watches `<dataDir>/markdown-style.json` and emits styleChanged() whenever the user
 * edits the config file or switches presets.
 */
class MarkdownStyleController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString preset READ preset WRITE setPreset NOTIFY styleChanged)
    Q_PROPERTY(QString configPath READ configPath CONSTANT)
    Q_PROPERTY(int revision READ revision NOTIFY styleChanged)
    Q_PROPERTY(int codeLineHeightPercent READ codeLineHeightPercent NOTIFY styleChanged)
    Q_PROPERTY(qreal inlineCodeCornerRadius READ inlineCodeCornerRadius NOTIFY styleChanged)
    Q_PROPERTY(qreal inlineCodePadX READ inlineCodePadX NOTIFY styleChanged)
    Q_PROPERTY(qreal inlineCodePadTop READ inlineCodePadTop NOTIFY styleChanged)
    Q_PROPERTY(qreal inlineCodePadBottom READ inlineCodePadBottom NOTIFY styleChanged)
    Q_PROPERTY(int blockSpacingDoc READ blockSpacingDoc NOTIFY styleChanged)
    Q_PROPERTY(int blockSpacingChat READ blockSpacingChat NOTIFY styleChanged)
    Q_PROPERTY(int docMaxWidth READ docMaxWidth NOTIFY styleChanged)
    Q_PROPERTY(int headingWeight READ headingWeight NOTIFY styleChanged)
    Q_PROPERTY(QVariantList headingTopGapsDoc READ headingTopGapsDoc NOTIFY styleChanged)
    Q_PROPERTY(QVariantList headingTopGapsChat READ headingTopGapsChat NOTIFY styleChanged)

public:
    explicit MarkdownStyleController(const QString &dataDir = QString(), QObject *parent = nullptr);

    QString preset() const;
    void setPreset(const QString &preset);
    QString configPath() const;
    int revision() const { return m_revision; }

    int codeLineHeightPercent() const;
    qreal inlineCodeCornerRadius() const;
    qreal inlineCodePadX() const;
    qreal inlineCodePadTop() const;
    qreal inlineCodePadBottom() const;
    int blockSpacingDoc() const;
    int blockSpacingChat() const;
    int docMaxWidth() const;
    int headingWeight() const;
    QVariantList headingTopGapsDoc() const;
    QVariantList headingTopGapsChat() const;

    Q_INVOKABLE bool reload();
    Q_INVOKABLE bool resetToDefaults();

signals:
    void styleChanged();

private:
    void refreshWatchTargets();
    void scheduleReload();

    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
    QString m_dataDir;
    int m_revision = 1;
};

} // namespace castor::text
