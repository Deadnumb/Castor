#include "core/text/markdown_style.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QStandardPaths>

namespace castor::text {

namespace {

struct RegistryState {
    QMutex mutex;
    bool loaded = false;
    QString dataDir;
    castor::json::MarkdownStyleDoc baseDoc;
    castor::json::MarkdownStyleDoc activeDoc;
};

RegistryState &registryState()
{
    static RegistryState state;
    return state;
}

QString resolveDataDirPath(const QString &explicitDir)
{
    if (!explicitDir.trimmed().isEmpty()) {
        return QDir::cleanPath(explicitDir);
    }
    const QByteArray envDir = qgetenv("CASTOR_DATA_DIR");
    if (!envDir.isEmpty()) {
        return QDir::cleanPath(QString::fromUtf8(envDir));
    }
    const QString stdDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return stdDir.isEmpty() ? QDir::currentPath() : QDir::cleanPath(stdDir);
}

QString userConfigFilePath(const QString &dataDir)
{
    return QDir(resolveDataDirPath(dataDir)).filePath(QStringLiteral("markdown-style.json"));
}

QByteArray readFirstAvailableBytes(const QStringList &paths)
{
    for (const QString &path : paths) {
        QFile f(path);
        if (f.exists() && f.open(QIODevice::ReadOnly)) {
            return f.readAll();
        }
    }
    return {};
}

bool loadBaseDocLocked(RegistryState &state)
{
    const QByteArray raw = readFirstAvailableBytes({
        QStringLiteral(":/themes/markdown-style.json"),
        QDir::current().filePath(QStringLiteral("resources/themes/markdown-style.json")),
    });
    if (raw.isEmpty()) {
        return false;
    }
    castor::json::MarkdownStyleDoc parsed;
    const auto res = castor::json::decodeMarkdownStyleJson(
        std::string_view(raw.constData(), static_cast<std::size_t>(raw.size())), parsed);
    if (!res.ok) {
        return false;
    }
    state.baseDoc = std::move(parsed);
    return true;
}

void reloadLocked(RegistryState &state)
{
    if (!state.loaded) {
        loadBaseDocLocked(state);
        state.loaded = true;
    }
    state.activeDoc = state.baseDoc;
    state.activeDoc.typography = castor::json::resolveMarkdownTypography(state.activeDoc, nullptr);

    const QString overridePath = userConfigFilePath(state.dataDir);
    QFile f(overridePath);
    if (f.exists() && f.open(QIODevice::ReadOnly)) {
        const QByteArray bytes = f.readAll();
        castor::json::MarkdownStyleOverrideDoc patch;
        const auto res = castor::json::decodeMarkdownStyleOverrideJson(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())), patch);
        if (res.ok) {
            castor::json::applyMarkdownStyleOverride(state.activeDoc, patch);
        }
    }
}

MarkdownRenderStyle buildRenderStyle(const castor::json::MarkdownStyleDoc &doc, bool dark)
{
    const castor::json::MarkdownPaletteDoc &p = dark ? doc.palettes.dark : doc.palettes.light;
    const auto qs = [](const std::string &s) { return QString::fromUtf8(s.data(), static_cast<int>(s.size())); };

    MarkdownRenderStyle out;
    out.heading = qs(p.heading);
    out.body = qs(p.body);
    out.quote = qs(p.quote);
    out.strong = qs(p.strong);
    out.italic = p.italic.empty() ? out.body : qs(p.italic);
    out.codeBg = qs(p.codeBg);
    out.codeFg = qs(p.codeFg);
    out.link = qs(p.link);
    out.border = qs(p.border);
    out.borderSoft = qs(p.borderSoft);
    out.borderStrong = qs(p.borderStrong);
    out.tableHeaderBg = qs(p.tableHeaderBg);
    out.marker = qs(p.marker);
    out.nestedMarker = qs(p.nestedMarker);
    out.taskChecked = qs(p.taskChecked);
    out.taskUnchecked = qs(p.taskUnchecked);
    out.syntax = SyntaxPalette{
        qs(p.syntax.text),
        qs(p.syntax.keyword),
        qs(p.syntax.type),
        qs(p.syntax.string),
        qs(p.syntax.number),
        qs(p.syntax.comment),
        qs(p.syntax.function),
        qs(p.syntax.op),
        qs(p.syntax.property),
        qs(p.syntax.constant),
        qs(p.syntax.punctuation),
    };
    out.typography = doc.typography;
    return out;
}

} // namespace

void MarkdownStyleRegistry::setDataDir(const QString &dataDir)
{
    RegistryState &state = registryState();
    QMutexLocker lock(&state.mutex);
    state.dataDir = resolveDataDirPath(dataDir);
    reloadLocked(state);
}

QString MarkdownStyleRegistry::configPath()
{
    RegistryState &state = registryState();
    QMutexLocker lock(&state.mutex);
    return userConfigFilePath(state.dataDir);
}

bool MarkdownStyleRegistry::reload()
{
    RegistryState &state = registryState();
    QMutexLocker lock(&state.mutex);
    reloadLocked(state);
    return true;
}

bool MarkdownStyleRegistry::setPreset(const QString &preset)
{
    const QString norm = preset.trimmed().toLower();
    if (norm != QLatin1String("compact")
        && norm != QLatin1String("standard")
        && norm != QLatin1String("relaxed")) {
        return false;
    }

    RegistryState &state = registryState();
    QMutexLocker lock(&state.mutex);
    if (!state.loaded) {
        reloadLocked(state);
    }

    const QString path = userConfigFilePath(state.dataDir);
    castor::json::MarkdownStyleOverrideDoc patch;
    QFile existing(path);
    if (existing.exists() && existing.open(QIODevice::ReadOnly)) {
        const QByteArray bytes = existing.readAll();
        castor::json::decodeMarkdownStyleOverrideJson(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())), patch);
    }
    patch.version = 1;
    patch.preset = norm.toStdString();

    const std::string encoded = castor::json::encodeMarkdownStyleOverrideJson(patch, true);
    if (encoded.empty()) {
        return false;
    }

    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile out(path);
    if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        out.write(encoded.data(), static_cast<qint64>(encoded.size()));
        out.write("\n", 1);
        out.close();
    }

    reloadLocked(state);
    return true;
}

