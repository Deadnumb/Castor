#include "app/bridge/agent_discovery.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QStringList>
#include <QVariantMap>
#include <QtGlobal>

#include <array>
#include <functional>
#include <future>

namespace {
constexpr int kCacheSchemaVersion = 2;
constexpr int kDefaultContextWindow = 200000;
constexpr int kOpenCodeDefaultContext = 128000;
constexpr int kAntigravityDefaultContext = 1000000;
constexpr int kSpawnTimeoutMs = 3000;
constexpr int kCodexProbeTimeoutMs = 6000;
constexpr int kClaudeProbeTimeoutMs = 8000;
constexpr int kModelsProbeTimeoutMs = 6000;
constexpr int kKillGraceMs = 1500;
constexpr const char *kCacheFileName = "agent-catalog-cache.json";

struct AtomicFlagGuard {
    std::atomic<bool> &flag;
    ~AtomicFlagGuard() { flag.store(false); }
};

/** Provider entry plus the approval policy hint its config/protocol exposed. */
struct ProviderProbe {
    QVariantMap entry;
    QString approvalPolicy;
};

/** Maps every known CLI policy vocabulary onto "on-request" / "never". */
QString normalizeApprovalPolicy(const QString &raw)
{
    const QString s = raw.trimmed().toLower();
    if (s.isEmpty()) return QString();
    if (s == QLatin1String("never") || s == QLatin1String("bypasspermissions")
        || s == QLatin1String("dontask") || s == QLatin1String("full-auto") || s == QLatin1String("yolo")) {
        return QStringLiteral("never");
    }
    return QStringLiteral("on-request");
}

QString stripTomlQuotes(const QString &raw)
{
    QString s = raw.trimmed();
    bool inSingle = false, inDouble = false, escaped = false;
    for (qsizetype i = 0; i < s.size(); ++i) {
        const QChar ch = s.at(i);
        if (escaped) { escaped = false; continue; }
        if (inDouble && ch == QLatin1Char('\\')) { escaped = true; continue; }
        if (!inSingle && ch == QLatin1Char('"')) inDouble = !inDouble;
        else if (!inDouble && ch == QLatin1Char('\'')) inSingle = !inSingle;
        else if (!inSingle && !inDouble && ch == QLatin1Char('#')) { s = s.left(i).trimmed(); break; }
    }
    if (s.size() >= 2 && ((s.startsWith(QLatin1Char('"')) && s.endsWith(QLatin1Char('"')))
                          || (s.startsWith(QLatin1Char('\'')) && s.endsWith(QLatin1Char('\''))))) {
        return s.mid(1, s.size() - 2);
    }
    return s;
}

/** Strips CSI color/cursor codes and OSC strings CLIs emit even when piped. */
QString stripAnsiEscapes(const QString &raw)
{
    static const QRegularExpression kAnsi(QStringLiteral("\x1B\\[[0-9;?]*[ -/]*[@-~]"));
    static const QRegularExpression kOsc(QStringLiteral("\x1B\\].*?(?:\x07|\x1B\\\\)"));
    QString out = raw;
    out.remove(kOsc);
    out.remove(kAnsi);
    return out;
}

QStringList collectSearchDirs(const QString &homeDir)
{
    QStringList dirs; QSet<QString> seen;
    auto addDir = [&dirs, &seen](const QString &raw) {
        if (raw.isEmpty()) return;
        const QString clean = QDir::cleanPath(raw);
        const QString key = clean.toLower();
        if (!seen.contains(key)) { seen.insert(key); dirs.append(clean); }
    };
    const QString pathEnv = qEnvironmentVariable("PATH");
    if (!pathEnv.isEmpty()) {
        for (const QString &part : pathEnv.split(QDir::listSeparator(), Qt::SkipEmptyParts)) addDir(part.trimmed());
    }
    if (const QString appData = qEnvironmentVariable("APPDATA"); !appData.isEmpty()) {
        addDir(QDir(appData).filePath(QStringLiteral("npm")));
    }
    if (const QString localAppData = qEnvironmentVariable("LOCALAPPDATA"); !localAppData.isEmpty()) {
        addDir(QDir(localAppData).filePath(QStringLiteral("agy/bin")));
        addDir(QDir(localAppData).filePath(QStringLiteral("Programs/Antigravity/bin")));
    }
    const QString userProfile = qEnvironmentVariable("USERPROFILE");
    for (const QString &base : {userProfile, homeDir}) {
        if (base.isEmpty()) continue;
        addDir(QDir(base).filePath(QStringLiteral(".local/bin")));
        addDir(QDir(base).filePath(QStringLiteral(".opencode/bin")));
    }
    if (!homeDir.isEmpty()) addDir(QDir(homeDir).filePath(QStringLiteral(".npm-global/bin")));
    return dirs;
}

/** Resolves the first existing executable among `names`; empty when absent. */
QString resolveCliExecutable(const QStringList &names, const QStringList &searchDirs)
{
    static const QStringList kExtensions = { QString(), QStringLiteral(".exe"),
                                             QStringLiteral(".cmd"), QStringLiteral(".bat") };
    for (const QString &name : names) {
        const QString onPath = QStandardPaths::findExecutable(name, searchDirs);
        if (!onPath.isEmpty()) return onPath;
        for (const QString &dir : searchDirs) {
            for (const QString &ext : kExtensions) {
                const QString candidate = QDir(dir).filePath(name + ext);
                if (QFileInfo::exists(candidate) && QFileInfo(candidate).isFile()) return candidate;
            }
        }
    }
    return QString();
}

QJsonObject readJsonObjectFile(const QString &path, bool *ok = nullptr)
{
    if (ok) *ok = false;
    QFile f(path);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) return {};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (doc.isNull() || !doc.isObject()) return {};
    if (ok) *ok = true;
    return doc.object();
}

