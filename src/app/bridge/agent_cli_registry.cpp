#include "app/bridge/agent_cli_registry.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QSysInfo>

#include <array>

namespace {

constexpr int kVersionProbeTimeoutMs = 1800;

struct AtomicFlagGuard {
    std::atomic<bool> &flag;
    ~AtomicFlagGuard() { flag.store(false); }
};

struct AgentCliSpec {
    const char *id;
    const char *name;
    const char *icon;
    const char *docsUrl;
    const char *binary1;
    const char *binary2;
};

constexpr std::array<AgentCliSpec, 5> kAgentSpecs = {{
    {"codex", "Codex", "openai", "https://github.com/openai/codex/releases", "codex", nullptr},
    {"claude", "Claude Code", "claude", "https://claude.ai/code", "claude", nullptr},
    {"opencode", "OpenCode", "opencode", "https://opencode.ai/download", "opencode", nullptr},
    {"cursor", "Cursor CLI", "cursor", "https://cursor.com/cli", "cursor-agent", "agent"},
    {"antigravity", "Antigravity", "antigravity", "https://antigravity.google", "agy", "antigravity"},
}};

bool isWindowsHost()
{
    return QSysInfo::kernelType().compare(QLatin1String("winnt"), Qt::CaseInsensitive) == 0;
}

QStringList collectPathDirs()
{
    QStringList dirs;
    QSet<QString> seen;
    const QString pathEnv = qEnvironmentVariable("PATH");
    for (const QString &part : pathEnv.split(QDir::listSeparator(), Qt::SkipEmptyParts)) {
        const QString clean = QDir::cleanPath(part.trimmed());
        if (clean.isEmpty()) continue;
        const QString key = clean.toLower();
        if (!seen.contains(key)) {
            seen.insert(key);
            dirs.append(clean);
        }
    }
    return dirs;
}

QStringList collectUserDirs(const QString &homeDir, bool isWin)
{
    QStringList dirs;
    QSet<QString> seen;
    auto addDir = [&dirs, &seen](const QString &raw) {
        if (raw.isEmpty()) return;
        const QString clean = QDir::cleanPath(raw);
        const QString key = clean.toLower();
        if (!seen.contains(key)) {
            seen.insert(key);
            dirs.append(clean);
        }
    };
    const QString userProfile = qEnvironmentVariable("USERPROFILE");
    for (const QString &base : {userProfile, homeDir}) {
        if (base.isEmpty()) continue;
        addDir(QDir(base).filePath(QStringLiteral(".local/bin")));
        addDir(QDir(base).filePath(QStringLiteral(".opencode/bin")));
        addDir(QDir(base).filePath(QStringLiteral(".cargo/bin")));
        if (isWin) {
            addDir(QDir(base).filePath(QStringLiteral("scoop/shims")));
        } else {
            addDir(QDir(base).filePath(QStringLiteral(".npm-global/bin")));
        }
    }
    if (isWin) {
        if (const QString localAppData = qEnvironmentVariable("LOCALAPPDATA"); !localAppData.isEmpty()) {
            addDir(QDir(localAppData).filePath(QStringLiteral("agy/bin")));
            addDir(QDir(localAppData).filePath(QStringLiteral("Programs/Antigravity/bin")));
            addDir(QDir(localAppData).filePath(QStringLiteral("Programs/claude-code")));
        }
        if (const QString appData = qEnvironmentVariable("APPDATA"); !appData.isEmpty()) {
            addDir(QDir(appData).filePath(QStringLiteral("npm")));
        }
    } else {
        addDir(QStringLiteral("/opt/homebrew/bin"));
        addDir(QStringLiteral("/usr/local/bin"));
    }
    return dirs;
}

QString findExecutableInDirs(const QStringList &names, const QStringList &dirs, bool isWin)
{
    const QStringList exts = isWin
        ? QStringList{QString(), QStringLiteral(".exe"), QStringLiteral(".cmd"), QStringLiteral(".bat")}
        : QStringList{QString()};
    for (const QString &name : names) {
        if (name.isEmpty()) continue;
        const QString direct = QStandardPaths::findExecutable(name, dirs);
        if (!direct.isEmpty()) return QDir::toNativeSeparators(direct);
        for (const QString &dir : dirs) {
            for (const QString &ext : exts) {
                const QString cand = QDir(dir).filePath(name + ext);
                if (QFileInfo::exists(cand) && QFileInfo(cand).isFile()) {
                    return QDir::toNativeSeparators(cand);
                }
            }
        }
    }
    return QString();
}

QString probeCliVersion(const QString &exePath)
{
    if (exePath.isEmpty() || !QFileInfo::exists(exePath)) return QString();
    QProcess proc;
    proc.setProgram(exePath);
    proc.setArguments({QStringLiteral("--version")});
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start();
    if (!proc.waitForStarted(1000)) return QString();
    proc.closeWriteChannel();
    if (!proc.waitForFinished(kVersionProbeTimeoutMs)) {
        proc.kill();
        proc.waitForFinished(400);
        return QString();
    }
    const QString out = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
    static const QRegularExpression kVerRe(QStringLiteral("v?\\d+\\.\\d+(?:\\.\\d+)?(?:[-+][0-9A-Za-z.-]+)?"));
    const QRegularExpressionMatch m = kVerRe.match(out);
    if (m.hasMatch()) {
        const QString ver = m.captured(0);
        return ver.startsWith(QLatin1Char('v')) ? ver : (QStringLiteral("v") + ver);
    }
    const QString firstLine = out.section(QLatin1Char('\n'), 0, 0).trimmed();
    return firstLine.size() <= 32 ? firstLine : firstLine.left(32);
}

} // namespace

