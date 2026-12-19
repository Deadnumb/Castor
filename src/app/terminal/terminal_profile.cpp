#include "terminal_profile.h"

#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>

namespace {

// Strip C++/JSONC comments and trailing commas outside string literals so Windows Terminal settings.json parses reliably.
QByteArray sanitizeJsonc(const QByteArray &raw)
{
    QByteArray out;
    out.reserve(raw.size());
    bool inStr = false;
    bool escaped = false;
    const int n = raw.size();
    for (int i = 0; i < n; ++i) {
        const char ch = raw[i];
        if (inStr) {
            out.append(ch);
            if (escaped) {
                escaped = false;
            } else if (ch == '\\') {
                escaped = true;
            } else if (ch == '"') {
                inStr = false;
            }
            continue;
        }
        if (ch == '"') {
            inStr = true;
            out.append(ch);
            continue;
        }
        if (ch == '/' && i + 1 < n && raw[i + 1] == '/') {
            i += 2;
            while (i < n && raw[i] != '\n') ++i;
            if (i < n) out.append('\n');
            continue;
        }
        if (ch == '/' && i + 1 < n && raw[i + 1] == '*') {
            i += 2;
            while (i + 1 < n && !(raw[i] == '*' && raw[i + 1] == '/')) ++i;
            ++i;
            continue;
        }
        out.append(ch);
    }

    // Remove trailing commas before '}' or ']'
    QByteArray clean;
    clean.reserve(out.size());
    inStr = false;
    escaped = false;
    const int m = out.size();
    for (int i = 0; i < m; ++i) {
        const char ch = out[i];
        if (inStr) {
            clean.append(ch);
            if (escaped) escaped = false;
            else if (ch == '\\') escaped = true;
            else if (ch == '"') inStr = false;
            continue;
        }
        if (ch == '"') {
            inStr = true;
            clean.append(ch);
            continue;
        }
        if (ch == ',') {
            int j = i + 1;
            while (j < m && (out[j] == ' ' || out[j] == '\t' || out[j] == '\r' || out[j] == '\n')) ++j;
            if (j < m && (out[j] == '}' || out[j] == ']')) {
                continue;
            }
        }
        clean.append(ch);
    }
    return clean;
}

QString normalizeWeightName(const QString &raw)
{
    const QString w = raw.trimmed().toLower();
    if (w == QLatin1String("thin") || w == QLatin1String("extra-light") || w == QLatin1String("light")) {
        return QStringLiteral("light");
    }
    if (w == QLatin1String("medium")) {
        return QStringLiteral("medium");
    }
    if (w == QLatin1String("semi-bold") || w == QLatin1String("semibold") || w == QLatin1String("demibold")) {
        return QStringLiteral("demibold");
    }
    if (w == QLatin1String("bold") || w == QLatin1String("extra-bold") || w == QLatin1String("black")) {
        return QStringLiteral("bold");
    }
    return QStringLiteral("normal");
}

QString normalizeCursorShape(const QString &raw)
{
    const QString s = raw.trimmed().toLower();
    if (s == QLatin1String("block") || s == QLatin1String("filledbox") || s == QLatin1String("vintage")) {
        return QStringLiteral("block");
    }
    if (s == QLatin1String("underline") || s == QLatin1String("underscore")) {
        return QStringLiteral("underline");
    }
    if (s == QLatin1String("bar") || s == QLatin1String("beam")) {
        return QStringLiteral("bar");
    }
    return QStringLiteral("bar");
}

QString resolveInstalledMonoFamily(const QString &preferred)
{
    const QStringList families = QFontDatabase::families();
    auto findMatch = [&](const QString &name) -> QString {
        if (name.trimmed().isEmpty()) return QString();
        for (const QString &f : families) {
            if (f.compare(name, Qt::CaseInsensitive) == 0) return f;
        }
        // Handle WT Nerd Font alias mismatches like "CaskaydiaCove Nerd Font" -> "CaskaydiaCove NFM"
        if (name.contains(QStringLiteral("Nerd Font"), Qt::CaseInsensitive)) {
            QString shortNf = name;
            shortNf.replace(QStringLiteral("Nerd Font Mono"), QStringLiteral("NFM"), Qt::CaseInsensitive);
            shortNf.replace(QStringLiteral("Nerd Font"), QStringLiteral("NF"), Qt::CaseInsensitive);
            for (const QString &f : families) {
                if (f.compare(shortNf, Qt::CaseInsensitive) == 0) return f;
            }
            const QString nfm = shortNf + QStringLiteral("M");
            for (const QString &f : families) {
                if (f.compare(nfm, Qt::CaseInsensitive) == 0) return f;
            }
        }
        return QString();
    };

    if (const QString exact = findMatch(preferred); !exact.isEmpty()) {
        return exact;
    }

    const QStringList fallbacks = {
        QStringLiteral("Monaspace Xenon NF"),
        QStringLiteral("CaskaydiaCove NFM"),
        QStringLiteral("CaskaydiaCove NF"),
        QStringLiteral("Cascadia Mono"),
        QStringLiteral("Cascadia Code"),
        QStringLiteral("JetBrains Mono"),
        QStringLiteral("Consolas")
    };
    for (const QString &cand : fallbacks) {
        if (const QString m = findMatch(cand); !m.isEmpty()) return m;
    }
    return QStringLiteral("Consolas");
}

QString resolveShellFromProfileObj(const QJsonObject &prof)
{
    const QString source = prof.value(QStringLiteral("source")).toString();
    const QString cmd = prof.value(QStringLiteral("commandline")).toString().trimmed();
    const QString name = prof.value(QStringLiteral("name")).toString();

    if (source.compare(QStringLiteral("Windows.Terminal.PowershellCore"), Qt::CaseInsensitive) == 0 ||
        name.contains(QStringLiteral("PowerShell 7"), Qt::CaseInsensitive)) {
        const QString pwsh = QStandardPaths::findExecutable(QStringLiteral("pwsh"));
        if (!pwsh.isEmpty()) {
            return QStringLiteral("\"%1\" -NoLogo").arg(QDir::toNativeSeparators(pwsh));
        }
    }
    if (!cmd.isEmpty()) {
        return cmd;
    }
    return QString();
}

QStringList collectMonoFonts()
{
    QStringList result;
    const QStringList preferred = {
        QStringLiteral("Monaspace Xenon NF"),
        QStringLiteral("CaskaydiaCove NFM"),
        QStringLiteral("CaskaydiaCove NF"),
        QStringLiteral("Cascadia Mono"),
        QStringLiteral("Cascadia Code"),
        QStringLiteral("JetBrains Mono"),
        QStringLiteral("Fira Code"),
        QStringLiteral("Consolas")
    };
    const QStringList all = QFontDatabase::families();
    for (const QString &p : preferred) {
        for (const QString &f : all) {
            if (f.compare(p, Qt::CaseInsensitive) == 0 && !result.contains(f)) {
                result.append(f);
            }
        }
    }
    for (const QString &f : all) {
        if (QFontDatabase::isFixedPitch(f) && !result.contains(f) && !f.startsWith(QLatin1Char('@'))) {
            result.append(f);
            if (result.size() >= 16) break;
        }
    }
    if (result.isEmpty()) {
        result.append(QStringLiteral("Consolas"));
    }
    return result;
}

} // namespace