/** An effort outside the supported list snaps to the closest known one. */
QVariantMap makeModelEntry(const QString &id, const QString &label,
                           const QStringList &efforts, const QString &defaultEffort, int contextWindow)
{
    QString resolvedDefault = defaultEffort.trimmed().toLower();
    if (!efforts.isEmpty() && !efforts.contains(resolvedDefault))
        resolvedDefault = efforts.contains(QStringLiteral("high")) ? QStringLiteral("high") : efforts.first();
    return QVariantMap{
        {QStringLiteral("id"), id}, {QStringLiteral("label"), label.isEmpty() ? id : label},
        {QStringLiteral("efforts"), efforts}, {QStringLiteral("defaultEffort"), resolvedDefault},
        {QStringLiteral("contextWindow"), contextWindow > 0 ? contextWindow : kDefaultContextWindow},
    };
}

/** Deduplicated append for model IDs sourced from user config files. */
void appendConfiguredModel(QVariantList &models, QSet<QString> &seen, const QString &id,
                           const QString &label, int contextWindow)
{
    const QString clean = id.trimmed();
    if (clean.isEmpty() || seen.contains(clean.toLower())) return;
    seen.insert(clean.toLower());
    models.append(makeModelEntry(clean, label.trimmed().isEmpty() ? clean : label.trimmed(),
                                 QStringList(), QString(), contextWindow));
}

/** Moves the user's configured default model (if present) to the front. */
void pinDefaultModelToFront(QVariantList &models, const QString &defaultModel)
{
    for (int i = 0; !defaultModel.isEmpty() && i < models.size(); ++i) {
        if (models[i].toMap().value(QStringLiteral("id")).toString().compare(defaultModel, Qt::CaseInsensitive) == 0) {
            if (i > 0) models.move(i, 0);
            break;
        }
    }
}

QVariantMap makeProviderEntry(const QString &id, const QString &name, const QString &subtitle,
                              const QString &icon, bool preserveColor, bool installed,
                              const QString &defaultModel, const QString &defaultEffort,
                              const QVariantList &models)
{
    QString resolvedModel = defaultModel;
    QString resolvedEffort = defaultEffort;
    if (!models.isEmpty()) {
        QVariantMap first, match;
        for (const QVariant &mv : models) {
            const QVariantMap mm = mv.toMap();
            if (first.isEmpty()) first = mm;
            if (mm.value(QStringLiteral("id")).toString() == resolvedModel) { match = mm; break; }
        }
        const QVariantMap chosen = match.isEmpty() ? first : match;
        resolvedModel = chosen.value(QStringLiteral("id")).toString();
        if (resolvedEffort.isEmpty()) resolvedEffort = chosen.value(QStringLiteral("defaultEffort")).toString();
    }
    return QVariantMap{
        {QStringLiteral("id"), id}, {QStringLiteral("name"), name}, {QStringLiteral("subtitle"), subtitle},
        {QStringLiteral("icon"), icon}, {QStringLiteral("preserveColor"), preserveColor},
        {QStringLiteral("installed"), installed}, {QStringLiteral("defaultModel"), resolvedModel},
        {QStringLiteral("defaultEffort"), resolvedEffort}, {QStringLiteral("models"), models},
    };
}

/** Bounded stdio CLI probe outcome; `started` distinguishes spawnable CLIs. */
struct ProcessProbe {
    bool started = false;
    QByteArray output;
};

/** No-op advance for one-shot subcommand probes (`<cli> models`). */
bool textProbeAdvance(const QByteArray &, QByteArray &) { return false; }

/** Bounded stdio probe: `advance` emits stdin payloads and flags completion;
 * `closeStdinAfterStart` serves one-shot subcommands. The child is always
 * killed at the deadline, so a hung CLI never blocks the caller. */
