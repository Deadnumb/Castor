#include "runtime/ipc_server.h"
#include "runtime/scheduler.h"
#include "runtime/session_registry.h"
#include "core/git/libgit2_service.h"
#include "core/protocol/protocol_v2.h"
#include "core/storage/async_writer.h"
#include "core/storage/runtime_store.h"
#include "platform/ipc/win_named_pipe.h"
#include "platform/process/win_job_object.h"

#include <git2.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#define RT_CHECK(cond)                                                          \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return false;                                                       \
        }                                                                       \
    } while (0)

namespace {

std::filesystem::path makeTempDir(const std::string &tag)
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
#ifdef _WIN32
    const auto pid = static_cast<unsigned long>(GetCurrentProcessId());
#else
    const auto pid = 0ul;
#endif
    std::filesystem::path p = std::filesystem::temp_directory_path() /
                              ("castor_rt_test_" + tag + "_" + std::to_string(pid) + "_" + std::to_string(now));
    std::error_code ec;
    std::filesystem::remove_all(p, ec);
    std::filesystem::create_directories(p, ec);
    return p;
}

std::string readAllFile(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void writeAllFile(const std::filesystem::path &path, const std::string &content)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

bool testAsyncFileWriter()
{
    const auto dir = makeTempDir("writer");
    {
        castor::core::AsyncFileWriter writer;
        std::vector<std::thread> threads;
        constexpr int kThreads = 4;
        constexpr int kPerThread = 12;

        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&writer, &dir, t]() {
                for (int i = 0; i < kPerThread; ++i) {
                    const std::string payload = "thread-" + std::to_string(t) + "-iter-" + std::to_string(i) + "\n";
                    writer.enqueue(dir / ("file_" + std::to_string(t) + "_" + std::to_string(i) + ".txt"), payload);
                    writer.enqueue(dir / "shared.txt", payload);
                }
            });
        }
        for (auto &th : threads) th.join();
        writer.flush();

        RT_CHECK(writer.failedCount() == 0);
        RT_CHECK(writer.completedCount() == static_cast<std::uint64_t>(kThreads * kPerThread * 2));

        for (int t = 0; t < kThreads; ++t) {
            for (int i = 0; i < kPerThread; ++i) {
                const std::string expected = "thread-" + std::to_string(t) + "-iter-" + std::to_string(i) + "\n";
                const std::string actual = readAllFile(dir / ("file_" + std::to_string(t) + "_" + std::to_string(i) + ".txt"));
                RT_CHECK(actual == expected);
            }
        }
        const std::string shared = readAllFile(dir / "shared.txt");
        RT_CHECK(shared.rfind("thread-", 0) == 0 && !shared.empty() && shared.back() == '\n');

        // Confirm no temp files remain after flush.
        for (const auto &entry : std::filesystem::directory_iterator(dir)) {
            const std::string name = entry.path().filename().string();
            RT_CHECK(name.find(".tmp.") == std::string::npos);
        }
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    return true;
}

