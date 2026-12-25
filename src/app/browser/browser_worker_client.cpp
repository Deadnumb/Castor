#include "app/browser/browser_worker_client.h"

#include "core/protocol/protocol_v2.h"
#include "platform/ipc/local_ipc.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QStandardPaths>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>

namespace castor::app {
namespace {

namespace pb = castor::browser::pb;

constexpr int kConnectTimeoutMs = 15000;
constexpr int kConnectRetryMs = 35;
constexpr std::uint32_t kRecvSliceMs = 8;

castor::protocol::Frame envelopeToFrame(castor::protocol::FrameType type,
                                        const pb::BrowserEnvelope &env)
{
    castor::protocol::Frame f;
    f.type = type;
    f.flags = castor::browser::kFlagProtobuf;
    f.streamId = 0;
    const std::size_t bytes = static_cast<std::size_t>(env.ByteSizeLong());
    f.payload.resize(bytes);
    if (bytes > 0) {
        static_cast<void>(env.SerializeWithCachedSizesToArray(f.payload.data()));
    }
    return f;
}

BrowserTabState stateFromProto(const pb::TabInfo &tab)
{
    BrowserTabState st;
    st.url = QString::fromStdString(tab.url());
    st.title = QString::fromStdString(tab.title());
    st.loading = (tab.load_state() == pb::TAB_LOAD_STATE_LOADING);
    st.failed = (tab.load_state() == pb::TAB_LOAD_STATE_FAILED);
    st.canGoBack = tab.can_go_back();
    st.canGoForward = tab.can_go_forward();
    return st;
}

} // namespace

BrowserWorkerClient &BrowserWorkerClient::instance()
{
    static BrowserWorkerClient s_instance;
    return s_instance;
}

BrowserWorkerClient::BrowserWorkerClient(QObject *parent)
    : QObject(parent)
{
}

BrowserWorkerClient::~BrowserWorkerClient()
{
    shutdown();
}

void BrowserWorkerClient::setDataDir(const QString &dataDir)
{
    m_dataDir = dataDir;
}

QString BrowserWorkerClient::effectiveDataDir() const
{
    if (!m_dataDir.isEmpty()) return m_dataDir;
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
}

QString BrowserWorkerClient::resolveWorkerExecutable() const
{
    const QString appDir = QCoreApplication::applicationDirPath();
    for (const QString &name : {QStringLiteral("castor-browser-worker.exe"),
                                QStringLiteral("castor-browser-worker")}) {
        const QString candidate = QDir(appDir).filePath(name);
        if (QFileInfo::exists(candidate) && QFileInfo(candidate).isFile()) {
            return candidate;
        }
    }
    return QString();
}

void BrowserWorkerClient::shutdown()
{
    if (m_ioRunning.load(std::memory_order_acquire)) {
        pb::BrowserEnvelope env = castor::browser::makeEnvelope();
        env.set_request_id(m_nextRequestId.fetch_add(1, std::memory_order_relaxed));
        env.mutable_shutdown()->set_timeout_ms(1200);
        enqueueEnvelope(env);
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }
    stopIoThread();
    if (m_process) {
        if (m_process->state() != QProcess::NotRunning) {
            if (!m_process->waitForFinished(1200)) {
                m_process->kill();
                m_process->waitForFinished(400);
            }
        }
        m_process.reset();
    }
    m_processExited.store(true, std::memory_order_release);
}

void BrowserWorkerClient::stopIoThread()
{
    m_stopRequested.store(true, std::memory_order_release);
    if (m_ioThread.joinable()) {
        m_ioThread.join();
    }
    m_ioRunning.store(false, std::memory_order_release);
    m_engineReady.store(false, std::memory_order_release);
}

bool BrowserWorkerClient::ensureWorkerRunning(QString &errorOut)
{
    if (m_ioRunning.load(std::memory_order_acquire)
        && !m_processExited.load(std::memory_order_acquire)) {
        return true;
    }

    stopIoThread();
    if (m_process && m_process->state() != QProcess::NotRunning) {
        m_process->kill();
        m_process->waitForFinished(400);
    }
    m_process.reset();

    const QString exe = resolveWorkerExecutable();
    if (exe.isEmpty()) {
        errorOut = QStringLiteral("未找到内置浏览器进程 (castor-browser-worker)");
        return false;
    }

    const QString dataDir = effectiveDataDir();
    QDir().mkpath(dataDir);
    const qint64 pid = QCoreApplication::applicationPid();
    const QString instanceName = QStringLiteral("b%1_%2").arg(pid).arg(++m_spawnSeq);
    const std::string endpoint =
        castor::protocol::defaultLocalIpcEndpoint(("browser-" + instanceName).toUtf8().toStdString());

    auto proc = std::make_unique<QProcess>();
    proc->setProgram(exe);
    proc->setWorkingDirectory(QFileInfo(exe).absolutePath());
    proc->setArguments({
        QStringLiteral("--instance"), instanceName,
        QStringLiteral("--endpoint"), QString::fromStdString(endpoint),
        QStringLiteral("--data-dir"), dataDir,
        QStringLiteral("--parent-pid"), QString::number(pid),
        QStringLiteral("--no-shared-textures"),
        QStringLiteral("--no-cdp"),
        QStringLiteral("--idle-grace-ms"), QStringLiteral("15000"),
        QStringLiteral("--frame-rate"), QStringLiteral("60"),
    });
    proc->setProcessChannelMode(QProcess::ForwardedErrorChannel);
    connect(proc.get(), &QProcess::finished, this, [this](int, QProcess::ExitStatus) {
        m_processExited.store(true, std::memory_order_release);
    });

    m_processExited.store(false, std::memory_order_release);
    proc->start();
    if (!proc->waitForStarted(4000)) {
        m_processExited.store(true, std::memory_order_release);
        errorOut = QStringLiteral("内置浏览器进程启动失败: ") + proc->errorString();
        return false;
    }

    m_process = std::move(proc);
    m_stopRequested.store(false, std::memory_order_release);
    m_engineReady.store(false, std::memory_order_release);
    m_ioRunning.store(true, std::memory_order_release);
    m_ioThread = std::thread([this, endpoint]() { runIoLoop(endpoint); });
    return true;
}

std::uint64_t BrowserWorkerClient::openTab(BrowserTabSink *sink,
                                           const QString &url,
                                           std::uint32_t width,
                                           std::uint32_t height,
                                           double deviceScaleFactor)
{
    if (!sink || !sink->receiverObject()) return 0;
    const std::uint64_t localId = m_nextLocalId++;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_sinksByLocal.emplace(localId, SinkEntry{sink, QPointer<QObject>(sink->receiverObject()), 0});
        m_pendingCreates.push_back(PendingCreate{
            localId,
            url.toUtf8().toStdString(),
            std::max<std::uint32_t>(64, width),
            std::max<std::uint32_t>(64, height),
            deviceScaleFactor > 0.0 ? deviceScaleFactor : 1.0,
        });
    }