ProcessProbe runInteractiveProbe(const QString &program, const QStringList &args, int timeoutMs,
                                 const std::function<bool(const QByteArray &, QByteArray &)> &advance,
                                 bool closeStdinAfterStart = false)
{
    ProcessProbe result;
    QProcess proc;
    proc.setProgram(program);
    proc.setArguments(args);
    proc.start();
    if (!proc.waitForStarted(kSpawnTimeoutMs)) return result;
    result.started = true;
    if (closeStdinAfterStart) proc.closeWriteChannel();
    QByteArray pendingWrite;
    bool finished = advance(result.output, pendingWrite);
    if (!pendingWrite.isEmpty()) proc.write(pendingWrite);
    const qint64 deadline = QDateTime::currentMSecsSinceEpoch() + timeoutMs;
    while (!finished && proc.state() == QProcess::Running) {
        const qint64 remaining = deadline - QDateTime::currentMSecsSinceEpoch();
        if (remaining <= 0) break;
        proc.waitForReadyRead(static_cast<int>(qMin(remaining, qint64(400))));
        const QByteArray chunk = proc.readAllStandardOutput();
        result.output += chunk;
        if (chunk.isEmpty()) continue;
        pendingWrite.clear();
        finished = advance(result.output, pendingWrite);
        if (!pendingWrite.isEmpty()) proc.write(pendingWrite);
    }
    proc.kill();
    proc.waitForFinished(kKillGraceMs);
    return result;
}

/** Parses `<cli> models` output into ANSI-stripped first-token model IDs,
 * skipping help/usage/header words (model IDs never contain spaces). */
QStringList parseModelOutputLines(const QString &rawText)
{
    static const QSet<QString> kSkipTokens = {
        QStringLiteral("usage"), QStringLiteral("error"), QStringLiteral("warning"), QStringLiteral("options"),
        QStringLiteral("commands"), QStringLiteral("help"), QStringLiteral("version"), QStringLiteral("provider"),
        QStringLiteral("providers"), QStringLiteral("model"), QStringLiteral("models"), QStringLiteral("name"),
        QStringLiteral("id"), QStringLiteral("available"), QStringLiteral("description") };
    QStringList out; QSet<QString> seen;
    for (const QString &rawLine : rawText.split(QLatin1Char('\n'))) {
        const QString clean = stripAnsiEscapes(rawLine).trimmed();
        if (clean.isEmpty()) continue;
        qsizetype end = 0;
        while (end < clean.size() && !clean.at(end).isSpace()) ++end;
        const QString token = clean.left(end);
        if (token.length() < 2 || token.length() > 80) continue;
        if (token.startsWith(QLatin1Char('-')) || token.startsWith(QLatin1Char('='))) continue;
        if (kSkipTokens.contains(token.toLower())) continue;
        bool hasAlnum = false;
        for (const QChar ch : token) if (ch.isLetterOrNumber()) { hasAlnum = true; break; }
        if (!hasAlnum) continue;
        const QString key = token.toLower();
        if (seen.contains(key)) continue; else seen.insert(key);
        out.append(token);
    }
    return out;
}

/** Probes a native `models` subcommand, then the `--list-models` flag form. */
QVariantList probeModelsSubcommand(const QString &exePath, int defaultContext, QSet<QString> &seen)
{
    static const std::array<QStringList, 2> kArgForms = { QStringList{QStringLiteral("models")},
                                                          QStringList{QStringLiteral("--list-models")} };
    QVariantList models;
    for (const QStringList &args : kArgForms) {
        const ProcessProbe probe = runInteractiveProbe(exePath, args, kModelsProbeTimeoutMs, textProbeAdvance, true);
        for (const QString &id : parseModelOutputLines(QString::fromUtf8(probe.output))) {
            if (seen.contains(id.toLower())) continue;
            seen.insert(id.toLower());
            models.append(makeModelEntry(id, id, QStringList(), QString(), defaultContext));
        }
        if (!models.isEmpty()) break;
    }
    return models;
}

// --- Codex: native `codex app-server` JSON-RPC model/list + config.toml ---

constexpr const char *kCodexInitializeLine =
    "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"clientInfo\":{\"name\":\"castor\",\"version\":\"0.1.0\"},\"capabilities\":{\"experimentalApi\":true}}}\n";
constexpr const char *kCodexInitializedLine = "{\"jsonrpc\":\"2.0\",\"method\":\"initialized\",\"params\":{}}\n";
constexpr const char *kCodexModelListLine =
    "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"model/list\",\"params\":{\"includeHidden\":false}}\n";