bool testLibgit2Service()
{
    const auto dir = makeTempDir("git");
    const std::string repoStr = dir.string();

    castor::core::Libgit2Service git;
    RT_CHECK(!git.isGitRepo(repoStr));

    git_repository *rawRepo = nullptr;
    RT_CHECK(git_repository_init(&rawRepo, repoStr.c_str(), 0) == 0);
    git_repository_free(rawRepo);

    RT_CHECK(git.isGitRepo(repoStr));
    const auto branch0 = git.currentBranch(repoStr);
    RT_CHECK(branch0.ok && !branch0.value.empty());

    writeAllFile(dir / "hello.txt", "line1\nline2\n");
    const auto st1 = git.status(repoStr);
    RT_CHECK(st1.ok && st1.value.size() == 1);
    RT_CHECK(st1.value[0].path == "hello.txt");
    RT_CHECK(st1.value[0].untracked);

    RT_CHECK(git.stageFile(repoStr, "hello.txt").ok);
    const auto st2 = git.status(repoStr);
    RT_CHECK(st2.ok && st2.value.size() == 1);
    RT_CHECK(st2.value[0].staged);
    RT_CHECK(st2.value[0].indexStatus == "A");

    const auto commitRes = git.commit(repoStr, "Initial commit", "Test User", "test@local");
    RT_CHECK(commitRes.ok && commitRes.value.size() == 40);

    const auto logRes = git.log(repoStr, 10);
    RT_CHECK(logRes.ok && logRes.value.size() == 1);
    RT_CHECK(logRes.value[0].oid == commitRes.value);
    RT_CHECK(logRes.value[0].shortOid == commitRes.value.substr(0, 7));
    RT_CHECK(logRes.value[0].author == "Test User");
    RT_CHECK(logRes.value[0].summary == "Initial commit");

    writeAllFile(dir / "hello.txt", "line1\nline2-edited\n");
    const auto diffRes = git.diff(repoStr, false);
    RT_CHECK(diffRes.ok);
    RT_CHECK(diffRes.value.find("@@") != std::string::npos);
    RT_CHECK(diffRes.value.find("-line2") != std::string::npos);
    RT_CHECK(diffRes.value.find("+line2-edited") != std::string::npos);

    RT_CHECK(git.stageFile(repoStr, "hello.txt").ok);
    const auto stagedDiff = git.diff(repoStr, true);
    RT_CHECK(stagedDiff.ok && stagedDiff.value.find("+line2-edited") != std::string::npos);
    RT_CHECK(git.unstageFile(repoStr, "hello.txt").ok);
    const auto st3 = git.status(repoStr);
    RT_CHECK(st3.ok && st3.value.size() == 1 && !st3.value[0].staged && st3.value[0].unstaged);

    const auto brRes = git.branches(repoStr, true);
    RT_CHECK(brRes.ok && !brRes.value.empty());
    bool foundHead = false;
    for (const auto &b : brRes.value) {
        if (b.isHead) foundHead = true;
    }
    RT_CHECK(foundHead);

    const auto wtRes = git.worktrees(repoStr);
    RT_CHECK(wtRes.ok && wtRes.value.size() >= 1 && wtRes.value[0].isMain);

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    return true;
}

bool testWinJobObjectAndJournal()
{
#ifdef _WIN32
    const auto dir = makeTempDir("job");
    std::wstring sddl;
    std::string sddlErr;
    RT_CHECK(castor::platform::WinNamedPipeServer::buildCurrentUserDaclSddl(sddl, sddlErr));
    RT_CHECK(sddl.rfind(L"D:(A;;GA;;;S-1-", 0) == 0);

    // 1. Verify closing WinJobObject kills the spawned child process deterministically.
    {
        castor::platform::WinJobObject job;
        std::string err;
        RT_CHECK(job.create(err));

        std::wstring cmd = L"cmd.exe /c ping -n 20 127.0.0.1 >nul";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        RT_CHECK(job.spawnProcess(cmd, L"", {}, false, si, pi, err, CREATE_NO_WINDOW));
        CloseHandle(pi.hThread);

        const std::uint64_t created = castor::platform::WinJobObject::queryProcessHandleCreationTime(pi.hProcess);
        RT_CHECK(created != 0);
        RT_CHECK(WaitForSingleObject(pi.hProcess, 50) == WAIT_TIMEOUT);

        job.close();
        const DWORD waitRc = WaitForSingleObject(pi.hProcess, 3000);
        CloseHandle(pi.hProcess);
        RT_CHECK(waitRc == WAIT_OBJECT_0);
    }

    // 2. Verify OwnershipJournal matches exact creation FILETIME and skips mismatches.
    {
        castor::platform::OwnershipJournal journal(dir, "testinst");
        castor::platform::WinJobObject holder;
        std::string err;
        std::wstring cmd = L"cmd.exe /c ping -n 20 127.0.0.1 >nul";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        RT_CHECK(holder.spawnProcess(cmd, L"", {}, false, si, pi, err, CREATE_NO_WINDOW));
        CloseHandle(pi.hThread);
        const std::uint64_t realCreated = castor::platform::WinJobObject::queryProcessHandleCreationTime(pi.hProcess);

        // Wrong creation timestamp must not kill the live process.
        RT_CHECK(journal.record(pi.dwProcessId, realCreated + 1, "mismatch"));
        RT_CHECK(journal.cleanupStaleProcesses() == 0);
        RT_CHECK(WaitForSingleObject(pi.hProcess, 50) == WAIT_TIMEOUT);

        // Exact creation timestamp terminates the stale process cleanly.
        RT_CHECK(journal.record(pi.dwProcessId, realCreated, "exact"));
        RT_CHECK(journal.cleanupStaleProcesses() == 1);
        RT_CHECK(WaitForSingleObject(pi.hProcess, 2000) == WAIT_OBJECT_0);
        CloseHandle(pi.hProcess);
        holder.close();
    }

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
#endif
    return true;
}

