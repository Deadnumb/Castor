#include "terminal_profile.h"

#include "core/json/storage_docs.h"

#include <nlohmann/json.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

bool isUsableExecutableFile(const QString &path)
{
    if (path.isEmpty()) return false;
    const QFileInfo fi(path);
    return fi.exists() && !fi.isDir();
}

QString findPwshExecutable()
{
    const QString onPath = QStandardPaths::findExecutable(QStringLiteral("pwsh"));
    if (!onPath.isEmpty()) {
        return QDir::toNativeSeparators(onPath);
    }
    const QString programFiles = qEnvironmentVariable("ProgramFiles");
    const QString programFilesX86 = qEnvironmentVariable("ProgramFiles(x86)");
    const QString localAppData = qEnvironmentVariable("LOCALAPPDATA");
    const QStringList candidates = {
        programFiles.isEmpty() ? QString() : QDir(programFiles).filePath(QStringLiteral("PowerShell/7/pwsh.exe")),
        programFilesX86.isEmpty() ? QString() : QDir(programFilesX86).filePath(QStringLiteral("PowerShell/7/pwsh.exe")),
        localAppData.isEmpty() ? QString() : QDir(localAppData).filePath(QStringLiteral("Microsoft/WindowsApps/pwsh.exe")),
    };
    for (const QString &cand : candidates) {
        if (isUsableExecutableFile(cand)) {
            return QDir::toNativeSeparators(cand);
        }
    }
    return QString();
}

std::vector<std::pair<int, int>> splitCommandSpans(const QString &cmd)
{
    std::vector<std::pair<int, int>> spans;
    const int n = cmd.size();
    int i = 0;
    while (i < n) {
        while (i < n && cmd[i].isSpace()) ++i;
        if (i >= n) break;
        const int start = i;
        bool inQuotes = false;
        while (i < n) {
            if (cmd[i] == QLatin1Char('"')) {
                inQuotes = !inQuotes;
            } else if (!inQuotes && cmd[i].isSpace()) {
                break;
            }
            ++i;
        }
        spans.emplace_back(start, i);
    }
    return spans;
}

QString commandExecutableBaseName(const QString &firstToken)
{
    QString clean = firstToken;
    clean.remove(QLatin1Char('"'));
    clean.replace(QLatin1Char('\\'), QLatin1Char('/'));
    const int slash = clean.lastIndexOf(QLatin1Char('/'));
    return (slash >= 0 ? clean.mid(slash + 1) : clean).toLower();
}

bool isPowerShellExeName(const QString &base)
{
    return base == QLatin1String("pwsh") || base == QLatin1String("pwsh.exe") ||
           base == QLatin1String("powershell") || base == QLatin1String("powershell.exe");
}

bool isWindowsPowerShellExeName(const QString &base)
{
    return base == QLatin1String("powershell") || base == QLatin1String("powershell.exe");
}

bool isInteractivePowerShellCommand(const QString &cmd, const std::vector<std::pair<int, int>> &spans)
{
    if (spans.empty()) return false;
    const QString exe = commandExecutableBaseName(cmd.mid(spans[0].first, spans[0].second - spans[0].first));
    if (!isPowerShellExeName(exe)) return false;
    for (std::size_t i = 1; i < spans.size(); ++i) {
        const QString tok = cmd.mid(spans[i].first, spans[i].second - spans[i].first).toLower();
        if (tok == QLatin1String("-command") || tok == QLatin1String("-c") ||
            tok == QLatin1String("-file") || tok == QLatin1String("-f") ||
            tok == QLatin1String("-encodedcommand") || tok == QLatin1String("-ec") ||
            tok == QLatin1String("-e")) {
            return false;
        }
    }
    return true;
}

QString stripNoProfileFlag(const QString &cmd)
{
    const auto spans = splitCommandSpans(cmd);
    if (spans.size() < 2 || !isInteractivePowerShellCommand(cmd, spans)) {
        return cmd;
    }
    bool hasNoProfile = false;
    for (std::size_t i = 1; i < spans.size(); ++i) {
        const QString tok = cmd.mid(spans[i].first, spans[i].second - spans[i].first).toLower();
        if (tok == QLatin1String("-noprofile") || tok == QLatin1String("-nop")) {
            hasNoProfile = true;
            break;
        }
    }
    if (!hasNoProfile) return cmd;

    QStringList kept;
    kept.reserve(static_cast<qsizetype>(spans.size()));
    for (std::size_t i = 0; i < spans.size(); ++i) {
        const QString tok = cmd.mid(spans[i].first, spans[i].second - spans[i].first);
        if (i > 0) {
            const QString lower = tok.toLower();
            if (lower == QLatin1String("-noprofile") || lower == QLatin1String("-nop")) {
                continue;
            }
        }
        kept.append(tok);
    }
    return kept.join(QLatin1Char(' '));
}