/** Parses a `model/list` result object (`data[]` / `models[]` variants). */
QVariantList parseCodexListResponse(const QJsonObject &resultObj)
{
    QJsonArray arr = resultObj.value(QStringLiteral("data")).toArray();
    if (arr.isEmpty()) arr = resultObj.value(QStringLiteral("models")).toArray();
    QVariantList models; QSet<QString> seen;
    for (const QJsonValue &val : arr) {
        if (!val.isObject()) continue;
        const QJsonObject obj = val.toObject();
        QString id = obj.value(QStringLiteral("id")).toString().trimmed();
        if (id.isEmpty()) id = obj.value(QStringLiteral("model")).toString().trimmed();
        if (id.isEmpty() || seen.contains(id.toLower())) continue;
        seen.insert(id.toLower());
        QString label = obj.value(QStringLiteral("displayName")).toString().trimmed();
        if (label.isEmpty()) label = obj.value(QStringLiteral("label")).toString().trimmed();
        QStringList efforts;
        for (const QJsonValue &ev : obj.value(QStringLiteral("supportedReasoningEfforts")).toArray()) {
            const QString eff = ev.toString().trimmed().toLower();
            if (!eff.isEmpty() && !efforts.contains(eff)) efforts.append(eff);
        }
        models.append(makeModelEntry(id, label.isEmpty() ? id : label, efforts,
                                     obj.value(QStringLiteral("defaultReasoningEffort")).toString().trimmed().toLower(),
                                     obj.value(QStringLiteral("contextWindow")).toInt(kDefaultContextWindow)));
    }
    return models;
}

QVariantList probeCodexAppServer(const QString &exePath)
{
    // Steps: send initialize, await its result, then await model/list reply.
    int step = 0;
    QVariantList models;
    auto advance = [&](const QByteArray &out, QByteArray &write) {
        if (step == 0) {
            write = QByteArray(kCodexInitializeLine);
            ++step;
            return false;
        }
        for (const QByteArray &line : out.split('\n')) {
            const QJsonObject obj = QJsonDocument::fromJson(line).object();
            const int id = obj.value(QStringLiteral("id")).toInt(-1);
            if (id == 2) {
                if (obj.contains(QStringLiteral("result"))) {
                    models = parseCodexListResponse(obj.value(QStringLiteral("result")).toObject());
                }
                return true;
            }
            if (id == 1 && step == 1 && obj.contains(QStringLiteral("result"))) {
                write += QByteArray(kCodexInitializedLine) + QByteArray(kCodexModelListLine);
                ++step;
                return false;
            }
            if (id == 1 && step == 1 && obj.contains(QStringLiteral("error"))) return true;
        }
        return false;
    };
    runInteractiveProbe(exePath, {QStringLiteral("app-server")}, kCodexProbeTimeoutMs, advance);
    return models;
}

struct CodexConfig {
    bool loaded = false;
    QString providerKey, model, effort, approvalPolicy;
    QHash<QString, QString> providerNames;
};

CodexConfig readCodexConfig(const QString &homeDir)
{
    CodexConfig cfg;
    QFile f(QDir(homeDir).filePath(QStringLiteral(".codex/config.toml")));
    if (!f.exists() || !f.open(QIODevice::ReadOnly | QIODevice::Text)) return cfg;
    cfg.loaded = true;
    QString section;
    while (!f.atEnd()) {
        const QString line = QString::fromUtf8(f.readLine()).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) continue;
        if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
            section = line.mid(1, line.size() - 2).trimmed();
            continue;
        }
        const qsizetype eq = line.indexOf(QLatin1Char('='));
        if (eq <= 0) continue;
        const QString key = line.left(eq).trimmed();
        const QString val = stripTomlQuotes(line.mid(eq + 1));
        if (section.isEmpty()) {
            if (key == QLatin1String("model_provider")) cfg.providerKey = val;
            else if (key == QLatin1String("model")) cfg.model = val;
            else if (key == QLatin1String("model_reasoning_effort")) cfg.effort = val.toLower();
            else if (key == QLatin1String("approval_policy")) cfg.approvalPolicy = val;
        } else if (section.startsWith(QLatin1String("model_providers.")) && section.count(QLatin1Char('.')) == 1
                   && key == QLatin1String("name")) {
            const QString provKey = section.mid(16).trimmed();
            if (!provKey.isEmpty() && !val.isEmpty()) cfg.providerNames.insert(provKey, val);
        }
    }
    return cfg;
}

ProviderProbe discoverCodex(const QString &homeDir, const QStringList &searchDirs)
{
    const QString exePath = resolveCliExecutable({QStringLiteral("codex")}, searchDirs);
    const CodexConfig cfg = readCodexConfig(homeDir);
    if (exePath.isEmpty() && !cfg.loaded) return {};
    // The app-server probe reflects the user's real gateway and provider mapping.
    QVariantList models = exePath.isEmpty() ? QVariantList{} : probeCodexAppServer(exePath);
    QSet<QString> seenIds;
    for (const QVariant &mv : models) seenIds.insert(mv.toMap().value(QStringLiteral("id")).toString().toLower());
    // The configured model is real user config even when the probe misses it.
    if (!cfg.model.isEmpty() && !seenIds.contains(cfg.model.toLower())) {
        models.prepend(makeModelEntry(cfg.model, cfg.model, QStringList(), cfg.effort, kDefaultContextWindow));
    }
    pinDefaultModelToFront(models, cfg.model);
    const QString subtitle = cfg.providerKey.isEmpty()
        ? QStringLiteral("Codex CLI")
        : cfg.providerNames.value(cfg.providerKey, cfg.providerKey);
    return { makeProviderEntry(QStringLiteral("codex"), QStringLiteral("OpenAI Codex"), subtitle,
                               QStringLiteral("openai"), false, !exePath.isEmpty() || cfg.loaded,
                               cfg.model, cfg.effort, models),
             normalizeApprovalPolicy(cfg.approvalPolicy) };
}

