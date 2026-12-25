#pragma once

#include "app/bridge/chat_message_model.h"
#include "app/bridge/desktop_session_helpers.h"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

class ClaudeDriver;
class CodexDriver;
class ProjectStore;
class SessionStore;

/**
 * Desktop view adapter bridging pure C++20 `CodexDriver` and `ClaudeDriver`
 * background callbacks onto the Qt GUI thread via a double-buffered frame-paced
 * coalescer and an incremental `ChatMessageModel`.
 */
class DesktopSessionAdapter : public QObject {
    Q_OBJECT

public:
    explicit DesktopSessionAdapter(ProjectStore *projectStore,
                                   SessionStore *sessionStore,
                                   QObject *parent = nullptr);
    ~DesktopSessionAdapter() override;

    QString activeModel() const { return m_activeModel; }
    // Generic placeholders never surface: an unset model shows the provider display name.
    QString activeModelDisplayName() const;
    QString activeEffort() const { return m_activeEffort; }
    QStringList activeModelEfforts() const { return m_activeModelEfforts; }
    int activeContextLimitTokens() const { return m_activeContextLimitTokens; }
    int contextUsedTokens() const { return m_contextUsedTokens; }
    int contextWindowTokens() const { return m_contextWindowTokens > 0 ? m_contextWindowTokens : m_activeContextLimitTokens; }
    bool hasExactTokenUsage() const { return m_hasExactTokenUsage; }
    qint64 lastInputTokens() const { return m_lastInputTokens; }
    qint64 lastOutputTokens() const { return m_lastOutputTokens; }
    qint64 lastCachedInputTokens() const { return m_lastCachedInputTokens; }
    qint64 lastReasoningOutputTokens() const { return m_lastReasoningOutputTokens; }
    qint64 lastTotalTokens() const { return m_lastTotalTokens; }
    QString activeProvider() const { return m_activeProvider; }
    QString activeSessionId() const { return m_activeSessionId; }
    QString activeSessionTitle() const { return m_activeSessionTitle; }
    QString activeThreadId() const { return m_activeThreadId; }
    bool sessionLive() const { return m_sessionLive; }
    bool streaming() const { return m_streaming; }
    QString streamingSessionId() const { return m_streamingSessionId; }
    bool isSessionStreaming(const QString &sessionId) const;

    ChatMessageModel *messageModel() { return activeMessageModel(); }
    ChatMessageModel *activeMessageModel();
    ChatMessageModel *sessionMessageModel(const QString &sessionId);
    QVariantList messages() const;
    QString messageTextAt(int row) const;
    QString sessionMessageTextAt(const QString &sessionId, int row) const;
    QString sessionProvider(const QString &sessionId) const;
    void evictSessionModel(const QString &sessionId);

    void setRenderContext(bool darkMode, const QString &baseDir);
    void refreshMarkdownStyle();
    void setApprovalPolicy(const QString &policy);
    void setAgentCommandOverride(const QString &agentId,
                                 const QString &program,
                                 const QStringList &extraArgs);
    void restoreActiveSession();
    void setActiveModel(const QString &model);
    void setActiveEffort(const QString &effort);
    void applyModelConfig(const QString &providerId,
                          const QString &modelId,
                          const QString &modelLabel,
                          const QString &effort,
                          const QStringList &efforts,
                          int contextLimitTokens);
    bool selectSession(const QString &sessionId);
    QString startNewTask(const QString &projectId = QString(),
                         const QString &provider = QString(),
                         const QString &worktreeName = QString(),
                         const QString &worktreePath = QString());
    // Arms an unsaved draft chat: clears the active session without creating a
    // registry entry; the session is materialized by the first sendUserMessage.
    Q_INVOKABLE void prepareDraftChat(const QString &projectId = QString(),
                                      const QString &provider = QString());
    void sendUserMessage(const QString &prompt);
    void sendUserMessageToSession(const QString &sessionId, const QString &prompt);
    void stopStreaming();
    void stopStreamingForSession(const QString &sessionId);