    QString err;
    if (!ensureWorkerRunning(err)) {
        QPointer<QObject> guard(sink->receiverObject());
        QMetaObject::invokeMethod(guard, [guard, sink, err]() {
            if (guard) sink->onWorkerStatus(false, err);
        }, Qt::QueuedConnection);
    } else if (m_engineReady.load(std::memory_order_acquire)) {
        QPointer<QObject> guard(sink->receiverObject());
        QMetaObject::invokeMethod(guard, [guard, sink]() {
            if (guard) sink->onWorkerStatus(true, QString());
        }, Qt::QueuedConnection);
    }
    return localId;
}

void BrowserWorkerClient::detachTab(std::uint64_t localId, std::uint32_t remoteTabId)
{
    std::uint32_t tabToClose = remoteTabId;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_sinksByLocal.find(localId);
        if (it != m_sinksByLocal.end()) {
            if (tabToClose == 0) tabToClose = it->second.remoteTabId;
            m_sinksByLocal.erase(it);
        }
        if (tabToClose != 0) {
            m_localByRemote.erase(tabToClose);
        }
        for (auto qit = m_pendingCreates.begin(); qit != m_pendingCreates.end();) {
            if (qit->localId == localId) qit = m_pendingCreates.erase(qit);
            else ++qit;
        }
    }
    if (tabToClose != 0 && m_ioRunning.load(std::memory_order_acquire)) {
        pb::BrowserEnvelope env = castor::browser::makeEnvelope();
        env.set_request_id(m_nextRequestId.fetch_add(1, std::memory_order_relaxed));
        env.mutable_close_tab()->set_tab_id(tabToClose);
        enqueueEnvelope(env);
    }
}