AgentCliRegistry::AgentCliRegistry(const QString &dataDir, QObject *parent)
    : QObject(parent), m_dataDir(dataDir)
{
    loadOverrides();
    m_entries = buildSnapshot(false);
}

AgentCliRegistry::~AgentCliRegistry()
{
    m_shuttingDown.store(true);
    if (m_scanThread.joinable()) m_scanThread.join();
}

QString AgentCliRegistry::platformTag() const
{
    const QString k = QSysInfo::kernelType().toLower();
    if (k == QLatin1String("winnt")) return QStringLiteral("Windows");
    if (k == QLatin1String("darwin")) return QStringLiteral("macOS");
    return QStringLiteral("Linux");
}

QString AgentCliRegistry::configPath() const
{
    const QString base = m_dataDir.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        : m_dataDir;
    return QDir(base).filePath(QStringLiteral("agent-cli-config.json"));
}

void AgentCliRegistry::loadOverrides()
{
    m_overrides.clear();
    QFile f(configPath());
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) return;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) return;
    const QJsonObject agents = doc.object().value(QStringLiteral("agents")).toObject();
    for (auto it = agents.constBegin(); it != agents.constEnd(); ++it) {
        if (!it.value().isObject()) continue;
        const QJsonObject obj = it.value().toObject();
        AgentCliOverride ov;
        ov.customCommand = obj.value(QStringLiteral("customCommand")).toString().trimmed();
        ov.extraArgs = obj.value(QStringLiteral("extraArgs")).toString().trimmed();
        ov.envText = obj.value(QStringLiteral("envText")).toString().trimmed();
        if (!ov.customCommand.isEmpty() || !ov.extraArgs.isEmpty() || !ov.envText.isEmpty()) {
            m_overrides.insert(it.key(), ov);
        }
    }
}

void AgentCliRegistry::saveOverrides() const
{
    const QString path = configPath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return;
    QJsonObject agentsObj;
    for (auto it = m_overrides.constBegin(); it != m_overrides.constEnd(); ++it) {
        QJsonObject item;
        if (!it.value().customCommand.isEmpty()) item.insert(QStringLiteral("customCommand"), it.value().customCommand);
        if (!it.value().extraArgs.isEmpty()) item.insert(QStringLiteral("extraArgs"), it.value().extraArgs);
        if (!it.value().envText.isEmpty()) item.insert(QStringLiteral("envText"), it.value().envText);
        if (!item.isEmpty()) agentsObj.insert(it.key(), item);
    }
    QJsonObject root{
        {QStringLiteral("version"), 1},
        {QStringLiteral("agents"), agentsObj},
    };
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    file.commit();
}

AgentCliOverride AgentCliRegistry::overrideFor(const QString &agentId) const
{
    return m_overrides.value(agentId.trimmed().toLower());
}