QFont::Weight TerminalProfile::parseWeight(const QString &name)
{
    const QString w = normalizeWeightName(name);
    if (w == QLatin1String("light")) return QFont::Light;
    if (w == QLatin1String("medium")) return QFont::Medium;
    if (w == QLatin1String("demibold")) return QFont::DemiBold;
    if (w == QLatin1String("bold")) return QFont::Bold;
    return QFont::Normal;
}

TerminalPrefsData TerminalProfile::detectHostDefaults()
{
    static const TerminalPrefsData s_cached = detectHostDefaultsUncached();
    return s_cached;
}

TerminalPrefsData TerminalProfile::detectHostDefaultsUncached()
{
    TerminalPrefsData data;

#ifdef Q_OS_WIN
    const QString localAppData = qEnvironmentVariable("LOCALAPPDATA");
    if (!localAppData.isEmpty()) {
        const QStringList wtCandidates = {
            QDir(localAppData).filePath(QStringLiteral("Packages/Microsoft.WindowsTerminal_8wekyb3d8bbwe/LocalState/settings.json")),
            QDir(localAppData).filePath(QStringLiteral("Packages/Microsoft.WindowsTerminalPreview_8wekyb3d8bbwe/LocalState/settings.json")),
            QDir(localAppData).filePath(QStringLiteral("Microsoft/Windows Terminal/settings.json")),
        };

        for (const QString &path : wtCandidates) {
            QFile f(path);
            if (!f.exists() || !f.open(QIODevice::ReadOnly)) continue;

            const QByteArray clean = sanitizeJsonc(f.readAll());
            QJsonParseError err{};
            const QJsonDocument doc = QJsonDocument::fromJson(clean, &err);
            if (err.error != QJsonParseError::NoError || !doc.isObject()) continue;

            const QJsonObject root = doc.object();
            const QString defaultGuid = root.value(QStringLiteral("defaultProfile")).toString();
            const QJsonObject profiles = root.value(QStringLiteral("profiles")).toObject();
            const QJsonObject defaults = profiles.value(QStringLiteral("defaults")).toObject();

            QJsonObject activeProfile;
            const QJsonArray list = profiles.value(QStringLiteral("list")).toArray();
            for (const QJsonValue &val : list) {
                const QJsonObject obj = val.toObject();
                if (!defaultGuid.isEmpty() &&
                    obj.value(QStringLiteral("guid")).toString().compare(defaultGuid, Qt::CaseInsensitive) == 0) {
                    activeProfile = obj;
                    break;
                }
            }

            // Read ONLY safe, non-conflicting preferences (font face/size/weight, cursor shape, default shell).
            // Deliberately skip colorScheme, background, and opacity so WT themes never clash with Castor skins.
            auto readFontObj = [](const QJsonObject &obj) -> QJsonObject {
                return obj.value(QStringLiteral("font")).toObject();
            };
            const QJsonObject defFont = readFontObj(defaults);
            const QJsonObject profFont = readFontObj(activeProfile);

            QString face = profFont.value(QStringLiteral("face")).toString();
            if (face.isEmpty()) face = activeProfile.value(QStringLiteral("fontFace")).toString();
            if (face.isEmpty()) face = defFont.value(QStringLiteral("face")).toString();
            if (face.isEmpty()) face = defaults.value(QStringLiteral("fontFace")).toString();

            double ptSize = profFont.value(QStringLiteral("size")).toDouble(0.0);
            if (ptSize <= 0.0) ptSize = activeProfile.value(QStringLiteral("fontSize")).toDouble(0.0);
            if (ptSize <= 0.0) ptSize = defFont.value(QStringLiteral("size")).toDouble(0.0);
            if (ptSize <= 0.0) ptSize = defaults.value(QStringLiteral("fontSize")).toDouble(0.0);

            QString weight = profFont.value(QStringLiteral("weight")).toString();
            if (weight.isEmpty()) weight = defFont.value(QStringLiteral("weight")).toString();

            QString cursor = activeProfile.value(QStringLiteral("cursorShape")).toString();
            if (cursor.isEmpty()) cursor = defaults.value(QStringLiteral("cursorShape")).toString();

            data.source = QStringLiteral("windows-terminal");
            if (!face.isEmpty()) {
                data.fontFamily = resolveInstalledMonoFamily(face);
            }
            if (ptSize >= 7.0 && ptSize <= 28.0) {
                // Match Windows Terminal visual cell density cleanly
                data.fontSizePx = std::clamp(static_cast<int>(std::lround(ptSize * 1.2)), 11, 24);
            }
            if (!weight.isEmpty()) {
                data.fontWeightName = normalizeWeightName(weight);
            }
            if (!cursor.isEmpty()) {
                data.cursorShape = normalizeCursorShape(cursor);
            }
            data.shellCommand = resolveShellFromProfileObj(activeProfile);
            break;
        }
    }
#endif

    data.fontFamily = resolveInstalledMonoFamily(data.fontFamily);
    return data;
}