void BrowserWorkerClient::navigateTab(std::uint32_t tabId, const QString &url)
{
    if (tabId == 0 || !m_ioRunning.load(std::memory_order_acquire)) return;
    pb::BrowserEnvelope env = castor::browser::makeEnvelope();
    env.set_request_id(m_nextRequestId.fetch_add(1, std::memory_order_relaxed));
    auto *req = env.mutable_navigate();
    req->set_tab_id(tabId);
    req->set_url(url.toUtf8().toStdString());
    enqueueEnvelope(env);
}

void BrowserWorkerClient::resizeTab(std::uint32_t tabId,
                                    std::uint32_t width,
                                    std::uint32_t height,
                                    double deviceScaleFactor)
{
    if (tabId == 0 || !m_ioRunning.load(std::memory_order_acquire)) return;
    pb::BrowserEnvelope env = castor::browser::makeEnvelope();
    env.set_request_id(m_nextRequestId.fetch_add(1, std::memory_order_relaxed));
    auto *req = env.mutable_resize();
    req->set_tab_id(tabId);
    req->set_width(std::max<std::uint32_t>(64, width));
    req->set_height(std::max<std::uint32_t>(64, height));
    req->set_device_scale_factor(deviceScaleFactor > 0.0 ? deviceScaleFactor : 1.0);
    enqueueEnvelope(env);
}

void BrowserWorkerClient::sendInput(const pb::InputEvent &input)
{
    if (input.tab_id() == 0 || !m_ioRunning.load(std::memory_order_acquire)) return;
    pb::BrowserEnvelope env = castor::browser::makeEnvelope();
    *env.mutable_input() = input;
    const bool isMove = input.has_mouse_event()
        && input.mouse_event().type() == pb::MOUSE_EVENT_TYPE_MOVED;
    enqueueEnvelope(env, isMove, isMove ? input.tab_id() : 0);
}

void BrowserWorkerClient::enqueueEnvelope(const pb::BrowserEnvelope &env,
                                          bool isMouseMove,
                                          std::uint32_t mouseMoveTabId)
{
    OutboundItem item{
        envelopeToFrame(castor::protocol::FrameType::RpcRequest, env),
        isMouseMove,
        mouseMoveTabId,
    };
    std::lock_guard<std::mutex> lock(m_mutex);
    if (isMouseMove && !m_outbound.empty()
        && m_outbound.back().isMouseMove
        && m_outbound.back().mouseMoveTabId == mouseMoveTabId) {
        m_outbound.back() = std::move(item);
        return;
    }
    m_outbound.push_back(std::move(item));
}

void BrowserWorkerClient::notifyAllSinksStatus(bool ready, const QString &errorText)
{
    std::vector<std::pair<BrowserTabSink *, QPointer<QObject>>> targets;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        targets.reserve(m_sinksByLocal.size());
        for (const auto &[_, entry] : m_sinksByLocal) {
            if (entry.sink && entry.guard) targets.emplace_back(entry.sink, entry.guard);
        }
    }
    for (const auto &[sink, guard] : targets) {
        QMetaObject::invokeMethod(guard, [guard, sink, ready, errorText]() {
            if (guard) sink->onWorkerStatus(ready, errorText);
        }, Qt::QueuedConnection);
    }
}

