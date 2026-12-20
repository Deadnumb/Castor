#include "app/bridge/agent_discovery.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPointer>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QStringList>
#include <QVariantMap>

namespace {

constexpr int kCacheSchemaVersion = 1;
constexpr int kDefaultContextWindow = 200000;
constexpr int kOpenCodeDefaultContext = 128000;
constexpr int kAntigravityDefaultContext = 1000000;

struct AtomicFlagGuard {
    std::atomic<bool> &flag;
    ~AtomicFlagGuard() { flag.store(false); }
};

QString normalizeApprovalPolicy(const QString &raw)
{
    const QString s = raw.trimmed().toLower();
    if (s == QLatin1String("never") || s == QLatin1String("bypasspermissions")
        || s == QLatin1String("dontask") || s == QLatin1String("full-auto")) {
        return QStringLiteral("never");
    }
    if (s == QLatin1String("auto-edit") || s == QLatin1String("on-failure")
        || s == QLatin1String("acceptedits") || s == QLatin1String("auto")) {
        return QStringLiteral("auto-edit");
    }
    if (s == QLatin1String("on-request") || s == QLatin1String("untrusted")
        || s == QLatin1String("default") || s == QLatin1String("plan")
        || s == QLatin1String("manual")) {
        return QStringLiteral("on-request");
    }
    return QString();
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

QStringList collectSearchDirs(const QString &homeDir)
{
    QStringList dirs;
    QSet<QString> seen;
    auto addDir = [&dirs, &seen](const QString &raw) {
        if (raw.isEmpty()) return;
        const QString clean = QDir::cleanPath(raw);
        const QString key = clean.toLower();
        if (!seen.contains(key)) { seen.insert(key); dirs.append(clean); }
    };

    const QString pathEnv = qEnvironmentVariable("PATH");
    if (!pathEnv.isEmpty()) {
        for (const QString &part : pathEnv.split(QDir::listSeparator(), Qt::SkipEmptyParts)) {
            addDir(part.trimmed());
        }
    }
    if (const QString appData = qEnvironmentVariable("APPDATA"); !appData.isEmpty()) {
        addDir(QDir(appData).filePath(QStringLiteral("npm")));
    }
    if (const QString localAppData = qEnvironmentVariable("LOCALAPPDATA"); !localAppData.isEmpty()) {
        addDir(QDir(localAppData).filePath(QStringLiteral("agy/bin")));
        addDir(QDir(localAppData).filePath(QStringLiteral("Programs/Antigravity/bin")));
    }
    if (const QString userProfile = qEnvironmentVariable("USERPROFILE"); !userProfile.isEmpty()) {
        addDir(QDir(userProfile).filePath(QStringLiteral(".local/bin")));
        addDir(QDir(userProfile).filePath(QStringLiteral(".opencode/bin")));
    }
    if (!homeDir.isEmpty()) {
        addDir(QDir(homeDir).filePath(QStringLiteral(".local/bin")));
        addDir(QDir(homeDir).filePath(QStringLiteral(".opencode/bin")));
        addDir(QDir(homeDir).filePath(QStringLiteral(".npm-global/bin")));
    }
    return dirs;
}

bool findCliExecutable(const QStringList &names, const QStringList &searchDirs)
{
    static const QStringList kExtensions = {
        QString(), QStringLiteral(".exe"), QStringLiteral(".cmd"),
        QStringLiteral(".ps1"), QStringLiteral(".bat"),
    };
    for (const QString &name : names) {
        if (!QStandardPaths::findExecutable(name, searchDirs).isEmpty()) return true;
        for (const QString &dir : searchDirs) {
            const QDir qdir(dir);
            for (const QString &ext : kExtensions) {
                const QString candidate = qdir.filePath(name + ext);
                if (QFileInfo::exists(candidate) && QFileInfo(candidate).isFile()) return true;
            }
        }
    }
    return false;
}

QJsonObject readJsonObjectFile(const QString &path, bool *ok = nullptr)
{
    if (ok) *ok = false;
    QFile f(path);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) return {};
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return {};
    if (ok) *ok = true;
    return doc.object();
}

QVariantMap makeModelEntry(const QString &id, const QString &label,
                           const QStringList &efforts, const QString &defaultEffort,
                           int contextWindow)
{
    QString resolvedDefault = defaultEffort.trimmed().toLower();
    if (!efforts.isEmpty() && !efforts.contains(resolvedDefault)) {
        resolvedDefault = efforts.contains(QStringLiteral("high")) ? QStringLiteral("high") : efforts.first();
    }
    return QVariantMap{
        {QStringLiteral("id"), id},
        {QStringLiteral("label"), label.isEmpty() ? id : label},
        {QStringLiteral("efforts"), efforts},
        {QStringLiteral("defaultEffort"), resolvedDefault},
        {QStringLiteral("contextWindow"), contextWindow > 0 ? contextWindow : kDefaultContextWindow},
    };
}

QVariantMap makeProviderEntry(const QString &id, const QString &name, const QString &subtitle,
                              const QString &icon, bool preserveColor, bool installed,
                              const QString &defaultModel, const QString &defaultEffort,
                              const QVariantList &models)
{
    QString resolvedModel = defaultModel;
    QString resolvedEffort = defaultEffort;
    if (!models.isEmpty()) {
        bool found = false;
        for (const QVariant &mv : models) {
            const QVariantMap mm = mv.toMap();
            if (mm.value(QStringLiteral("id")).toString() == resolvedModel) {
                found = true;
                if (resolvedEffort.isEmpty()) resolvedEffort = mm.value(QStringLiteral("defaultEffort")).toString();
                break;
            }
        }
        if (!found) {
            const QVariantMap first = models.first().toMap();
            resolvedModel = first.value(QStringLiteral("id")).toString();
            if (resolvedEffort.isEmpty()) resolvedEffort = first.value(QStringLiteral("defaultEffort")).toString();
        }
    }
    return QVariantMap{
        {QStringLiteral("id"), id}, {QStringLiteral("name"), name}, {QStringLiteral("subtitle"), subtitle},
        {QStringLiteral("icon"), icon}, {QStringLiteral("preserveColor"), preserveColor},
        {QStringLiteral("installed"), installed}, {QStringLiteral("defaultModel"), resolvedModel},
        {QStringLiteral("defaultEffort"), resolvedEffort}, {QStringLiteral("models"), models},
    };
}

void parseCodexCatalogFile(const QString &path, const QString &fallbackEffort,
                           QVariantList &outModels, QSet<QString> &seenIds)
{
    const QJsonArray arr = readJsonObjectFile(path).value(QStringLiteral("models")).toArray();
    for (const QJsonValue &val : arr) {
        if (!val.isObject()) continue;
        const QJsonObject obj = val.toObject();
        if (obj.value(QStringLiteral("visibility")).toString().trimmed().toLower() == QLatin1String("hide")) continue;
        const QString slug = obj.value(QStringLiteral("slug")).toString().trimmed();
        if (slug.isEmpty() || seenIds.contains(slug.toLower())) continue;
        seenIds.insert(slug.toLower());

        QStringList efforts;
        for (const QJsonValue &lv : obj.value(QStringLiteral("supported_reasoning_levels")).toArray()) {
            const QString eff = (lv.isObject() ? lv.toObject().value(QStringLiteral("effort")).toString() : lv.toString()).trimmed().toLower();
            if (!eff.isEmpty() && !efforts.contains(eff)) efforts.append(eff);
        }
        if (efforts.isEmpty()) efforts = {QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high")};

        const QString displayName = obj.value(QStringLiteral("display_name")).toString().trimmed();
        const QString defEffort = obj.value(QStringLiteral("default_reasoning_level")).toString().trimmed().toLower();
        const int ctx = obj.value(QStringLiteral("context_window")).toInt(kDefaultContextWindow);
        outModels.append(makeModelEntry(
            slug, displayName.isEmpty() ? slug : displayName, efforts,
            defEffort.isEmpty() ? (fallbackEffort.isEmpty() ? QStringLiteral("high") : fallbackEffort) : defEffort,
            ctx > 0 ? ctx : kDefaultContextWindow));
    }
}

QVariantMap discoverCodex(const QString &homeDir, const QStringList &searchDirs, QString &outApprovalPolicy)
{
    const bool cliFound = findCliExecutable({QStringLiteral("codex")}, searchDirs);
    const QDir codexDir(QDir(homeDir).filePath(QStringLiteral(".codex")));
    const QString configPath = codexDir.filePath(QStringLiteral("config.toml"));
    const bool hasConfig = QFileInfo::exists(configPath);
    if (!cliFound && !hasConfig) return {};

    QString configuredProvider, configuredModel, configuredEffort, catalogJson, approvalPolicy;
    QHash<QString, QString> providerNames;
    if (hasConfig) {
        QFile f(configPath);
        if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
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
                    if (key == QLatin1String("model_provider")) configuredProvider = val;
                    else if (key == QLatin1String("model")) configuredModel = val;
                    else if (key == QLatin1String("model_reasoning_effort")) configuredEffort = val.toLower();
                    else if (key == QLatin1String("model_catalog_json")) catalogJson = val;
                    else if (key == QLatin1String("approval_policy")) approvalPolicy = val;
                } else if (section.startsWith(QLatin1String("model_providers.")) && section.count(QLatin1Char('.')) == 1
                           && key == QLatin1String("name")) {
                    const QString provKey = section.mid(16).trimmed();
                    if (!provKey.isEmpty() && !val.isEmpty()) providerNames.insert(provKey, val);
                }
            }
        }
    }
    if (outApprovalPolicy.isEmpty() && !approvalPolicy.isEmpty()) {
        outApprovalPolicy = normalizeApprovalPolicy(approvalPolicy);
    }

    QVariantList models;
    QSet<QString> seenIds;
    if (!catalogJson.isEmpty()) {
        const QString catalogPath = QDir::isAbsolutePath(catalogJson) ? catalogJson : codexDir.filePath(catalogJson);
        if (QFileInfo::exists(catalogPath)) parseCodexCatalogFile(catalogPath, configuredEffort, models, seenIds);
    }
    if (const QString cachePath = codexDir.filePath(QStringLiteral("models_cache.json")); QFileInfo::exists(cachePath)) {
        parseCodexCatalogFile(cachePath, configuredEffort, models, seenIds);
    }
    if (!configuredModel.isEmpty()) {
        int existingIdx = -1;
        for (int i = 0; i < models.size(); ++i) {
            if (models[i].toMap().value(QStringLiteral("id")).toString().compare(configuredModel, Qt::CaseInsensitive) == 0) {
                existingIdx = i; break;
            }
        }
        if (existingIdx > 0) models.move(existingIdx, 0);
        else if (existingIdx < 0) {
            models.prepend(makeModelEntry(configuredModel, configuredModel,
                {QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high")},
                configuredEffort.isEmpty() ? QStringLiteral("high") : configuredEffort, kDefaultContextWindow));
        }
    }
    if (models.isEmpty() && !cliFound) return {};

    const QString subtitle = configuredProvider.isEmpty()
        ? QStringLiteral("Codex CLI")
        : providerNames.value(configuredProvider, configuredProvider);
    return makeProviderEntry(QStringLiteral("codex"), QStringLiteral("OpenAI Codex"), subtitle,
                             QStringLiteral("openai"), false, cliFound, configuredModel, configuredEffort, models);
}