bool MarkdownStyleRegistry::resetUserOverride()
{
    RegistryState &state = registryState();
    QMutexLocker lock(&state.mutex);
    const QString path = userConfigFilePath(state.dataDir);
    if (QFile::exists(path)) {
        QFile::remove(path);
    }
    reloadLocked(state);
    return true;
}

QString MarkdownStyleRegistry::activePreset()
{
    RegistryState &state = registryState();
    QMutexLocker lock(&state.mutex);
    if (!state.loaded) {
        reloadLocked(state);
    }
    return QString::fromStdString(state.activeDoc.preset);
}

MarkdownRenderStyle MarkdownStyleRegistry::activeStyle(bool dark)
{
    RegistryState &state = registryState();
    QMutexLocker lock(&state.mutex);
    if (!state.loaded) {
        reloadLocked(state);
    }
    return buildRenderStyle(state.activeDoc, dark);
}

castor::json::MarkdownTypographyDoc MarkdownStyleRegistry::activeTypography()
{
    RegistryState &state = registryState();
    QMutexLocker lock(&state.mutex);
    if (!state.loaded) {
        reloadLocked(state);
    }
    return state.activeDoc.typography;
}

MarkdownStyleController::MarkdownStyleController(const QString &dataDir, QObject *parent)
    : QObject(parent), m_dataDir(resolveDataDirPath(dataDir))
{
    MarkdownStyleRegistry::setDataDir(m_dataDir);

    m_debounce.setSingleShot(true);
    m_debounce.setInterval(60);
    connect(&m_debounce, &QTimer::timeout, this, [this]() {
        refreshWatchTargets();
        reload();
    });
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, &MarkdownStyleController::scheduleReload);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, &MarkdownStyleController::scheduleReload);
    refreshWatchTargets();
}

void MarkdownStyleController::refreshWatchTargets()
{
    if (!m_watcher.files().isEmpty()) {
        m_watcher.removePaths(m_watcher.files());
    }
    if (!m_watcher.directories().isEmpty()) {
        m_watcher.removePaths(m_watcher.directories());
    }
    if (!m_dataDir.isEmpty() && QDir(m_dataDir).exists()) {
        m_watcher.addPath(m_dataDir);
    }
    const QString cfgPath = userConfigFilePath(m_dataDir);
    if (QFileInfo::exists(cfgPath)) {
        m_watcher.addPath(cfgPath);
    }
}

void MarkdownStyleController::scheduleReload()
{
    m_debounce.start();
}

QString MarkdownStyleController::preset() const { return MarkdownStyleRegistry::activePreset(); }

void MarkdownStyleController::setPreset(const QString &preset)
{
    if (preset.trimmed().toLower() == MarkdownStyleRegistry::activePreset()) {
        return;
    }
    if (MarkdownStyleRegistry::setPreset(preset)) {
        refreshWatchTargets();
        ++m_revision;
        emit styleChanged();
    }
}

QString MarkdownStyleController::configPath() const { return MarkdownStyleRegistry::configPath(); }
int MarkdownStyleController::codeLineHeightPercent() const { return MarkdownStyleRegistry::activeTypography().codeLineHeightPercent; }
qreal MarkdownStyleController::inlineCodeCornerRadius() const { return MarkdownStyleRegistry::activeTypography().inlineCodeCornerRadiusPx; }
qreal MarkdownStyleController::inlineCodePadX() const { return MarkdownStyleRegistry::activeTypography().inlineCodePadXPx; }
qreal MarkdownStyleController::inlineCodePadTop() const { return MarkdownStyleRegistry::activeTypography().inlineCodePadTopPx; }
qreal MarkdownStyleController::inlineCodePadBottom() const { return MarkdownStyleRegistry::activeTypography().inlineCodePadBottomPx; }
int MarkdownStyleController::blockSpacingDoc() const { return MarkdownStyleRegistry::activeTypography().blockSpacingDocPx; }
int MarkdownStyleController::blockSpacingChat() const { return MarkdownStyleRegistry::activeTypography().blockSpacingChatPx; }
int MarkdownStyleController::docMaxWidth() const { return MarkdownStyleRegistry::activeTypography().docMaxWidthPx; }
int MarkdownStyleController::headingWeight() const { return MarkdownStyleRegistry::activeTypography().headingWeight; }

QVariantList MarkdownStyleController::headingTopGapsDoc() const
{
    const auto arr = MarkdownStyleRegistry::activeTypography().headingTopGapDocPx;
    return QVariantList{arr[0], arr[1], arr[2], arr[3]};
}

QVariantList MarkdownStyleController::headingTopGapsChat() const
{
    const auto arr = MarkdownStyleRegistry::activeTypography().headingTopGapChatPx;
    return QVariantList{arr[0], arr[1], arr[2], arr[3]};
}

bool MarkdownStyleController::reload()
{
    MarkdownStyleRegistry::reload();
    ++m_revision;
    emit styleChanged();
    return true;
}

bool MarkdownStyleController::resetToDefaults()
{
    MarkdownStyleRegistry::resetUserOverride();
    refreshWatchTargets();
    ++m_revision;
    emit styleChanged();
    return true;
}

} // namespace castor::text