bool testSessionRegistryAndPersistence()
{
    const auto dir = makeTempDir("sess");
    std::string sessionId;

    {
        castor::core::AsyncFileWriter writer;
        castor::core::RuntimeStore store(dir, writer);
        castor::runtime::SessionRegistry reg(&store);

        const auto sess = reg.createChatSession("Demo Chat", "proj", "cwd", "openai");
        sessionId = sess.id;
        RT_CHECK(!sessionId.empty());

        for (int i = 1; i <= 5; ++i) {
            const auto seq = reg.appendEvent(sessionId, "msg", {{"index", i}});
            RT_CHECK(seq == static_cast<std::uint64_t>(i));
        }

        std::vector<std::uint64_t> seenSeqs;
        const auto subId = reg.subscribe(sessionId, 2, 77, [&](const castor::runtime::SessionEvent &ev) {
            seenSeqs.push_back(ev.seq);
        });
        RT_CHECK(subId != 0);
        RT_CHECK(reg.appendEvent(sessionId, "msg", {{"index", 6}}) == 6);
        reg.unsubscribe(subId);
        RT_CHECK(reg.appendEvent(sessionId, "msg", {{"index", 7}}) == 7);

        RT_CHECK((seenSeqs == std::vector<std::uint64_t>{3, 4, 5, 6}));

        // Verify credit-based flow control buffering and drain.
        std::string termErr;
        const auto term = reg.createTerminalSession("Term", "", 80, 24, "", false, termErr);
        RT_CHECK(term.streamId > 0);
        std::string received;
        bool streamMatched = true;
        reg.registerTerminalSink(
            term.streamId,
            99,
            [&](std::uint32_t sid, const std::uint8_t *data, std::size_t len) {
                if (sid != term.streamId) {
                    streamMatched = false;
                }
                received.append(reinterpret_cast<const char *>(data), len);
            },
            4);
        const std::string bytes = "abcdefgh";
        reg.pushTerminalOutput(term.streamId, reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size());
        RT_CHECK(streamMatched);
        RT_CHECK(received == "abcd");
        reg.grantFlowCredit(term.streamId, 99, 4);
        RT_CHECK(streamMatched);
        RT_CHECK(received == "abcdefgh");

        store.flush();
    }

    // Reattach a fresh registry instance backed by the same directory.
    {
        castor::core::AsyncFileWriter writer;
        castor::core::RuntimeStore store(dir, writer);
        castor::runtime::SessionRegistry reg(&store);
        reg.loadFromStore();

        const auto loaded = reg.getSession(sessionId);
        RT_CHECK(loaded.has_value());
        RT_CHECK(loaded->lastSeq == 7);

        const auto replayed = reg.replayEvents(sessionId, 4);
        RT_CHECK(replayed.size() == 3);
        RT_CHECK(replayed[0].seq == 5 && replayed[1].seq == 6 && replayed[2].seq == 7);
    }

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    return true;
}