void BrowserWorkerClient::runIoLoop(std::string endpoint)
{
    castor::ipc::PipeEndpointConfig cfg;
    cfg.pipePath = std::move(endpoint);
    cfg.connectTimeoutMs = 250;
    auto client = castor::ipc::createLocalIpcClient(cfg);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kConnectTimeoutMs);
    bool connected = false;
    std::string err;
    while (!m_stopRequested.load(std::memory_order_acquire)
           && !m_processExited.load(std::memory_order_acquire)
           && std::chrono::steady_clock::now() < deadline) {
        if (client->connect(err)) {
            connected = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(kConnectRetryMs));
    }

    if (!connected || !client->hello("castor-shell", err, 5000)) {
        m_ioRunning.store(false, std::memory_order_release);
        if (!m_stopRequested.load(std::memory_order_acquire)) {
            notifyAllSinksStatus(false, QStringLiteral("无法连接内置浏览器进程: ") + QString::fromStdString(err));
        }
        return;
    }

    while (!m_stopRequested.load(std::memory_order_acquire)) {
        std::deque<OutboundItem> batch;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_engineReady.load(std::memory_order_acquire)) {
                while (!m_pendingCreates.empty()) {
                    const PendingCreate pc = std::move(m_pendingCreates.front());
                    m_pendingCreates.pop_front();
                    if (m_sinksByLocal.find(pc.localId) == m_sinksByLocal.end()) continue;
                    const std::uint64_t reqId = m_nextRequestId.fetch_add(1, std::memory_order_relaxed);
                    m_createReqToLocal[reqId] = pc.localId;
                    pb::BrowserEnvelope env = castor::browser::makeEnvelope();
                    env.set_request_id(reqId);
                    auto *req = env.mutable_create_tab();
                    req->set_url(pc.url);
                    req->set_width(pc.width);
                    req->set_height(pc.height);
                    req->set_device_scale_factor(pc.dpr);
                    m_outbound.push_back(OutboundItem{
                        envelopeToFrame(castor::protocol::FrameType::RpcRequest, env), false, 0});
                }
            }
            batch.swap(m_outbound);
        }

        for (const OutboundItem &item : batch) {
            std::string sendErr;
            if (!client->sendFrame(item.frame, sendErr, 2000)) {
                m_stopRequested.store(true, std::memory_order_release);
                break;
            }
        }
        if (m_stopRequested.load(std::memory_order_acquire)) break;

        bool timedOut = false;
        std::string recvErr;
        const auto frame = client->recvFrame(kRecvSliceMs, timedOut, recvErr);
        if (!frame.has_value()) {
            if (timedOut) continue;
            break;
        }
        if (frame->type == castor::protocol::FrameType::Ping) {
            castor::protocol::Frame pong;
            pong.type = castor::protocol::FrameType::Pong;
            pong.streamId = frame->streamId;
            std::string ignored;
            (void)client->sendFrame(pong, ignored, 1000);
            continue;
        }
        pb::BrowserEnvelope env;
        if (castor::browser::decodeEnvelope(*frame, env)) {
            handleIncomingEnvelope(env);
            if (env.body_case() == pb::BrowserEnvelope::kWorkerExiting) break;
        }
    }

    client->disconnect();
    m_engineReady.store(false, std::memory_order_release);
    m_ioRunning.store(false, std::memory_order_release);
}