// --- Claude Code: stream-json control_request listing + settings.json ---

QStringList claudeProbeArgs(bool strictMode)
{
    QStringList args = {
        QStringLiteral("-p"), QStringLiteral("--input-format"), QStringLiteral("stream-json"),
        QStringLiteral("--output-format"), QStringLiteral("stream-json"), QStringLiteral("--verbose"),
    };
    if (strictMode) args << QStringLiteral("--strict-mcp-config") << QStringLiteral("--mcp-config")
                         << QStringLiteral("{\"mcpServers\":{}}") << QStringLiteral("--no-session-persistence");
    return args;
}

struct ClaudeModelProbe {
    bool sawSuccess = false;
    QVariantList models;
    QString defaultModel;
};

/** Parses stdout lines for the `control_response` model listing envelope. */
ClaudeModelProbe parseClaudeControlResponse(const QByteArray &output)
{
    ClaudeModelProbe probe;
    for (const QByteArray &line : output.split('\n')) {
        const QJsonObject obj = QJsonDocument::fromJson(line).object();
        if (obj.value(QStringLiteral("type")).toString() != QLatin1String("control_response")) continue;
        const QJsonObject response = obj.value(QStringLiteral("response")).toObject();
        if (response.value(QStringLiteral("subtype")).toString() != QLatin1String("success")) continue;
        probe.sawSuccess = true;
        const QJsonArray arr = response.value(QStringLiteral("response")).toObject().value(QStringLiteral("models")).toArray();
        QVariantList models; QSet<QString> seen;
        for (const QJsonValue &val : arr) {
            const QJsonObject m = val.toObject();
            const QString value = m.value(QStringLiteral("value")).toString().trimmed();
            const QString resolved = m.value(QStringLiteral("resolvedModel")).toString().trimmed();
            if (m.value(QStringLiteral("disabled")).toBool(false) || value.isEmpty()) continue;
            if (value.compare(QLatin1String("default"), Qt::CaseInsensitive) == 0) {
                if (!resolved.isEmpty()) probe.defaultModel = resolved;
                continue;
            }
            const QString id = resolved.isEmpty() ? value : resolved;
            if (seen.contains(id.toLower())) continue;
            seen.insert(id.toLower());
            QStringList efforts;
            if (m.value(QStringLiteral("supportsEffort")).toBool(false)) {
                for (const QJsonValue &ev : m.value(QStringLiteral("supportedEffortLevels")).toArray()) {
                    const QString eff = ev.toString().trimmed().toLower();
                    if (!eff.isEmpty() && !efforts.contains(eff)) efforts.append(eff);
                }
            }
            models.append(makeModelEntry(id, m.value(QStringLiteral("displayName")).toString().trimmed(),
                                         efforts, QString(), kDefaultContextWindow));
        }
        probe.models = models;
        break;
    }
    return probe;
}

ClaudeModelProbe probeClaudeListModels(const QString &exePath)
{
    static const QByteArray kControlRequest =
        "{\"type\":\"control_request\",\"request_id\":\"castor-model-discovery\","
        "\"request\":{\"subtype\":\"list_models\"}}\n";
    // Older CLIs reject the strict-MCP/session flags and exit early; the
    // plain stream-json argument set reaches the same control channel.
    for (const bool strictMode : {true, false}) {
        bool sent = false;
        ClaudeModelProbe probe;
        auto advance = [&sent, &probe](const QByteArray &out, QByteArray &write) {
            if (!sent) {
                // stdin stays open until the success envelope arrives; closing
                // it early would drop the pending control request.
                write = kControlRequest;
                sent = true;
                return false;
            }
            probe = parseClaudeControlResponse(out);
            return probe.sawSuccess;
        };
        runInteractiveProbe(exePath, claudeProbeArgs(strictMode), kClaudeProbeTimeoutMs, advance);
        if (probe.sawSuccess) return probe;
    }
    return {};
}

struct ClaudeSettings {
    bool loaded = false;
    QString model, envModel, envOpus, envSonnet, envHaiku, approvalPolicy;
    QStringList availableModels;
    int contextWindow = kDefaultContextWindow;
};