bool testSchedulerRunBlocking()
{
    castor::runtime::Scheduler sched(2);
    int computed = 0;
    bool voidRan = false;
    bool caught = false;

    asio::co_spawn(
        sched.ioContext(),
        [&]() -> asio::awaitable<void> {
            computed = co_await sched.runBlocking([]() { return 21 * 2; });
            co_await sched.runBlocking([&]() { voidRan = true; });
            try {
                co_await sched.runBlocking([]() -> int {
                    throw std::runtime_error("boom");
                });
            } catch (const std::runtime_error &ex) {
                caught = (std::string(ex.what()) == "boom");
            }
            sched.stop();
        },
        asio::detached);

    sched.run();
    RT_CHECK(computed == 42);
    RT_CHECK(voidRan);
    RT_CHECK(caught);
    return true;
}

#ifdef _WIN32
class TestPipeClient {
public:
    ~TestPipeClient() { close(); }

    bool connect(const std::string &pipeName)
    {
        const std::wstring wide(pipeName.begin(), pipeName.end());
        for (int i = 0; i < 40; ++i) {
            m_handle = CreateFileW(
                wide.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (m_handle != INVALID_HANDLE_VALUE) {
                return true;
            }
            const DWORD err = GetLastError();
            if (err == ERROR_PIPE_BUSY) {
                WaitNamedPipeW(wide.c_str(), 100);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
            }
        }
        return false;
    }

    bool writeAll(const std::vector<std::uint8_t> &bytes)
    {
        std::size_t off = 0;
        while (off < bytes.size()) {
            DWORD written = 0;
            if (!WriteFile(m_handle, bytes.data() + off,
                           static_cast<DWORD>(bytes.size() - off), &written, nullptr) || written == 0) {
                return false;
            }
            off += written;
        }
        return true;
    }

    std::optional<castor::protocol::Frame> readFrame()
    {
        while (true) {
            if (auto f = m_decoder.popFrame()) {
                return f;
            }
            std::uint8_t buf[8192];
            DWORD readBytes = 0;
            if (!ReadFile(m_handle, buf, sizeof(buf), &readBytes, nullptr) || readBytes == 0) {
                return std::nullopt;
            }
            m_decoder.feed(buf, readBytes);
            if (m_decoder.hasError()) {
                return std::nullopt;
            }
        }
    }

    void close()
    {
        if (m_handle != INVALID_HANDLE_VALUE) {
            CloseHandle(m_handle);
            m_handle = INVALID_HANDLE_VALUE;
        }
    }

private:
    HANDLE m_handle = INVALID_HANDLE_VALUE;
    castor::protocol::FrameStreamDecoder m_decoder;
};
#endif

bool testIpcServerLivePipe()
{
#ifdef _WIN32
    castor::runtime::Scheduler sched(2);
    castor::core::Libgit2Service git;
    castor::runtime::SessionRegistry sessions;

    const auto repoDir = makeTempDir("ipc_repo");
    git_repository *rawRepo = nullptr;
    RT_CHECK(git_repository_init(&rawRepo, repoDir.string().c_str(), 0) == 0);
    git_repository_free(rawRepo);
    writeAllFile(repoDir / "untracked.txt", "hello ipc\n");

    const std::string token = castor::protocol::generateCapabilityToken();
    const std::string pipeName = R"(\\.\pipe\castor-test-)" +
                                 std::to_string(GetCurrentProcessId()) + "-" +
                                 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());

    castor::runtime::IpcServerConfig cfg;
    cfg.endpoint = pipeName;
    cfg.token = token;
    cfg.instanceName = "ipc-test";

    castor::runtime::IpcServer server(sched, sessions, git, cfg);
    server.registerRpcHandler("test.echo", [](const nlohmann::json &params, const std::string &callerToken) {
        return nlohmann::json{{"echo", params}, {"tokenSeen", callerToken}};
    });
    server.setStopHandler([&]() {
        server.stop();
        sched.stop();
    });