TerminalProfile::TerminalProfile(const QString &dataDir, QObject *parent)
    : QObject(parent)
    , m_dataDir(dataDir)
    , m_availableMonoFonts([]() -> const QStringList & {
        static const QStringList s_fonts = collectMonoFonts();
        return s_fonts;
    }())
{
    m_data = detectHostDefaults();
    loadOverrides();

    // Register Nerd Font + CJK fallbacks so icons, Powerline, and Chinese all render cleanly
    QFont::insertSubstitutions(m_data.fontFamily, {
        QStringLiteral("CaskaydiaCove NFM"),
        QStringLiteral("CaskaydiaCove NF"),
        QStringLiteral("Segoe UI Symbol"),
        QStringLiteral("Microsoft YaHei UI")
    });
}

int TerminalProfile::qtFontWeight() const
{
    return static_cast<int>(parseWeight(m_data.fontWeightName));
}

QString TerminalProfile::overridesFilePath() const
{
    const QString base = m_dataDir.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        : m_dataDir;
    return QDir(base).filePath(QStringLiteral("terminal-prefs.json"));
}

void TerminalProfile::loadOverrides()
{
    QFile f(overridesFilePath());
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) return;

    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) return;

    const QJsonObject obj = doc.object();
    if (obj.contains(QStringLiteral("fontFamily"))) {
        const QString ff = obj.value(QStringLiteral("fontFamily")).toString().trimmed();
        if (!ff.isEmpty()) m_data.fontFamily = resolveInstalledMonoFamily(ff);
    }
    if (obj.contains(QStringLiteral("fontSizePx"))) {
        m_data.fontSizePx = std::clamp(obj.value(QStringLiteral("fontSizePx")).toInt(m_data.fontSizePx), 10, 28);
    }
    if (obj.contains(QStringLiteral("fontWeight"))) {
        m_data.fontWeightName = normalizeWeightName(obj.value(QStringLiteral("fontWeight")).toString());
    }
    if (obj.contains(QStringLiteral("cursorShape"))) {
        m_data.cursorShape = normalizeCursorShape(obj.value(QStringLiteral("cursorShape")).toString());
    }
    if (obj.contains(QStringLiteral("shellCommand"))) {
        m_data.shellCommand = obj.value(QStringLiteral("shellCommand")).toString();
    }
    m_data.source = QStringLiteral("user-override");
}