void AgentCliRegistry::setOverride(const QString &agentId,
                                   const QString &customCommand,
                                   const QString &extraArgs,
                                   const QString &envText)
{
    const QString key = agentId.trimmed().toLower();
    if (key.isEmpty()) return;
    AgentCliOverride ov{customCommand.trimmed(), extraArgs.trimmed(), envText.trimmed()};
    if (ov.customCommand.isEmpty() && ov.extraArgs.isEmpty() && ov.envText.isEmpty()) {
        m_overrides.remove(key);
    } else {
        m_overrides.insert(key, ov);
    }
    saveOverrides();
    m_entries = buildSnapshot(false);
    emit overrideChanged(key);
    emit entriesChanged();
    refreshAsync();
}

void AgentCliRegistry::resetOverride(const QString &agentId)
{
    setOverride(agentId, QString(), QString(), QString());
}

void AgentCliRegistry::syncModelCounts(const QVariantList &discoveryCatalog)
{
    m_modelCounts.clear();
    for (const QVariant &pv : discoveryCatalog) {
        const QVariantMap pm = pv.toMap();
        const QString id = pm.value(QStringLiteral("id")).toString().trimmed().toLower();
        if (!id.isEmpty()) {
            m_modelCounts.insert(id, static_cast<int>(pm.value(QStringLiteral("models")).toList().size()));
        }
    }
    for (int i = 0; i < m_entries.size(); ++i) {
        QVariantMap row = m_entries[i].toMap();
        const QString id = row.value(QStringLiteral("id")).toString();
        row.insert(QStringLiteral("modelCount"), m_modelCounts.value(id, 0));
        m_entries[i] = row;
    }
    emit entriesChanged();
}

QStringList AgentCliRegistry::splitArgs(const QString &rawArgs)
{
    QStringList out;
    QString cur;
    bool inSingle = false;
    bool inDouble = false;
    for (const QChar ch : rawArgs) {
        if (ch == QLatin1Char('\'') && !inDouble) { inSingle = !inSingle; continue; }
        if (ch == QLatin1Char('"') && !inSingle) { inDouble = !inDouble; continue; }
        if (ch.isSpace() && !inSingle && !inDouble) {
            if (!cur.isEmpty()) { out.append(cur); cur.clear(); }
            continue;
        }
        cur.append(ch);
    }
    if (!cur.isEmpty()) out.append(cur);
    return out;
}

QString AgentCliRegistry::officialInstallCommand(const QString &agentId, bool isWindows)
{
    if (agentId == QLatin1String("claude")) {
        return isWindows
            ? QStringLiteral("irm https://claude.ai/install.ps1 | iex")
            : QStringLiteral("curl -fsSL https://claude.ai/install.sh | bash");
    }
    if (agentId == QLatin1String("codex")) {
        return isWindows
            ? QStringLiteral("powershell -ExecutionPolicy ByPass -c \"irm https://chatgpt.com/codex/install.ps1 | iex\"")
            : QStringLiteral("curl -fsSL https://chatgpt.com/codex/install.sh | sh");
    }
    if (agentId == QLatin1String("cursor")) {
        return isWindows
            ? QStringLiteral("irm 'https://cursor.com/install?win32=true' | iex")
            : QStringLiteral("curl https://cursor.com/install -fsS | bash");
    }
    if (agentId == QLatin1String("opencode")) {
        return isWindows
            ? QStringLiteral("$d=\"$HOME\\.opencode\\bin\"; New-Item -ItemType Directory -Force $d | Out-Null; $r=Invoke-RestMethod 'https://api.github.com/repos/anomalyco/opencode/releases/latest'; $a=$r.assets | Where-Object { $_.name -match 'windows.*x64.*\\.zip$' } | Select-Object -First 1; $z=\"$env:TEMP\\$($a.name)\"; Invoke-WebRequest $a.browser_download_url -OutFile $z; Expand-Archive -Force $z $d; Write-Host \"Installed OpenCode to $d\"")
            : QStringLiteral("curl -fsSL https://opencode.ai/install | bash");
    }
    return QString();
}