    std::string startErr;
    RT_CHECK(server.start(startErr));

    std::atomic<bool> clientOk{false};
    std::thread clientThread([&]() {
        auto run = [&]() -> bool {
            // 1. Wrong token must be rejected with FrameType::Error and closed.
            {
                TestPipeClient bad;
                RT_CHECK(bad.connect(pipeName));
                const nlohmann::json badHello = {{"version", 2}, {"token", "wrong-token"}};
                RT_CHECK(bad.writeAll(castor::protocol::encodeJsonFrame(
                    castor::protocol::FrameType::Hello, badHello.dump())));
                const auto resp = bad.readFrame();
                RT_CHECK(resp.has_value());
                RT_CHECK(resp->type == castor::protocol::FrameType::Error);
                const auto after = bad.readFrame();
                RT_CHECK(!after.has_value());
            }

            // 2. Valid session end-to-end.
            TestPipeClient cli;
            RT_CHECK(cli.connect(pipeName));
            const nlohmann::json hello = {{"version", 2}, {"token", token}};
            RT_CHECK(cli.writeAll(castor::protocol::encodeJsonFrame(
                castor::protocol::FrameType::Hello, hello.dump())));
            const auto ack = cli.readFrame();
            RT_CHECK(ack.has_value() && ack->type == castor::protocol::FrameType::HelloAck);
            const auto ackJson = nlohmann::json::parse(ack->payloadAsString());
            RT_CHECK(ackJson["version"] == 2);

            // Ping / Pong
            const std::string pingPayload = "ping-body";
            RT_CHECK(cli.writeAll(castor::protocol::encodeRawFrame(
                castor::protocol::FrameType::Ping,
                reinterpret_cast<const std::uint8_t *>(pingPayload.data()),
                pingPayload.size(),
                0,
                castor::protocol::kFlagNone)));
            const auto pong = cli.readFrame();
            RT_CHECK(pong.has_value() && pong->type == castor::protocol::FrameType::Pong);
            RT_CHECK(pong->payloadAsString() == pingPayload);

            auto rpcCall = [&](int id, const std::string &method, const nlohmann::json &params,
                               const std::string &overrideToken = {}) -> std::optional<nlohmann::json> {
                nlohmann::json req = {{"id", id}, {"method", method}, {"params", params}};
                if (!overrideToken.empty()) req["token"] = overrideToken;
                if (!cli.writeAll(castor::protocol::encodeJsonFrame(
                        castor::protocol::FrameType::RpcRequest, req.dump()))) {
                    return std::nullopt;
                }
                const auto f = cli.readFrame();
                if (!f.has_value() || f->type != castor::protocol::FrameType::RpcResponse) {
                    return std::nullopt;
                }
                return nlohmann::json::parse(f->payloadAsString());
            };

            const auto pingResp = rpcCall(1, "runtime.ping", nlohmann::json::object());
            RT_CHECK(pingResp.has_value() && (*pingResp)["result"]["ok"] == true);

            const auto echoResp = rpcCall(2, "test.echo", {{"msg", "hi"}}, "scoped-child-tok");
            RT_CHECK(echoResp.has_value());
            RT_CHECK((*echoResp)["result"]["echo"]["msg"] == "hi");
            RT_CHECK((*echoResp)["result"]["tokenSeen"] == "scoped-child-tok");

            const auto sessResp = rpcCall(3, "session.create", {{"title", "IPC Chat"}});
            RT_CHECK(sessResp.has_value());
            const std::string sessionId = (*sessResp)["result"]["id"].get<std::string>();
            RT_CHECK(!sessionId.empty());

            const auto gitResp = rpcCall(4, "git.status", {{"repoPath", repoDir.string()}});
            RT_CHECK(gitResp.has_value());
            RT_CHECK((*gitResp)["result"]["entries"].size() == 1);
            RT_CHECK((*gitResp)["result"]["entries"][0]["path"] == "untracked.txt");

            // Create non-PTY terminal stream so raw binary TerminalOutput framing can be verified deterministically.
            const auto termResp = rpcCall(5, "terminal.create", {
                {"title", "RawTerm"},
                {"spawnPty", false},
            });
            RT_CHECK(termResp.has_value());
            const std::uint32_t streamId = (*termResp)["result"]["streamId"].get<std::uint32_t>();
            RT_CHECK(streamId > 0);

            const nlohmann::json subPayload = {
                {"sessionId", sessionId},
                {"afterSeq", 0},
                {"streamId", streamId},
                {"subscribeTerminal", true},
            };
            RT_CHECK(cli.writeAll(castor::protocol::encodeJsonFrame(
                castor::protocol::FrameType::Subscribe, subPayload.dump())));

            // Round-trip sync ensures Subscribe has been processed on the server before pushing.
            const auto syncResp = rpcCall(6, "runtime.status", nlohmann::json::object());
            RT_CHECK(syncResp.has_value() && (*syncResp)["result"]["ok"] == true);

            sessions.appendEvent(sessionId, "chat.delta", {{"text", "hello stream"}});
            const std::vector<std::uint8_t> rawBytes = {0x1B, '[', '3', '2', 'm', 0x00, 0xFF, 'O', 'K'};
            sessions.pushTerminalOutput(streamId, rawBytes.data(), rawBytes.size());

            bool gotEvent = false;
            bool gotTerminal = false;
            for (int i = 0; i < 4 && !(gotEvent && gotTerminal); ++i) {
                const auto pushed = cli.readFrame();
                RT_CHECK(pushed.has_value());
                if (pushed->type == castor::protocol::FrameType::EventPush) {
                    const auto ev = nlohmann::json::parse(pushed->payloadAsString());
                    RT_CHECK(ev["sessionId"] == sessionId && ev["seq"] == 1);
                    RT_CHECK(ev["payload"]["text"] == "hello stream");
                    gotEvent = true;
                } else if (pushed->type == castor::protocol::FrameType::TerminalOutput) {
                    RT_CHECK(pushed->streamId == streamId);
                    RT_CHECK((pushed->flags & castor::protocol::kFlagRawBinary) != 0);
                    RT_CHECK(pushed->payload == rawBytes);
                    gotTerminal = true;
                }
            }
            RT_CHECK(gotEvent && gotTerminal);

            const auto stopResp = rpcCall(7, "runtime.stop", nlohmann::json::object());
            RT_CHECK(stopResp.has_value() && (*stopResp)["result"]["stopping"] == true);
            return true;
        };

        clientOk.store(run(), std::memory_order_release);
        if (!clientOk.load(std::memory_order_acquire)) {
            server.stop();
            sched.stop();
        }
    });

    sched.run();
    clientThread.join();

    std::error_code ec;
    std::filesystem::remove_all(repoDir, ec);
    RT_CHECK(clientOk.load(std::memory_order_acquire));
#endif
    return true;
}

} // namespace

int runRuntimeCoreTests()
{
    if (!testAsyncFileWriter()) return 1;
    std::fprintf(stdout, "PASS testAsyncFileWriter\n");

    if (!testLibgit2Service()) return 1;
    std::fprintf(stdout, "PASS testLibgit2Service\n");

    if (!testWinJobObjectAndJournal()) return 1;
    std::fprintf(stdout, "PASS testWinJobObjectAndJournal\n");

    if (!testSessionRegistryAndPersistence()) return 1;
    std::fprintf(stdout, "PASS testSessionRegistryAndPersistence\n");

    if (!testSchedulerRunBlocking()) return 1;
    std::fprintf(stdout, "PASS testSchedulerRunBlocking\n");

    if (!testIpcServerLivePipe()) return 1;
    std::fprintf(stdout, "PASS testIpcServerLivePipe\n");

    return 0;
}