ClaudeSettings readClaudeSettings(const QString &homeDir)
{
    ClaudeSettings s;
    bool ok = false;
    const QJsonObject root = readJsonObjectFile(QDir(homeDir).filePath(QStringLiteral(".claude/settings.json")), &ok);
    if (!ok) return s;
    s.loaded = true;
    s.model = root.value(QStringLiteral("model")).toString().trimmed();
    const QJsonObject envObj = root.value(QStringLiteral("env")).toObject();
    s.envModel = envObj.value(QStringLiteral("ANTHROPIC_MODEL")).toString().trimmed();
    s.envOpus = envObj.value(QStringLiteral("ANTHROPIC_DEFAULT_OPUS_MODEL")).toString().trimmed();
    s.envSonnet = envObj.value(QStringLiteral("ANTHROPIC_DEFAULT_SONNET_MODEL")).toString().trimmed();
    s.envHaiku = envObj.value(QStringLiteral("ANTHROPIC_DEFAULT_HAIKU_MODEL")).toString().trimmed();
    s.approvalPolicy = root.value(QStringLiteral("permissions")).toObject()
                           .value(QStringLiteral("defaultMode")).toString();
    for (const QJsonValue &v : root.value(QStringLiteral("availableModels")).toArray()) {
        const QString m = v.toString().trimmed();
        if (!m.isEmpty()) s.availableModels.append(m);
    }
    bool okCtx = false;
    const int parsedCtx = envObj.value(QStringLiteral("CLAUDE_CODE_MAX_CONTEXT_TOKENS"))
                              .toString().trimmed().toInt(&okCtx);
    if (okCtx && parsedCtx > 0) s.contextWindow = parsedCtx;
    return s;
}

ProviderProbe discoverClaude(const QString &homeDir, const QStringList &searchDirs)
{
    const QString exePath = resolveCliExecutable({QStringLiteral("claude")}, searchDirs);
    const ClaudeSettings settings = readClaudeSettings(homeDir);
    if (exePath.isEmpty() && !settings.loaded) return {};
    // Live control_request probe: zero API turns, honoring any custom gateway.
    ClaudeModelProbe probe;
    if (!exePath.isEmpty()) probe = probeClaudeListModels(exePath);
    QVariantList models = probe.models; QSet<QString> seen;
    for (const QVariant &mv : models) seen.insert(mv.toMap().value(QStringLiteral("id")).toString().toLower());
    // settings.json custom models extend the live result; efforts unknown there.
    QStringList configuredExtras = settings.availableModels;
    configuredExtras << settings.envModel << settings.envOpus << settings.envSonnet << settings.envHaiku;
    for (const QString &m : configuredExtras) appendConfiguredModel(models, seen, m, m, settings.contextWindow);
    // Active default: probe answer, then alias resolved via env override.
    QString defaultModel = probe.defaultModel;
    if (defaultModel.isEmpty()) {
        const QString lower = settings.model.toLower();
        if (lower == QLatin1String("haiku")) defaultModel = settings.envHaiku;
        else if (lower == QLatin1String("sonnet")) defaultModel = settings.envSonnet;
        else if (lower == QLatin1String("opus")) defaultModel = settings.envOpus;
        else defaultModel = settings.model;
    }
    if (defaultModel.isEmpty()) defaultModel = settings.envModel;
    return { makeProviderEntry(QStringLiteral("claude"), QStringLiteral("Claude Code"),
                               QStringLiteral("Claude CLI"), QStringLiteral("claude"), true,
                               !exePath.isEmpty() || settings.loaded,
                               defaultModel, QString(), models),
             normalizeApprovalPolicy(settings.approvalPolicy) };
}

// --- OpenCode: `opencode models` output + opencode.json provider entries ---

ProviderProbe discoverOpenCode(const QString &homeDir, const QStringList &searchDirs)
{
    const QString exePath = resolveCliExecutable({QStringLiteral("opencode")}, searchDirs);
    const QDir cfgDir(QDir(homeDir).filePath(QStringLiteral(".config/opencode")));
    QString cfgPath = cfgDir.filePath(QStringLiteral("opencode.json"));
    if (!QFileInfo::exists(cfgPath)) cfgPath = cfgDir.filePath(QStringLiteral("config.json"));
    bool hasCfg = false;
    const QJsonObject root = readJsonObjectFile(cfgPath, &hasCfg);
    if (exePath.isEmpty() && !hasCfg) return {};
    QVariantList models; QSet<QString> seen;
    // Live output covers custom gateways; config file entries extend it.
    if (!exePath.isEmpty()) models = probeModelsSubcommand(exePath, kOpenCodeDefaultContext, seen);
    const QString defaultModel = root.value(QStringLiteral("model")).toString().trimmed();
    const QJsonObject providersObj = root.value(QStringLiteral("provider")).toObject();
    for (auto provIt = providersObj.constBegin(); provIt != providersObj.constEnd(); ++provIt) {
        const QString provKey = provIt.key().trimmed();
        if (!provIt.value().isObject() || provKey.isEmpty()) continue;
        const QJsonObject modelsObj = provIt.value().toObject().value(QStringLiteral("models")).toObject();
        for (auto modIt = modelsObj.constBegin(); modIt != modelsObj.constEnd(); ++modIt) {
            const QString modKey = modIt.key().trimmed();
            if (modKey.isEmpty()) continue;
            const QString fullId = provKey + QLatin1Char('/') + modKey;
            if (seen.contains(fullId.toLower())) continue;
            const QJsonObject meta = modIt.value().toObject();
            const QString name = meta.value(QStringLiteral("name")).toString().trimmed();
            const int ctx = meta.value(QStringLiteral("limit")).toObject().value(QStringLiteral("context")).toInt(kOpenCodeDefaultContext);
            appendConfiguredModel(models, seen, fullId,
                                  name.isEmpty() ? fullId : (name + QStringLiteral(" · ") + provKey), ctx);
        }
    }
    appendConfiguredModel(models, seen, defaultModel, defaultModel, kOpenCodeDefaultContext);
    pinDefaultModelToFront(models, defaultModel);
    return { makeProviderEntry(QStringLiteral("opencode"), QStringLiteral("OpenCode"),
                               QStringLiteral("OpenCode CLI"), QStringLiteral("opencode"), true,
                               !exePath.isEmpty() || hasCfg, defaultModel, QString(), models),
             QString() };
}