void BrowserWorkerClient::handleIncomingEnvelope(const pb::BrowserEnvelope &env)
{
    switch (env.body_case()) {
    case pb::BrowserEnvelope::kWorkerHello: {
        const auto st = env.worker_hello().state();
        if (st == pb::WORKER_STATE_ACTIVE || st == pb::WORKER_STATE_IDLE) {
            m_engineReady.store(true, std::memory_order_release);
            notifyAllSinksStatus(true, QString());
        }
        break;
    }
    case pb::BrowserEnvelope::kWorkerStateChanged: {
        const auto st = env.worker_state_changed().state();
        if (st == pb::WORKER_STATE_ACTIVE || st == pb::WORKER_STATE_IDLE) {
            if (!m_engineReady.exchange(true, std::memory_order_acq_rel)) {
                notifyAllSinksStatus(true, QString());
            }
        } else if (st == pb::WORKER_STATE_EXITING) {
            m_engineReady.store(false, std::memory_order_release);
        }
        break;
    }
    case pb::BrowserEnvelope::kCreateTabResponse: {
        const auto &tab = env.create_tab_response().tab();
        const std::uint32_t tabId = tab.tab_id();
        BrowserTabSink *sink = nullptr;
        QPointer<QObject> guard;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto reqIt = m_createReqToLocal.find(env.request_id());
            if (reqIt != m_createReqToLocal.end()) {
                const std::uint64_t localId = reqIt->second;
                m_createReqToLocal.erase(reqIt);
                auto sinkIt = m_sinksByLocal.find(localId);
                if (sinkIt != m_sinksByLocal.end()) {
                    sinkIt->second.remoteTabId = tabId;
                    m_localByRemote[tabId] = localId;
                    sink = sinkIt->second.sink;
                    guard = sinkIt->second.guard;
                }
            }
        }
        if (sink && guard) {
            const BrowserTabState st = stateFromProto(tab);
            QMetaObject::invokeMethod(guard, [guard, sink, tabId, st]() {
                if (!guard) return;
                sink->onTabAssigned(tabId);
                sink->onTabStateChanged(st);
            }, Qt::QueuedConnection);
        }
        break;
    }
    case pb::BrowserEnvelope::kTabChanged: {
        const auto &tab = env.tab_changed().tab();
        BrowserTabSink *sink = nullptr;
        QPointer<QObject> guard;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto it = m_localByRemote.find(tab.tab_id());
            if (it != m_localByRemote.end()) {
                const auto sIt = m_sinksByLocal.find(it->second);
                if (sIt != m_sinksByLocal.end()) {
                    sink = sIt->second.sink;
                    guard = sIt->second.guard;
                }
            }
        }
        if (sink && guard) {
            const BrowserTabState st = stateFromProto(tab);
            QMetaObject::invokeMethod(guard, [guard, sink, st]() {
                if (guard) sink->onTabStateChanged(st);
            }, Qt::QueuedConnection);
        }
        break;
    }
    case pb::BrowserEnvelope::kTabClosed: {
        const std::uint32_t tabId = env.tab_closed().tab_id();
        BrowserTabSink *sink = nullptr;
        QPointer<QObject> guard;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto it = m_localByRemote.find(tabId);
            if (it != m_localByRemote.end()) {
                const auto sIt = m_sinksByLocal.find(it->second);
                if (sIt != m_sinksByLocal.end()) {
                    sIt->second.remoteTabId = 0;
                    sink = sIt->second.sink;
                    guard = sIt->second.guard;
                }
                m_localByRemote.erase(it);
            }
        }
        if (sink && guard) {
            QMetaObject::invokeMethod(guard, [guard, sink]() {
                if (guard) sink->onTabClosedByWorker();
            }, Qt::QueuedConnection);
        }
        break;
    }
    case pb::BrowserEnvelope::kFrameReady: {
        const auto &fd = env.frame_ready().frame();
        BrowserTabSink *sink = nullptr;
        QPointer<QObject> guard;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto it = m_localByRemote.find(fd.tab_id());
            if (it != m_localByRemote.end()) {
                const auto sIt = m_sinksByLocal.find(it->second);
                if (sIt != m_sinksByLocal.end()) {
                    sink = sIt->second.sink;
                    guard = sIt->second.guard;
                }
            }
        }
        if (!sink || !guard) break;

        BrowserFramePayload payload;
        payload.isPopup = (fd.surface() == pb::PAINT_SURFACE_POPUP);
        payload.x = fd.x();
        payload.y = fd.y();
        if (payload.isPopup && (fd.path() == pb::FRAME_PATH_UNSPECIFIED || fd.width() == 0 || fd.height() == 0)) {
            payload.cleared = true;
            sink->onTabFrameFromIo(std::move(payload));
            break;
        }
        if (fd.path() == pb::FRAME_PATH_CPU_READBACK && fd.width() > 0 && fd.height() > 0) {
            const std::size_t expected = static_cast<std::size_t>(fd.width()) * fd.height() * 4u;
            if (fd.cpu_pixels().size() >= expected) {
                QImage img(static_cast<int>(fd.width()),
                           static_cast<int>(fd.height()),
                           QImage::Format_ARGB32_Premultiplied);
                if (!img.isNull() && static_cast<std::size_t>(img.sizeInBytes()) >= expected) {
                    std::memcpy(img.bits(), fd.cpu_pixels().data(), expected);
                    payload.image = std::move(img);
                    sink->onTabFrameFromIo(std::move(payload));
                }
            }
        }
        break;
    }
    case pb::BrowserEnvelope::kError: {
        BrowserTabSink *sink = nullptr;
        QPointer<QObject> guard;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto reqIt = m_createReqToLocal.find(env.request_id());
            if (reqIt != m_createReqToLocal.end()) {
                const auto sIt = m_sinksByLocal.find(reqIt->second);
                m_createReqToLocal.erase(reqIt);
                if (sIt != m_sinksByLocal.end()) {
                    sink = sIt->second.sink;
                    guard = sIt->second.guard;
                }
            }
        }
        if (sink && guard) {
            const QString msg = QString::fromStdString(env.error().message());
            QMetaObject::invokeMethod(guard, [guard, sink, msg]() {
                if (guard) sink->onWorkerStatus(false, msg);
            }, Qt::QueuedConnection);
        }
        break;
    }
    default:
        break;
    }
}

} // namespace castor::app
