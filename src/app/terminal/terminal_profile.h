#pragma once

#include <QFont>
#include <QObject>
#include <QString>
#include <QStringList>

struct TerminalPrefsData {
    QString source = QStringLiteral("default");
    QString shellCommand;
    QString fontFamily = QStringLiteral("Cascadia Mono");
    int fontSizePx = 14;
    QString fontWeightName = QStringLiteral("normal");
    QString cursorShape = QStringLiteral("bar");
};

/**
 * Terminal typography, cursor, and default shell preference model.
 *
 * Imports non-theme defaults (font face/size/weight, cursor shape, default
 * shell) from Windows Terminal's JSONC settings when present, then applies
 * user overrides persisted to terminal-prefs.json without overriding Castor's
 * color palette or surface styling.
 */
class TerminalProfile : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString source READ source NOTIFY changed)
    Q_PROPERTY(QString shellCommand READ shellCommand WRITE setShellCommand NOTIFY changed)
    Q_PROPERTY(QString fontFamily READ fontFamily WRITE setFontFamily NOTIFY changed)
    Q_PROPERTY(int fontSizePx READ fontSizePx WRITE setFontSizePx NOTIFY changed)
    Q_PROPERTY(QString fontWeightName READ fontWeightName WRITE setFontWeightName NOTIFY changed)
    Q_PROPERTY(int qtFontWeight READ qtFontWeight NOTIFY changed)
    Q_PROPERTY(QString cursorShape READ cursorShape WRITE setCursorShape NOTIFY changed)
    Q_PROPERTY(QStringList availableMonoFonts READ availableMonoFonts CONSTANT)

public:
    explicit TerminalProfile(const QString &dataDir = QString(), QObject *parent = nullptr);

    QString source() const { return m_data.source; }
    QString shellCommand() const { return m_data.shellCommand; }
    QString fontFamily() const { return m_data.fontFamily; }
    int fontSizePx() const { return m_data.fontSizePx; }
    QString fontWeightName() const { return m_data.fontWeightName; }
    int qtFontWeight() const;
    QString cursorShape() const { return m_data.cursorShape; }
    QStringList availableMonoFonts() const { return m_availableMonoFonts; }

    void setShellCommand(const QString &cmd);
    void setFontFamily(const QString &family);
    void setFontSizePx(int px);
    void setFontWeightName(const QString &weightName);
    void setCursorShape(const QString &shape);

    Q_INVOKABLE void reloadFromHost();
    Q_INVOKABLE void saveOverrides();

    static TerminalPrefsData detectHostDefaults();
    static TerminalPrefsData detectHostDefaultsUncached();
    static QFont::Weight parseWeight(const QString &name);
    static QString resolveInstalledMonoFamily(const QString &preferred);
    static void registerFontFallbacks(const QString &family);

signals:
    void changed();

private:
    void loadOverrides();
    QString overridesFilePath() const;

    QString m_dataDir;
    TerminalPrefsData m_data;
    QStringList m_availableMonoFonts;
};