QVariantMap discoverClaude(const QString &homeDir, const QStringList &searchDirs, QString &outApprovalPolicy)
{
    const bool cliFound = findCliExecutable({QStringLiteral("claude")}, searchDirs);
    bool hasSettings = false;
    const QJsonObject root = readJsonObjectFile(QDir(homeDir).filePath(QStringLiteral(".claude/settings.json")), &hasSettings);
    if (!cliFound && !hasSettings) return {};

    const QJsonObject envObj = root.value(QStringLiteral("env")).toObject();
    if (outApprovalPolicy.isEmpty()) {
        outApprovalPolicy = normalizeApprovalPolicy(
            root.value(QStringLiteral("permissions")).toObject().value(QStringLiteral("defaultMode")).toString());
    }

    int contextWindow = kDefaultContextWindow;
    bool okCtx = false;
    const QString ctxStr = envObj.value(QStringLiteral("CLAUDE_CODE_MAX_CONTEXT_TOKENS")).toString().trimmed();
    const int parsedCtx = ctxStr.isEmpty() ? envObj.value(QStringLiteral("CLAUDE_CODE_MAX_CONTEXT_TOKENS")).toInt(0) : ctxStr.toInt(&okCtx);
    if ((okCtx || ctxStr.isEmpty()) && parsedCtx > 0) contextWindow = parsedCtx;

    const QString envModel = envObj.value(QStringLiteral("ANTHROPIC_MODEL")).toString().trimmed();
    const QString envOpus = envObj.value(QStringLiteral("ANTHROPIC_DEFAULT_OPUS_MODEL")).toString().trimmed();
    const QString envSonnet = envObj.value(QStringLiteral("ANTHROPIC_DEFAULT_SONNET_MODEL")).toString().trimmed();
    const QString envHaiku = envObj.value(QStringLiteral("ANTHROPIC_DEFAULT_HAIKU_MODEL")).toString().trimmed();

    QStringList collected;
    QSet<QString> seen;
    auto push = [&collected, &seen](const QString &m) {
        const QString clean = m.trimmed();
        if (!clean.isEmpty() && !seen.contains(clean.toLower())) {
            seen.insert(clean.toLower()); collected.append(clean);
        }
    };
    for (const QJsonValue &v : root.value(QStringLiteral("availableModels")).toArray()) push(v.toString());
    push(envModel); push(envOpus); push(envSonnet); push(envHaiku);

    if (collected.isEmpty()) {
        if (!cliFound) return {};
        collected = {QStringLiteral("claude-opus-4-6"), QStringLiteral("claude-sonnet-4-6"), QStringLiteral("claude-haiku-4-5")};
        for (const QString &m : collected) seen.insert(m.toLower());
    }

    QString defaultModel = root.value(QStringLiteral("model")).toString().trimmed();
    const QString lowerDef = defaultModel.toLower();
    if (lowerDef == QLatin1String("haiku") && !envHaiku.isEmpty()) defaultModel = envHaiku;
    else if (lowerDef == QLatin1String("sonnet") && !envSonnet.isEmpty()) defaultModel = envSonnet;
    else if (lowerDef == QLatin1String("opus") && !envOpus.isEmpty()) defaultModel = envOpus;
    else if (defaultModel.isEmpty() || !seen.contains(lowerDef)) defaultModel = envModel.isEmpty() ? collected.first() : envModel;

    const QStringList efforts = {QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high"), QStringLiteral("max")};
    QVariantList models;
    for (const QString &id : collected) models.append(makeModelEntry(id, id, efforts, QStringLiteral("high"), contextWindow));

    return makeProviderEntry(QStringLiteral("claude"), QStringLiteral("Claude Code"), QStringLiteral("Claude CLI"),
                             QStringLiteral("claude"), true, cliFound, defaultModel, QStringLiteral("high"), models);
}

QVariantMap discoverAntigravity(const QString &homeDir, const QStringList &searchDirs)
{
    const bool cliFound = findCliExecutable({QStringLiteral("agy"), QStringLiteral("antigravity")}, searchDirs);
    const QDir geminiDir(QDir(homeDir).filePath(QStringLiteral(".gemini")));
    const QString cfgPath = geminiDir.filePath(QStringLiteral("config/config.json"));
    const QString settingsPath = geminiDir.filePath(QStringLiteral("settings.json"));
    if (!cliFound && !QFileInfo::exists(geminiDir.filePath(QStringLiteral("antigravity"))) && !QFileInfo::exists(cfgPath)) {
        return {};
    }

    QStringList collected;
    QSet<QString> seen;
    auto push = [&collected, &seen](const QString &m) {
        const QString clean = m.trimmed();
        if (!clean.isEmpty() && !seen.contains(clean.toLower())) { seen.insert(clean.toLower()); collected.append(clean); }
    };
    for (const QString &path : {cfgPath, settingsPath}) {
        const QJsonObject obj = readJsonObjectFile(path);
        for (const QJsonValue &v : obj.value(QStringLiteral("availableModels")).toArray()) push(v.toString());
        push(obj.value(QStringLiteral("model")).toString());
    }
    if (collected.isEmpty()) {
        collected = {QStringLiteral("gemini-3-pro"), QStringLiteral("gemini-3-flash"), QStringLiteral("claude-sonnet-4-6")};
    }

    const QStringList efforts = {QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high"), QStringLiteral("xhigh")};
    QVariantList models;
    for (const QString &id : collected) models.append(makeModelEntry(id, id, efforts, QStringLiteral("high"), kAntigravityDefaultContext));

    return makeProviderEntry(QStringLiteral("antigravity"), QStringLiteral("Antigravity"),
                             cliFound ? QStringLiteral("agy CLI") : QStringLiteral("Antigravity Local"),
                             QStringLiteral("antigravity"), true, cliFound, collected.first(), QStringLiteral("high"), models);
}

QVariantMap discoverOpenCode(const QString &homeDir, const QStringList &searchDirs)
{
    const bool cliFound = findCliExecutable({QStringLiteral("opencode")}, searchDirs);
    const QDir cfgDir(QDir(homeDir).filePath(QStringLiteral(".config/opencode")));
    QString cfgPath = cfgDir.filePath(QStringLiteral("opencode.json"));
    if (!QFileInfo::exists(cfgPath)) cfgPath = cfgDir.filePath(QStringLiteral("config.json"));
    bool hasCfg = false;
    const QJsonObject root = readJsonObjectFile(cfgPath, &hasCfg);
    if (!cliFound && !hasCfg) return {};

    const QString defaultModel = root.value(QStringLiteral("model")).toString().trimmed();
    const QJsonObject providersObj = root.value(QStringLiteral("provider")).toObject();
    const QStringList defaultEfforts = {QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high")};
    QVariantList models;
    QSet<QString> seen;

    for (auto provIt = providersObj.constBegin(); provIt != providersObj.constEnd(); ++provIt) {
        if (!provIt.value().isObject()) continue;
        const QString provKey = provIt.key().trimmed();
        const QJsonObject modelsObj = provIt.value().toObject().value(QStringLiteral("models")).toObject();
        for (auto modIt = modelsObj.constBegin(); modIt != modelsObj.constEnd(); ++modIt) {
            const QString modKey = modIt.key().trimmed();
            if (provKey.isEmpty() || modKey.isEmpty()) continue;
            const QString fullId = provKey + QLatin1Char('/') + modKey;
            if (seen.contains(fullId.toLower())) continue;
            seen.insert(fullId.toLower());

            const QJsonObject meta = modIt.value().toObject();
            const QString name = meta.value(QStringLiteral("name")).toString().trimmed();
            const QString label = name.isEmpty() ? fullId : (name + QStringLiteral(" · ") + provKey);
            const int ctx = meta.value(QStringLiteral("limit")).toObject().value(QStringLiteral("context")).toInt(kOpenCodeDefaultContext);
            const bool supportsReasoning = !meta.contains(QStringLiteral("reasoning")) || meta.value(QStringLiteral("reasoning")).toBool(true);
            models.append(makeModelEntry(fullId, label, supportsReasoning ? defaultEfforts : QStringList{},
                                         supportsReasoning ? QStringLiteral("medium") : QString(),
                                         ctx > 0 ? ctx : kOpenCodeDefaultContext));
        }
    }
    if (!defaultModel.isEmpty() && !seen.contains(defaultModel.toLower())) {
        models.prepend(makeModelEntry(defaultModel, defaultModel, defaultEfforts, QStringLiteral("medium"), kOpenCodeDefaultContext));
    }
    if (models.isEmpty()) return {};

    return makeProviderEntry(QStringLiteral("opencode"), QStringLiteral("OpenCode"), QStringLiteral("OpenCode CLI"),
                             QStringLiteral("opencode"), true, cliFound, defaultModel, QStringLiteral("medium"), models);
}

QVariantMap discoverCursor(const QString &homeDir, const QStringList &searchDirs)
{
    const bool cliFound = findCliExecutable({QStringLiteral("cursor")}, searchDirs);
    bool hasCfg = false;
    const QJsonObject root = readJsonObjectFile(QDir(homeDir).filePath(QStringLiteral(".cursor/cli-config.json")), &hasCfg);
    if (!cliFound && !hasCfg) return {};

    const QStringList efforts = {QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high")};
    QVariantList models;
    QSet<QString> seen;
    auto push = [&models, &seen, &efforts](const QString &id, const QString &label) {
        const QString cleanId = id.trimmed();
        if (cleanId.isEmpty() || cleanId.compare(QLatin1String("default"), Qt::CaseInsensitive) == 0) return;
        if (seen.contains(cleanId.toLower())) return;
        seen.insert(cleanId.toLower());
        models.append(makeModelEntry(cleanId, label.trimmed().isEmpty() ? cleanId : label.trimmed(),
                                     efforts, QStringLiteral("medium"), kDefaultContextWindow));
    };

    QString defaultModel;
    const QJsonValue modelVal = root.value(QStringLiteral("model"));
    if (modelVal.isObject()) {
        const QJsonObject mo = modelVal.toObject();
        defaultModel = mo.value(QStringLiteral("modelId")).toString().trimmed();
        push(defaultModel, mo.value(QStringLiteral("displayName")).toString());
    } else if (modelVal.isString()) {
        defaultModel = modelVal.toString().trimmed();
        push(defaultModel, QString());
    }
    if (const QString selId = root.value(QStringLiteral("selectedModel")).toObject().value(QStringLiteral("modelId")).toString().trimmed();
        !selId.isEmpty()) {
        if (defaultModel.isEmpty()) defaultModel = selId;
        push(selId, QString());
    }
    const QJsonObject paramsObj = root.value(QStringLiteral("modelParameters")).toObject();
    for (auto it = paramsObj.constBegin(); it != paramsObj.constEnd(); ++it) push(it.key(), QString());
    for (const QJsonValue &hv : root.value(QStringLiteral("modelSelectionHistory")).toArray()) {
        if (hv.isObject()) {
            push(hv.toObject().value(QStringLiteral("modelId")).toString(),
                 hv.toObject().value(QStringLiteral("displayName")).toString());
        } else {
            push(hv.toString(), QString());
        }
    }
    if (models.isEmpty()) return {};

    return makeProviderEntry(QStringLiteral("cursor"), QStringLiteral("Cursor CLI"), QStringLiteral("Cursor Agent"),
                             QStringLiteral("cursor"), true, cliFound, defaultModel, QStringLiteral("medium"), models);
}

QJsonObject snapshotToJson(const AgentDiscoverySnapshot &snapshot)
{
    QJsonObject root{{QStringLiteral("version"), kCacheSchemaVersion}};
    if (!snapshot.detectedApprovalPolicy.isEmpty()) {
        root.insert(QStringLiteral("detectedApprovalPolicy"), snapshot.detectedApprovalPolicy);
    }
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
    return QDir(base).filePath(QStringLiteral("agent-discovery-cache.json"));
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
    if (!m_refreshInFlight.compare_exchange_strong(expected, true)) return;
    if (m_refreshThread.joinable()) m_refreshThread.join();

    m_loading = true;
    emit loadingChanged();

    const QString cachePath = cacheFilePath();
    const QString homeDir = QDir::homePath();
    QPointer<AgentDiscovery> self(this);

    m_refreshThread = std::thread([this, self, cachePath, homeDir]() {
        AtomicFlagGuard guard{m_refreshInFlight};
        const AgentDiscoverySnapshot snap = scanLocalHost(homeDir);
        if (!m_shuttingDown.load()) writeCacheFile(cachePath, snap);
        if (m_shuttingDown.load() || !self) return;
        QMetaObject::invokeMethod(self, [self, snap]() {
            if (!self) return;
            self->m_catalog = snap.providers;
            self->m_loading = false;
            if (!snap.detectedApprovalPolicy.isEmpty()) {
                self->m_detectedApprovalPolicy = snap.detectedApprovalPolicy;
                emit self->approvalPolicyDetected(self->m_detectedApprovalPolicy);
            }
            emit self->catalogChanged();
            emit self->loadingChanged();
        }, Qt::QueuedConnection);
    });
}

AgentDiscoverySnapshot AgentDiscovery::scanLocalHost(const QString &homeDir)
{
    const QString resolvedHome = homeDir.isEmpty() ? QDir::homePath() : homeDir;
    const QStringList searchDirs = collectSearchDirs(resolvedHome);
    AgentDiscoverySnapshot snap;
    auto maybeAppend = [&snap](QVariantMap entry) { if (!entry.isEmpty()) snap.providers.append(std::move(entry)); };
    maybeAppend(discoverCodex(resolvedHome, searchDirs, snap.detectedApprovalPolicy));
    maybeAppend(discoverClaude(resolvedHome, searchDirs, snap.detectedApprovalPolicy));
    maybeAppend(discoverAntigravity(resolvedHome, searchDirs));
    maybeAppend(discoverOpenCode(resolvedHome, searchDirs));
    maybeAppend(discoverCursor(resolvedHome, searchDirs));
    return snap;
}