    // Inject raw NDJSON frames through the active provider driver for headless tests.
    void injectSyntheticStreamTurnForTesting(const QString &prompt, const QString &ndjsonLines);

signals:
    void modelChanged();
    void sessionChanged();
    void streamingChanged();
    void messagesChanged();
    void streamMetricsChanged();
    // Emitted when a draft chat's first prompt materializes its registry session.
    void draftSessionMaterialized(const QString &sessionId, const QString &title);
    void tokenUsageUpdated(qint64 inputTokens,
                           qint64 outputTokens,
                           qint64 cachedInputTokens,
                           qint64 reasoningOutputTokens,
                           qint64 totalTokens,
                           qint64 modelContextWindow);

private:
    void wireCodexDriver();
    void wireClaudeDriver();
    void beginAssistantTurn(const QString &prompt,
                            const QString &cwd,
                            const QString &provider,
                            const QString &traceLabel,
                            bool persistUser);
    void finishStreamingTurn(const QString &errorDetail,
                             bool forceErrorKind = false,
                             const QString &traceIcon = QString(),
                             const QString &traceText = QString());
    bool isProviderActive(QLatin1String provider) const;
    bool isStreamingProvider(QLatin1String provider) const;
    bool isGenericModelName(const QString &model) const;
    void stopInactiveDriver(const QString &nextProvider);
    ChatMessageModel *streamingMessageModel();
    QString workingDirForSession(const QString &sessionId) const;
    void onDriverTrace(const std::string &icon, const std::string &text, const std::string &dur);
    void onDriverThreadReady(QLatin1String provider, const std::string &threadId, const std::string &modelName);
    void onDriverDelta(const std::string &delta);
    void onDriverReasoning(const std::string &delta);
    void onDriverToolMap(const QVariantMap &toolMap);
    void onDriverNoticeMap(const QVariantMap &noticeMap);
    void onDriverTokenUsage(QLatin1String provider,
                            std::int64_t inTok, std::int64_t outTok, std::int64_t cachedTok,
                            std::int64_t reasonTok, std::int64_t totalTok, std::int64_t winTok);
    void onDriverProcessStopped(QLatin1String provider);

    void scheduleStreamFlushFromWorker();
    void armStreamFlushTimer();
    void flushPendingStream(bool forceAll);
    void clearPendingStream();
    void resetTokenUsage();
    void startLiveElapsedTicker();
    void stopLiveElapsedTicker();
    QString activeWorkingDir() const;
    void persistEvent(const QString &sessionId, const QVariantMap &event);
    bool isActiveStreamingTurn() const;
    void finalizeAssistantTurn(const QString &errorMessage,
                               bool forceErrorKind = false,
                               const QString &traceIcon = QString(),
                               const QString &traceText = QString(),
                               bool pruneIfEmpty = false);

    ProjectStore *m_projectStore = nullptr;
    SessionStore *m_sessionStore = nullptr;
    std::unique_ptr<CodexDriver> m_codex;
    std::unique_ptr<ClaudeDriver> m_claude;
    ChatMessageModel m_draftModel;
    QHash<QString, ChatMessageModel *> m_sessionModels;
    QHash<QString, QString> m_sessionThreads;
    QHash<QString, QString> m_sessionProviders;
    bool m_darkMode = false;
    QString m_baseDir;

    QString m_activeModel;
    QString m_activeModelDisplayName;
    QString m_activeEffort = QStringLiteral("high");
    QStringList m_activeModelEfforts{QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high")};
    int m_activeContextLimitTokens = 200000;
    int m_contextUsedTokens = 0;
    int m_contextWindowTokens = 0;
    bool m_hasExactTokenUsage = false;
    qint64 m_lastInputTokens = 0;
    qint64 m_lastOutputTokens = 0;
    qint64 m_lastCachedInputTokens = 0;
    qint64 m_lastReasoningOutputTokens = 0;
    qint64 m_lastTotalTokens = 0;
    QString m_activeProvider = QStringLiteral("codex");
    QString m_activeSessionId;
    QString m_activeSessionTitle;
    QString m_activeThreadId;
    QString m_activeWorktreePath;
    QString m_draftProjectId;
    QString m_streamingSessionId;
    QString m_streamingProvider;
    quint64 m_turnGeneration = 0;
    quint64 m_streamingGeneration = 0;
    bool m_sessionLive = false;
    bool m_streaming = false;
    QElapsedTimer m_turnTimer;
    QElapsedTimer m_heavyTailTimer;

    // Double-buffered worker -> GUI stream batching (prevents per-token GUI queue flooding).
    std::mutex m_pendingMutex;
    QString m_pendingDelta;
    QString m_pendingReasoning;
    QVariantList m_pendingTools;
    QVariantList m_pendingNotices;
    QString m_pendingTraceIcon;
    QString m_pendingTraceText;
    QString m_pendingTraceDuration;
    bool m_hasPendingTrace = false;
    std::atomic<bool> m_flushWakePosted{false};

    QTimer m_streamFlushTimer;
    QTimer m_tailCatchupTimer;
    QTimer m_elapsedTicker;
};