// --- Cursor CLI: `cursor-agent models` output probe ---

ProviderProbe discoverCursor(const QStringList &searchDirs)
{
    const QString exePath = resolveCliExecutable({QStringLiteral("cursor-agent"), QStringLiteral("agent")}, searchDirs);
    if (exePath.isEmpty()) return {};
    QSet<QString> seen;
    const QVariantList models = probeModelsSubcommand(exePath, kDefaultContextWindow, seen);
    const QString firstModel = models.isEmpty()
        ? QString() : models.first().toMap().value(QStringLiteral("id")).toString();
    return { makeProviderEntry(QStringLiteral("cursor"), QStringLiteral("Cursor CLI"),
                               QStringLiteral("Cursor Agent"), QStringLiteral("cursor"), true, true,
                               firstModel, QString(), models),
             QString() };
}

// --- Antigravity: `agy models` output + ~/.gemini local configuration ---

ProviderProbe discoverAntigravity(const QString &homeDir, const QStringList &searchDirs)
{
    const QString exePath = resolveCliExecutable({QStringLiteral("agy"), QStringLiteral("antigravity")}, searchDirs);
    const QDir geminiDir(QDir(homeDir).filePath(QStringLiteral(".gemini")));
    const bool hasLocalInstall = QFileInfo::exists(geminiDir.filePath(QStringLiteral("antigravity")));
    bool hasCfg = false, hasSettings = false;
    const QJsonObject cfgRoot = readJsonObjectFile(geminiDir.filePath(QStringLiteral("config/config.json")), &hasCfg);
    const QJsonObject settingsRoot = readJsonObjectFile(geminiDir.filePath(QStringLiteral("settings.json")), &hasSettings);
    if (exePath.isEmpty() && !hasLocalInstall && !hasCfg && !hasSettings) return {};
    QVariantList models; QSet<QString> seen;
    if (!exePath.isEmpty()) models = probeModelsSubcommand(exePath, kAntigravityDefaultContext, seen);
    QString defaultModel;
    for (const QJsonObject &root : {cfgRoot, settingsRoot}) {
        for (const QJsonValue &v : root.value(QStringLiteral("availableModels")).toArray()) {
            appendConfiguredModel(models, seen, v.toString(), v.toString(), kAntigravityDefaultContext);
        }
        const QString configured = root.value(QStringLiteral("model")).toString().trimmed();
        if (!configured.isEmpty()) {
            defaultModel = configured;
            appendConfiguredModel(models, seen, configured, configured, kAntigravityDefaultContext);
        }
    }
    return { makeProviderEntry(QStringLiteral("antigravity"), QStringLiteral("Antigravity"),
                               exePath.isEmpty() ? QStringLiteral("Antigravity Local") : QStringLiteral("agy CLI"),
                               QStringLiteral("antigravity"), true,
                               !exePath.isEmpty() || hasLocalInstall || hasCfg || hasSettings,
                               defaultModel, QString(), models),
             QString() };
}

// --- Snapshot serialization ---

QJsonObject snapshotToJson(const AgentDiscoverySnapshot &snapshot)
{
    QJsonObject root{{QStringLiteral("version"), kCacheSchemaVersion}};
    if (!snapshot.detectedApprovalPolicy.isEmpty())
        root.insert(QStringLiteral("detectedApprovalPolicy"), snapshot.detectedApprovalPolicy);
    QJsonArray arr;
    for (const QVariant &pv : snapshot.providers) arr.append(QJsonObject::fromVariantMap(pv.toMap()));
    root.insert(QStringLiteral("providers"), arr);
    return root;
}

