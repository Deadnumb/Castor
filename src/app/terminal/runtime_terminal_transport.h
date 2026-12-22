#pragma once

#include "platform/ipc/local_ipc.h"

#include <QByteArray>
#include <QObject>
#include <QString>

#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

/**
 * Thin remote terminal transport between a terminal pane and castor-runtime.
 *
 * One worker thread owns the client pipe and performs all request/response
 * exchanges (attach-or-create handshake, terminal.detach, session.kill), while
 * hot paths bypass the queue: TerminalInput/TerminalResize frames are written
 * directly from the caller thread against the full-duplex pipe, and received
 * TerminalOutput frames are handed to the output callback on the worker thread
 * (the terminal buffer itself is thread-safe under its internal lock).
 *
 * detach() unbinds the pane without touching the remote ConPTY, which keeps
 * running and accumulating rolling replay output inside castor-runtime;
 * stopAndKill() is reserved for explicit tab close or restart.
 */
class RuntimeTerminalTransport : public QObject {
    Q_OBJECT

public:
    using OutputCallback = std::function<void(const std::uint8_t *data, std::size_t len)>;

    explicit RuntimeTerminalTransport(QObject *parent = nullptr);
    ~RuntimeTerminalTransport() override;

    void setOutputCallback(OutputCallback callback);

    // Asynchronous attach-or-create; resolved via attached() / attachFailed().
    void attachOrCreate(const std::string &sessionId,
                        const std::string &title,
                        const std::string &cwd,
                        int cols,
                        int rows,
                        const std::string &command);

    bool isActive() const noexcept { return m_active.load(std::memory_order_acquire); }
    std::uint32_t streamId() const noexcept { return m_streamId.load(std::memory_order_acquire); }
    const std::string &boundSessionId() const noexcept { return m_boundSessionId; }

public slots:
    void writeInput(const QByteArray &bytes);
    void resize(int cols, int rows);
    void detach();
    void stopAndKill();

signals:
    void attached(QString runtimeSessionId, int streamId, int cols, int rows);
    void attachFailed(QString reason);

private:
    enum class WorkerCommand {
        Detach,      // terminal.detach RPC, then close the pipe; remote PTY keeps running
        KillAndQuit, // session.kill RPC, then close the pipe
        Quit,
    };
    struct WorkerTask {
        WorkerCommand kind = WorkerCommand::Quit;
    };

    void runWorker(std::string sessionId, std::string title, std::string cwd,
                   int cols, int rows, std::string command);
    bool handshakeAttachOrAttachOrCreate(castor::ipc::LocalIpcClient &client,
                                         std::string &sessionId,
                                         const std::string &title,
                                         const std::string &cwd,
                                         int cols,
                                         int rows,
                                         const std::string &command,
                                         std::uint32_t &streamIdOut,
                                         int &colsOut,
                                         int &rowsOut,
                                         std::string &errorOut);
    void pushTask(WorkerTask task);

    OutputCallback m_output;
    std::string m_boundSessionId;

    std::mutex m_mutex;
    std::deque<WorkerTask> m_queue;
    std::thread m_worker;

    // Serializes wire writes between caller threads and the worker's RPC path;
    // the client pointer is stable from worker handshake until destructor join.
    std::mutex m_sendMutex;
    std::unique_ptr<castor::ipc::LocalIpcClient> m_client;
    std::atomic<bool> m_linkReady{false};
    std::atomic<bool> m_active{false};
    std::atomic<bool> m_quitRequested{false};
    std::atomic<std::uint32_t> m_streamId{0};
};