QVariantList AgentCliRegistry::buildSnapshot(bool probeVersions) const
{
    const bool isWin = isWindowsHost();
    const QString homeDir = QDir::homePath();
    const QStringList pathDirs = collectPathDirs();
    const QStringList userDirs = collectUserDirs(homeDir, isWin);

    QVariantList list;
    list.reserve(static_cast<qsizetype>(kAgentSpecs.size()));

    for (const AgentCliSpec &spec : kAgentSpecs) {
        const QString id = QString::fromLatin1(spec.id);
        const AgentCliOverride ov = m_overrides.value(id);
        QStringList names{QString::fromLatin1(spec.binary1)};
        if (spec.binary2 != nullptr) names.append(QString::fromLatin1(spec.binary2));

        QString exePath;
        QString source = QStringLiteral("未检测到");

        if (!ov.customCommand.isEmpty()) {
            const QString expanded = ov.customCommand.startsWith(QLatin1String("~/"))
                ? QDir(homeDir).filePath(ov.customCommand.mid(2))
                : ov.customCommand;
            if (QFileInfo::exists(expanded) && QFileInfo(expanded).isFile()) {
                exePath = QDir::toNativeSeparators(QFileInfo(expanded).absoluteFilePath());
                source = QStringLiteral("自定义路径");
            } else {
                const QString found = findExecutableInDirs({expanded}, pathDirs, isWin);
                if (!found.isEmpty()) {
                    exePath = found;
                    source = QStringLiteral("自定义命令");
                } else {
                    source = QStringLiteral("自定义路径无效");
                }
            }
        }
        if (exePath.isEmpty() && ov.customCommand.isEmpty()) {
            const QString fromPath = findExecutableInDirs(names, pathDirs, isWin);
            if (!fromPath.isEmpty()) {
                exePath = fromPath;
                source = QStringLiteral("环境变量 PATH");
            } else {
                const QString fromUser = findExecutableInDirs(names, userDirs, isWin);
                if (!fromUser.isEmpty()) {
                    exePath = fromUser;
                    source = QStringLiteral("用户目录");
                }
            }
        }

        const bool installed = !exePath.isEmpty();
        const QString version = (probeVersions && installed) ? probeCliVersion(exePath) : QString();
        const QString installCmd = officialInstallCommand(id, isWin);

        list.append(QVariantMap{
            {QStringLiteral("id"), id},
            {QStringLiteral("name"), QString::fromLatin1(spec.name)},
            {QStringLiteral("icon"), QString::fromLatin1(spec.icon)},
            {QStringLiteral("binaryNames"), names.join(QStringLiteral(" / "))},
            {QStringLiteral("installed"), installed},
            {QStringLiteral("executablePath"), exePath},
            {QStringLiteral("detectionSource"), source},
            {QStringLiteral("version"), version},
            {QStringLiteral("modelCount"), m_modelCounts.value(id, 0)},
            {QStringLiteral("customCommand"), ov.customCommand},
            {QStringLiteral("extraArgs"), ov.extraArgs},
            {QStringLiteral("envText"), ov.envText},
            {QStringLiteral("installCommand"), installCmd},
            {QStringLiteral("docsUrl"), QString::fromLatin1(spec.docsUrl)},
        });
    }
    return list;
}

void AgentCliRegistry::refreshAsync()
{
    if (m_shuttingDown.load()) return;
    bool expected = false;
    if (!m_scanInFlight.compare_exchange_strong(expected, true)) {
        m_scanPending.store(true);
        return;
    }
    if (m_scanThread.joinable()) m_scanThread.join();
    m_scanning = true;
    emit scanningChanged();

    QPointer<AgentCliRegistry> self(this);
    m_scanThread = std::thread([this, self]() {
        AtomicFlagGuard guard{m_scanInFlight};
        for (;;) {
            m_scanPending.store(false);
            const QVariantList snap = buildSnapshot(true);
            if (m_shuttingDown.load() || !self) return;
            const bool finalPass = !m_scanPending.exchange(false);
            QMetaObject::invokeMethod(self, [self, snap, finalPass]() {
                if (!self) return;
                self->m_entries = snap;
                self->m_scanning = !finalPass;
                emit self->entriesChanged();
                emit self->scanningChanged();
            }, Qt::QueuedConnection);
            if (finalPass) return;
        }
    });
}