AgentDiscoverySnapshot snapshotFromJson(const QJsonObject &root)
{
    AgentDiscoverySnapshot snap;
    if (root.value(QStringLiteral("version")).toInt() != kCacheSchemaVersion) return snap;
    snap.detectedApprovalPolicy = normalizeApprovalPolicy(root.value(QStringLiteral("detectedApprovalPolicy")).toString());
    for (const QJsonValue &pv : root.value(QStringLiteral("providers")).toArray()) {
        if (pv.isObject()) snap.providers.append(pv.toObject().toVariantMap());
    }
    return snap;
}

} // namespace

AgentDiscovery::AgentDiscovery(const QString &dataDir, QObject *parent)
    : QObject(parent), m_dataDir(dataDir)
{
    loadCache();
}

AgentDiscovery::~AgentDiscovery()
{
    m_shuttingDown.store(true);
    if (m_refreshThread.joinable()) m_refreshThread.join();
}

QString AgentDiscovery::cacheFilePath() const
{
    const QString base = m_dataDir.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) : m_dataDir;
    return QDir(base).filePath(QLatin1String(kCacheFileName));
}

AgentDiscoverySnapshot AgentDiscovery::readCacheFile(const QString &path)
{
    bool ok = false;
    const QJsonObject root = readJsonObjectFile(path, &ok);
    return ok ? snapshotFromJson(root) : AgentDiscoverySnapshot{};
}

void AgentDiscovery::writeCacheFile(const QString &path, const AgentDiscoverySnapshot &snapshot)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return;
    file.write(QJsonDocument(snapshotToJson(snapshot)).toJson(QJsonDocument::Indented));
    file.commit();
}

void AgentDiscovery::loadCache()
{
    const AgentDiscoverySnapshot snap = readCacheFile(cacheFilePath());
    if (!snap.providers.isEmpty()) {
        m_catalog = snap.providers;
        emit catalogChanged();
    }
    if (!snap.detectedApprovalPolicy.isEmpty()) {
        m_detectedApprovalPolicy = snap.detectedApprovalPolicy;
        emit approvalPolicyDetected(m_detectedApprovalPolicy);
    }
}

void AgentDiscovery::refreshAsync()
{
    if (m_shuttingDown.load()) return;
    bool expected = false;
    if (!m_refreshInFlight.compare_exchange_strong(expected, true)) {
        // Mid-pass refresh requests queue a follow-up pass, never get dropped.
        m_refreshPending.store(true);
        return;
    }
    if (m_refreshThread.joinable()) m_refreshThread.join();
    m_loading = true;
    emit loadingChanged();
    const QString cachePath = cacheFilePath();
    const QString homeDir = QDir::homePath();
    QPointer<AgentDiscovery> self(this);
    m_refreshThread = std::thread([this, self, cachePath, homeDir]() {
        AtomicFlagGuard guard{m_refreshInFlight};
        for (;;) {
            m_refreshPending.store(false);
            const AgentDiscoverySnapshot snap = scanLocalHost(homeDir);
            if (m_shuttingDown.load()) return;
            writeCacheFile(cachePath, snap);
            if (m_shuttingDown.load() || !self) return;
            const bool finalPass = !m_refreshPending.exchange(false);
            QMetaObject::invokeMethod(self, [self, snap, finalPass]() {
                if (!self) return;
                self->m_catalog = snap.providers;
                self->m_loading = !finalPass;
                if (!snap.detectedApprovalPolicy.isEmpty()) {
                    self->m_detectedApprovalPolicy = snap.detectedApprovalPolicy;
                    emit self->approvalPolicyDetected(self->m_detectedApprovalPolicy);
                }
                emit self->catalogChanged();
                emit self->loadingChanged();
            }, Qt::QueuedConnection);
            if (finalPass) return;
        }
    });
}

AgentDiscoverySnapshot AgentDiscovery::scanLocalHost(const QString &homeDir)
{
    const QString resolvedHome = homeDir.isEmpty() ? QDir::homePath() : homeDir;
    const QStringList searchDirs = collectSearchDirs(resolvedHome);
    // Probes run concurrently, so refresh latency tracks the slowest probe.
    auto codexF = std::async(std::launch::async, discoverCodex, resolvedHome, searchDirs);
    auto claudeF = std::async(std::launch::async, discoverClaude, resolvedHome, searchDirs);
    auto openCodeF = std::async(std::launch::async, discoverOpenCode, resolvedHome, searchDirs);
    auto cursorF = std::async(std::launch::async, discoverCursor, searchDirs);
    auto antigravityF = std::async(std::launch::async, discoverAntigravity, resolvedHome, searchDirs);
    const ProviderProbe probes[] = {codexF.get(), claudeF.get(), openCodeF.get(), cursorF.get(), antigravityF.get()};
    AgentDiscoverySnapshot snap;
    for (const ProviderProbe &p : probes) {
        if (!p.entry.isEmpty()) snap.providers.append(p.entry);
        if (snap.detectedApprovalPolicy.isEmpty()) snap.detectedApprovalPolicy = p.approvalPolicy;
    }
    return snap;
}