void TerminalProfile::saveOverrides()
{
    const QString path = overridesFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QJsonObject obj;
    obj.insert(QStringLiteral("version"), 1);
    obj.insert(QStringLiteral("source"), QStringLiteral("user-override"));
    obj.insert(QStringLiteral("shellCommand"), m_data.shellCommand);
    obj.insert(QStringLiteral("fontFamily"), m_data.fontFamily);
    obj.insert(QStringLiteral("fontSizePx"), m_data.fontSizePx);
    obj.insert(QStringLiteral("fontWeight"), m_data.fontWeightName);
    obj.insert(QStringLiteral("cursorShape"), m_data.cursorShape);

    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    }
}

void TerminalProfile::reloadFromHost()
{
    m_data = detectHostDefaultsUncached();
    emit changed();
}

void TerminalProfile::setShellCommand(const QString &cmd)
{
    if (m_data.shellCommand == cmd) return;
    m_data.shellCommand = cmd;
    m_data.source = QStringLiteral("user-override");
    saveOverrides();
    emit changed();
}

void TerminalProfile::setFontFamily(const QString &family)
{
    const QString resolved = resolveInstalledMonoFamily(family);
    if (m_data.fontFamily == resolved) return;
    m_data.fontFamily = resolved;
    m_data.source = QStringLiteral("user-override");
    QFont::insertSubstitutions(m_data.fontFamily, {
        QStringLiteral("CaskaydiaCove NFM"),
        QStringLiteral("CaskaydiaCove NF"),
        QStringLiteral("Segoe UI Symbol"),
        QStringLiteral("Microsoft YaHei UI")
    });
    saveOverrides();
    emit changed();
}

void TerminalProfile::setFontSizePx(int px)
{
    px = std::clamp(px, 10, 28);
    if (m_data.fontSizePx == px) return;
    m_data.fontSizePx = px;
    m_data.source = QStringLiteral("user-override");
    saveOverrides();
    emit changed();
}

void TerminalProfile::setFontWeightName(const QString &weightName)
{
    const QString norm = normalizeWeightName(weightName);
    if (m_data.fontWeightName == norm) return;
    m_data.fontWeightName = norm;
    m_data.source = QStringLiteral("user-override");
    saveOverrides();
    emit changed();
}

void TerminalProfile::setCursorShape(const QString &shape)
{
    const QString norm = normalizeCursorShape(shape);
    if (m_data.cursorShape == norm) return;
    m_data.cursorShape = norm;
    m_data.source = QStringLiteral("user-override");
    saveOverrides();
    emit changed();
}