QString resolveShellFromProfileObj(const nlohmann::json &prof)
{
    const QString source = jsonString(prof, "source");
    const QString cmd = jsonString(prof, "commandline").trimmed();
    const QString name = jsonString(prof, "name");
    const QString pwshPath = findPwshExecutable();

    if (source.compare(QStringLiteral("Windows.Terminal.PowershellCore"), Qt::CaseInsensitive) == 0 ||
        name.contains(QStringLiteral("PowerShell 7"), Qt::CaseInsensitive)) {
        if (!pwshPath.isEmpty()) {
            return QStringLiteral("\"%1\" -NoLogo").arg(pwshPath);
        }
    }
    if (!cmd.isEmpty()) {
        const auto spans = splitCommandSpans(cmd);
        if (!spans.empty() && isInteractivePowerShellCommand(cmd, spans)) {
            const QString firstTok = cmd.mid(spans[0].first, spans[0].second - spans[0].first);
            const QString exe = commandExecutableBaseName(firstTok);
            bool hasCustomArgs = false;
            for (std::size_t i = 1; i < spans.size(); ++i) {
                const QString lower = cmd.mid(spans[i].first, spans[i].second - spans[i].first).toLower();
                if (lower != QLatin1String("-nologo") &&
                    lower != QLatin1String("-noprofile") &&
                    lower != QLatin1String("-nop")) {
                    hasCustomArgs = true;
                    break;
                }
            }
            // Prefer PowerShell 7 over plain Windows PowerShell 5.1 when no custom arguments override it.
            if (isWindowsPowerShellExeName(exe) && !hasCustomArgs && !pwshPath.isEmpty()) {
                return QStringLiteral("\"%1\" -NoLogo").arg(pwshPath);
            }
            const QString cleaned = stripNoProfileFlag(cmd);
            // Expand bare pwsh(.exe) to the discovered full path so CreateProcessW finds it even with stale parent PATH.
            if ((exe == QLatin1String("pwsh") || exe == QLatin1String("pwsh.exe")) &&
                !firstTok.contains(QLatin1Char('\\')) && !firstTok.contains(QLatin1Char('/')) &&
                !pwshPath.isEmpty()) {
                return QStringLiteral("\"%1\"%2").arg(pwshPath, cleaned.mid(firstTok.size()));
            }
            return cleaned;
        }
        return cmd;
    }
    return QString();
}

bool isMonoFontCandidate(const QString &fam)
{
    if (fam.isEmpty() || fam.startsWith(QLatin1Char('@')) || QFontDatabase::isPrivateFamily(fam)) {
        return false;
    }
    if (QFontDatabase::isFixedPitch(fam)) return true;
    const QString lower = fam.toLower();
    if (lower.contains(QLatin1String("mono")) || lower.contains(QLatin1String("code"))
        || lower.contains(QLatin1String("consolas")) || lower.contains(QLatin1String("courier"))
        || lower.contains(QLatin1String("nfm")) || lower.contains(QLatin1String("nerd font"))
        || lower.contains(QLatin1String(" nf")) || lower.endsWith(QLatin1String("nf"))) {
        return true;
    }
    return false;
}

QStringList collectMonoFonts()
{
    QStringList result;
    const QStringList preferred = {
        QStringLiteral("Cascadia Mono"),
        QStringLiteral("Cascadia Code"),
        QStringLiteral("JetBrains Mono"),
        QStringLiteral("Consolas"),
        QStringLiteral("Fira Code"),
        QStringLiteral("Sarasa Mono SC"),
    };
    const QStringList all = QFontDatabase::families();
    for (const QString &p : preferred) {
        for (const QString &f : all) {
            if (f.compare(p, Qt::CaseInsensitive) == 0 && !result.contains(f, Qt::CaseInsensitive)) {
                result.append(f);
                break;
            }
        }
    }
    QStringList rest;
    for (const QString &f : all) {
        if (isMonoFontCandidate(f) && !result.contains(f, Qt::CaseInsensitive)
            && !rest.contains(f, Qt::CaseInsensitive)) {
            rest.append(f);
        }
    }
    std::sort(rest.begin(), rest.end(), [](const QString &a, const QString &b) {
        return a.compare(b, Qt::CaseInsensitive) < 0;
    });
    result.append(rest);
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
    if (data.shellCommand.isEmpty()) {
        const QString pwshPath = findPwshExecutable();
        if (!pwshPath.isEmpty()) {
            data.shellCommand = QStringLiteral("\"%1\" -NoLogo").arg(pwshPath);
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

    const QByteArray raw = f.readAll();
    castor::json::TerminalPrefsDoc doc;
    if (!castor::json::decodeTerminalPrefsJson(
            std::string_view(raw.constData(), static_cast<std::size_t>(raw.size())), doc).ok) {
        return;
    }

    const QString ff = QString::fromStdString(doc.fontFamily).trimmed();
    if (!ff.isEmpty()) {
        m_data.fontFamily = resolveInstalledMonoFamily(ff);
    }
    m_data.fontSizePx = std::clamp(doc.fontSizePx, 10, 28);
    if (!doc.fontWeight.empty()) {
        m_data.fontWeightName = normalizeWeightName(QString::fromStdString(doc.fontWeight));
    }
    if (doc.cursorShape.has_value()) {
        m_data.cursorShape = normalizeCursorShape(QString::fromStdString(*doc.cursorShape));
    }
    if (doc.shellCommand.has_value()) {
        m_data.shellCommand = stripNoProfileFlag(QString::fromStdString(*doc.shellCommand));
    }
    m_data.source = QStringLiteral("user-override");
}

void TerminalProfile::saveOverrides()
{
    const QString path = overridesFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    castor::json::TerminalPrefsDoc doc;
    doc.version = 1;
    doc.source = "user-override";
    doc.shellCommand = m_data.shellCommand.toStdString();
    doc.fontFamily = m_data.fontFamily.toStdString();
    doc.fontSizePx = std::clamp(m_data.fontSizePx, 10, 28);
    doc.fontWeight = m_data.fontWeightName.toStdString();
    doc.cursorShape = m_data.cursorShape.toStdString();

    const std::string payload = castor::json::encodeTerminalPrefsJson(doc, true);
    if (payload.empty()) {
        return;
    }
    QSaveFile f(path);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(payload.data(), static_cast<qint64>(payload.size()));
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
