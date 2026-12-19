#include "terminal_profile.h"

#include <nlohmann/json.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>

namespace {

// Remove trailing commas before '}' or ']' while skipping strings and JSONC comments so
// nlohmann::json::parse(..., /*ignore_comments=*/true) parses Windows Terminal settings.json cleanly.
std::string stripTrailingCommas(std::string_view raw)
{
    std::string clean;
    clean.reserve(raw.size());
    bool inStr = false;
    bool escaped = false;
    const std::size_t n = raw.size();
    for (std::size_t i = 0; i < n; ++i) {
        const char ch = raw[i];
        if (inStr) {
            clean.push_back(ch);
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
            clean.push_back(ch);
            continue;
        }
        if (ch == '/' && i + 1 < n && raw[i + 1] == '/') {
            const std::size_t start = i;
            i += 2;
            while (i < n && raw[i] != '\n') ++i;
            clean.append(raw.substr(start, (i < n ? i + 1 : n) - start));
            continue;
        }
        if (ch == '/' && i + 1 < n && raw[i + 1] == '*') {
            const std::size_t start = i;
            i += 2;
            while (i + 1 < n && !(raw[i] == '*' && raw[i + 1] == '/')) ++i;
            if (i + 1 < n) ++i;
            clean.append(raw.substr(start, std::min(n, i + 1) - start));
            continue;
        }
        if (ch == ',') {
            std::size_t j = i + 1;
            while (j < n) {
                const char c = raw[j];
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                    ++j;
                } else if (c == '/' && j + 1 < n && raw[j + 1] == '/') {
                    j += 2;
                    while (j < n && raw[j] != '\n') ++j;
                } else if (c == '/' && j + 1 < n && raw[j + 1] == '*') {
                    j += 2;
                    while (j + 1 < n && !(raw[j] == '*' && raw[j + 1] == '/')) ++j;
                    j = (j + 1 < n) ? (j + 2) : n;
                } else {
                    break;
                }
            }
            if (j < n && (raw[j] == '}' || raw[j] == ']')) {
                continue;
            }
        }
        clean.push_back(ch);
    }
    return clean;
}

QString jsonString(const nlohmann::json &obj, const char *key)
{
    if (!obj.is_object()) return {};
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return {};
    return QString::fromStdString(it->get<std::string>());
}

double jsonDouble(const nlohmann::json &obj, const char *key, double fallback = 0.0)
{
    if (!obj.is_object()) return fallback;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_number()) return fallback;
    return it->get<double>();
}

const nlohmann::json &jsonObject(const nlohmann::json &obj, const char *key)
{
    static const nlohmann::json kEmpty = nlohmann::json::object();
    if (!obj.is_object()) return kEmpty;
    const auto it = obj.find(key);
    return (it != obj.end() && it->is_object()) ? *it : kEmpty;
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

QString resolveShellFromProfileObj(const nlohmann::json &prof)
{
    const QString source = jsonString(prof, "source");
    const QString cmd = jsonString(prof, "commandline").trimmed();
    const QString name = jsonString(prof, "name");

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

QString TerminalProfile::resolveInstalledMonoFamily(const QString &preferred)
{
    const QStringList families = QFontDatabase::families();
    auto findMatch = [&](const QString &name) -> QString {
        if (name.trimmed().isEmpty()) return QString();
        for (const QString &f : families) {
            if (f.compare(name, Qt::CaseInsensitive) == 0) return f;
        }
        // Handle WT Nerd Font alias mismatches like "CaskaydiaCove Nerd Font" -> "CaskaydiaCove NFM".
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
        QStringLiteral("Consolas"),
        QStringLiteral("Courier New")
    };
    for (const QString &cand : fallbacks) {
        if (const QString m = findMatch(cand); !m.isEmpty()) return m;
    }
    return QStringLiteral("Consolas");
}

void TerminalProfile::registerFontFallbacks(const QString &family)
{
    const QString key = family.toLower();
    if (key.isEmpty()) return;
    static QSet<QString> s_registered;
    if (s_registered.contains(key)) return;
    s_registered.insert(key);
    // Register Nerd Font + CJK fallbacks so icons, Powerline, and CJK glyphs render cleanly.
    QFont::insertSubstitutions(family, {
        QStringLiteral("CaskaydiaCove NFM"),
        QStringLiteral("CaskaydiaCove NF"),
        QStringLiteral("Segoe UI Symbol"),
        QStringLiteral("Microsoft YaHei UI")
    });
}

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

            const QByteArray raw = f.readAll();
            const std::string clean =
                stripTrailingCommas(std::string_view(raw.constData(), static_cast<std::size_t>(raw.size())));
            const nlohmann::json root =
                nlohmann::json::parse(clean, nullptr, false, /*ignore_comments=*/true);
            if (root.is_discarded() || !root.is_object()) continue;

            const QString defaultGuid = jsonString(root, "defaultProfile");
            const nlohmann::json &profiles = jsonObject(root, "profiles");
            const nlohmann::json &defaults = jsonObject(profiles, "defaults");

            nlohmann::json activeProfile = nlohmann::json::object();
            if (const auto it = profiles.find("list"); it != profiles.end() && it->is_array()) {
                for (const auto &item : *it) {
                    if (!defaultGuid.isEmpty() &&
                        jsonString(item, "guid").compare(defaultGuid, Qt::CaseInsensitive) == 0) {
                        activeProfile = item;
                        break;
                    }
                }
            }

            // Read only non-conflicting preferences (font face/size/weight, cursor shape, default shell)
            // so Windows Terminal themes never clash with Castor's palette.
            const nlohmann::json &defFont = jsonObject(defaults, "font");
            const nlohmann::json &profFont = jsonObject(activeProfile, "font");

            QString face = jsonString(profFont, "face");
            if (face.isEmpty()) face = jsonString(activeProfile, "fontFace");
            if (face.isEmpty()) face = jsonString(defFont, "face");
            if (face.isEmpty()) face = jsonString(defaults, "fontFace");

            double ptSize = jsonDouble(profFont, "size", 0.0);
            if (ptSize <= 0.0) ptSize = jsonDouble(activeProfile, "fontSize", 0.0);
            if (ptSize <= 0.0) ptSize = jsonDouble(defFont, "size", 0.0);
            if (ptSize <= 0.0) ptSize = jsonDouble(defaults, "fontSize", 0.0);

            QString weight = jsonString(profFont, "weight");
            if (weight.isEmpty()) weight = jsonString(defFont, "weight");

            QString cursor = jsonString(activeProfile, "cursorShape");
            if (cursor.isEmpty()) cursor = jsonString(defaults, "cursorShape");

            data.source = QStringLiteral("windows-terminal");
            if (!face.isEmpty()) {
                data.fontFamily = resolveInstalledMonoFamily(face);
            }
            if (ptSize >= 7.0 && ptSize <= 28.0) {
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
    registerFontFallbacks(m_data.fontFamily);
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

    QSaveFile f(path);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
        f.commit();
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
    registerFontFallbacks(m_data.fontFamily);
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
