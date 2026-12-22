#include "runtime/ipc_server.h"
#include "runtime/scheduler.h"
#include "runtime/session_registry.h"
#include "runtime/agent_session_pool.h"
#include "runtime/builtin_rpc.h"
#include "core/git/libgit2_service.h"
#include "core/json/json_value.h"
#include "core/protocol/protocol_v2.h"
#include "core/storage/async_writer.h"
#include "core/storage/runtime_store.h"
#include "platform/ipc/win_named_pipe.h"
#include "platform/ipc/win_pipe_client.h"
#include "platform/process/win_job_object.h"
#include "runtime/orchestration/orchestrator.h"

#include <git2.h>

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

using castor::json::JsonValue;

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
        // Confirm flush() returns true on all-success and false when a write fails.
        RT_CHECK(writer.flush());
        writer.enqueue(dir, "cannot-replace-directory");
        RT_CHECK(!writer.flush());
        RT_CHECK(writer.failedCount() == 1);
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
    RT_CHECK(git.isGitRepo(repoStr, false));
    const auto subDir = dir / "nested";
    std::filesystem::create_directories(subDir);
    RT_CHECK(git.isGitRepo(subDir.string(), true));
    RT_CHECK(!git.isGitRepo(subDir.string(), false));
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

    // stageAll stages untracked, modified, and deleted entries in a single index pass.
    writeAllFile(dir / "added.txt", "new file\n");
    std::filesystem::remove(dir / "hello.txt");
    RT_CHECK(git.stageAll(repoStr).ok);
    const auto commit2 = git.commit(repoStr, "Stage all changes", "Test User", "test@local");
    RT_CHECK(commit2.ok && commit2.value.size() == 40);
    const auto stClean = git.status(repoStr);
    RT_CHECK(stClean.ok && stClean.value.empty());

    // Single-open commit(..., stageAllChanges=true) stages and commits together.
    writeAllFile(dir / "added.txt", "updated\n");
    const auto commit3 = git.commit(repoStr, "Single open commit", "Test User", "test@local", true);
    RT_CHECK(commit3.ok && commit3.value.size() == 40);
    const auto stClean2 = git.status(repoStr);
    RT_CHECK(stClean2.ok && stClean2.value.empty());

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
            const auto seq = reg.appendEvent(sessionId, "msg", JsonValue::object({{"index", i}}));
            RT_CHECK(seq == static_cast<std::uint64_t>(i));
        }

        std::vector<std::uint64_t> seenSeqs;
        const auto subId = reg.subscribe(sessionId, 2, 77, [&](const castor::runtime::SessionEvent &ev) {
            seenSeqs.push_back(ev.seq);
        });
        RT_CHECK(subId != 0);
        RT_CHECK(reg.appendEvent(sessionId, "msg", JsonValue::object({{"index", 6}})) == 6);
        reg.unsubscribe(subId);
        RT_CHECK(reg.appendEvent(sessionId, "msg", JsonValue::object({{"index", 7}})) == 7);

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
castor::protocol::Frame makeProtocolFrame(castor::protocol::FrameType type,
                                          std::string_view payload) {
    castor::protocol::Frame frame;
    frame.type = type;
    frame.payload.assign(payload.begin(), payload.end());
    return frame;
}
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
    server.registerRpcHandler("test.echo", [](const JsonValue &params, const std::string &callerToken) {
        return JsonValue::object({{"echo", params}, {"tokenSeen", callerToken}});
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
                castor::ipc::PipeEndpointConfig badCfg;
                badCfg.pipePath = pipeName;
                castor::ipc::WinPipeClient bad(badCfg);
                std::string badErr;
                bool timedOut = false;
                RT_CHECK(bad.connect(badErr));
                const JsonValue badHello = JsonValue::object({{"version", 2}, {"token", "wrong-token"}});
                RT_CHECK(bad.sendFrame(
                    makeProtocolFrame(castor::protocol::FrameType::Hello, badHello.dump()),
                    badErr));
                const auto resp = bad.recvFrame(5000, timedOut, badErr);
                RT_CHECK(resp.has_value());
                RT_CHECK(resp->type == castor::protocol::FrameType::Error);
                const auto after = bad.recvFrame(5000, timedOut, badErr);
                RT_CHECK(!after.has_value() && !timedOut);
            }

            // 2. Valid session end-to-end.
            castor::ipc::PipeEndpointConfig cliCfg;
            cliCfg.pipePath = pipeName;
            cliCfg.token = token;
            castor::ipc::WinPipeClient cli(cliCfg);
            std::string cliErr;
            bool timedOut = false;
            RT_CHECK(cli.connect(cliErr));
            const JsonValue hello = JsonValue::object({{"version", 2}, {"token", token}});
            RT_CHECK(cli.sendFrame(
                makeProtocolFrame(castor::protocol::FrameType::Hello, hello.dump()), cliErr));
            const auto ack = cli.recvFrame(5000, timedOut, cliErr);
            RT_CHECK(ack.has_value() && ack->type == castor::protocol::FrameType::HelloAck);
            const JsonValue ackJson = castor::json::parseJson(ack->payloadAsString()).value;
            RT_CHECK(ackJson["version"] == 2);

            // Ping / Pong
            const std::string pingPayload = "ping-body";
            RT_CHECK(cli.sendFrame(
                makeProtocolFrame(castor::protocol::FrameType::Ping, pingPayload), cliErr));
            const auto pong = cli.recvFrame(5000, timedOut, cliErr);
            RT_CHECK(pong.has_value() && pong->type == castor::protocol::FrameType::Pong);
            RT_CHECK(pong->payloadAsString() == pingPayload);

            auto rpcCall = [&](int id, const std::string &method, const JsonValue &params,
                               const std::string &overrideToken = {}) -> std::optional<JsonValue> {
                JsonValue req = JsonValue::object({{"id", id}, {"method", method}, {"params", params}});
                if (!overrideToken.empty()) req["token"] = overrideToken;
                if (!cli.sendFrame(
                        makeProtocolFrame(castor::protocol::FrameType::RpcRequest, req.dump()),
                        cliErr)) {
                    return std::nullopt;
                }
                const auto f = cli.recvFrame(5000, timedOut, cliErr);
                if (!f.has_value() || f->type != castor::protocol::FrameType::RpcResponse) {
                    return std::nullopt;
                }
                return castor::json::parseJson(f->payloadAsString()).value;
            };

            const auto pingResp = rpcCall(1, "runtime.ping", JsonValue::object());
            RT_CHECK(pingResp.has_value() && (*pingResp)["result"]["ok"] == true);

            const auto echoResp = rpcCall(2, "test.echo", JsonValue::object({{"msg", "hi"}}), "scoped-child-tok");
            RT_CHECK(echoResp.has_value());
            RT_CHECK((*echoResp)["result"]["echo"]["msg"] == "hi");
            RT_CHECK((*echoResp)["result"]["tokenSeen"] == "scoped-child-tok");

            const auto sessResp = rpcCall(3, "session.create", JsonValue::object({{"title", "IPC Chat"}}));
            RT_CHECK(sessResp.has_value());
            const std::string sessionId = (*sessResp)["result"]["id"].asString();
            RT_CHECK(!sessionId.empty());

            const auto gitResp = rpcCall(4, "git.status", JsonValue::object({{"repoPath", repoDir.string()}}));
            RT_CHECK(gitResp.has_value());
            RT_CHECK((*gitResp)["result"]["entries"].size() == 1);
            RT_CHECK((*gitResp)["result"]["entries"][0]["path"] == "untracked.txt");

            // Create non-PTY terminal stream so raw binary TerminalOutput framing can be verified deterministically.
            const auto termResp = rpcCall(5, "terminal.create", JsonValue::object({
                {"title", "RawTerm"},
                {"spawnPty", false},
            }));
            RT_CHECK(termResp.has_value());
            const auto streamId = static_cast<std::uint32_t>((*termResp)["result"]["streamId"].asUInt64());
            RT_CHECK(streamId > 0);

            const JsonValue subPayload = JsonValue::object({
                {"sessionId", sessionId},
                {"afterSeq", 0},
                {"streamId", streamId},
                {"subscribeTerminal", true},
            });
            RT_CHECK(cli.sendFrame(
                makeProtocolFrame(castor::protocol::FrameType::Subscribe, subPayload.dump()),
                cliErr));

            // Round-trip sync ensures Subscribe has been processed on the server before pushing.
            const auto syncResp = rpcCall(6, "runtime.status", JsonValue::object());
            RT_CHECK(syncResp.has_value() && (*syncResp)["result"]["ok"] == true);

            sessions.appendEvent(sessionId, "chat.delta", JsonValue::object({{"text", "hello stream"}}));
            const std::vector<std::uint8_t> rawBytes = {0x1B, '[', '3', '2', 'm', 0x00, 0xFF, 'O', 'K'};
            sessions.pushTerminalOutput(streamId, rawBytes.data(), rawBytes.size());

            bool gotEvent = false;
            bool gotTerminal = false;
            for (int i = 0; i < 4 && !(gotEvent && gotTerminal); ++i) {
                const auto pushed = cli.recvFrame(5000, timedOut, cliErr);
                RT_CHECK(pushed.has_value());
                if (pushed->type == castor::protocol::FrameType::EventPush) {
                    const JsonValue ev = castor::json::parseJson(pushed->payloadAsString()).value;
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

            const auto stopResp = rpcCall(7, "runtime.stop", JsonValue::object());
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

// Proves the headless alive-pool contract: a terminal stream survives UI
// detach, keeps accumulating into the rolling replay buffer while detached,
// and replays that window to a second client on re-attach.
bool testTerminalAttachDetachReplayAcrossClients()
{
#ifdef _WIN32
    castor::runtime::Scheduler sched(4);
    castor::core::Libgit2Service git;
    castor::runtime::SessionRegistry sessions;

    const std::string token = castor::protocol::generateCapabilityToken();
    const std::string pipeName = R"(\\.\pipe\castor-replay-test-)" +
                                 std::to_string(GetCurrentProcessId()) + "-" +
                                 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());

    castor::runtime::IpcServerConfig cfg;
    cfg.endpoint = pipeName;
    cfg.token = token;
    cfg.instanceName = "replay-test";

    castor::runtime::IpcServer server(sched, sessions, git, cfg);
    server.setStopHandler([&]() {
        server.stop();
        sched.stop();
    });

    castor::runtime::AgentSessionPool agentPool(sessions);
    castor::runtime::registerAgentSessionRpc(server, agentPool, sched, sessions);

    std::string startErr;
    RT_CHECK(server.start(startErr));

    std::atomic<bool> ok{false};
    std::thread clientThread([&]() {
        auto run = [&]() -> bool {
            castor::ipc::PipeEndpointConfig aCfg;
            aCfg.pipePath = pipeName;
            aCfg.token = token;
            castor::ipc::WinPipeClient clientA(aCfg);
            std::string err;
            bool timedOut = false;
            RT_CHECK(clientA.connect(err));
            RT_CHECK(clientA.hello("replay-a", err));

            const auto createRes = clientA.rpcCall(
                "terminal.create",
                JsonValue::object({
                    {"title", "PoolTerm"},
                    {"cols", 100},
                    {"rows", 30},
                    {"spawnPty", false},
                }),
                5000);
            RT_CHECK(createRes.ok);
            const std::string sessionId = createRes.result.getString("id");
            const auto streamId = static_cast<std::uint32_t>(createRes.result.getUInt64("streamId", 0));
            RT_CHECK(!sessionId.empty() && streamId > 0);

            const auto attachRes = clientA.rpcCall(
                "terminal.attach", JsonValue::object({{"sessionId", sessionId}}), 5000);
            RT_CHECK(attachRes.ok);
            RT_CHECK(attachRes.result.getString("sessionId") == sessionId);
            RT_CHECK(static_cast<std::uint32_t>(attachRes.result.getUInt64("streamId", 0)) == streamId);
            RT_CHECK(attachRes.result.getInt("cols", 0) == 100);

            const std::string live1 = "LIVE-ONE|";
            sessions.pushTerminalOutput(streamId, reinterpret_cast<const std::uint8_t *>(live1.data()), live1.size());
            const auto f1 = clientA.recvFrame(5000, timedOut, err);
            RT_CHECK(f1.has_value() && f1->type == castor::protocol::FrameType::TerminalOutput);
            RT_CHECK(f1->streamId == streamId && f1->payloadAsString() == live1);

            // Detach must unbind the pane without stopping the stream.
            const auto detachRes = clientA.rpcCall(
                "terminal.detach", JsonValue::object({{"sessionId", sessionId}}), 5000);
            RT_CHECK(detachRes.ok && detachRes.result.getBool("ok", false));

            // Output emitted while detached accumulates only in the replay buffer.
            const std::string background = "BACKGROUND-DETACHED-REPLAY|";
            sessions.pushTerminalOutput(streamId, reinterpret_cast<const std::uint8_t *>(background.data()), background.size());
            const auto stray = clientA.recvFrame(300, timedOut, err);
            RT_CHECK(!stray.has_value() && timedOut);

            const auto snapshot = sessions.terminalReplaySnapshot(streamId);
            const std::string snapStr(reinterpret_cast<const char *>(snapshot.data()), snapshot.size());
            RT_CHECK(snapStr.find("LIVE-ONE|") != std::string::npos);
            RT_CHECK(snapStr.find("BACKGROUND-DETACHED-REPLAY|") != std::string::npos);

            // A second client re-attaches and receives the replayed window
            // followed by live output, in order, with the stream still alive.
            castor::ipc::PipeEndpointConfig bCfg;
            bCfg.pipePath = pipeName;
            bCfg.token = token;
            castor::ipc::WinPipeClient clientB(bCfg);
            RT_CHECK(clientB.connect(err));
            RT_CHECK(clientB.hello("replay-b", err));

            const auto attachB = clientB.rpcCall(
                "terminal.attach", JsonValue::object({{"sessionId", sessionId}}), 5000);
            RT_CHECK(attachB.ok && attachB.result.getString("sessionId") == sessionId);

            const std::string live2 = "REATTACH-LIVE|";
            sessions.pushTerminalOutput(streamId, reinterpret_cast<const std::uint8_t *>(live2.data()), live2.size());
            std::string received;
            const auto recvDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (std::chrono::steady_clock::now() < recvDeadline &&
                   (received.find("BACKGROUND-DETACHED-REPLAY|") == std::string::npos ||
                    received.find("REATTACH-LIVE|") == std::string::npos)) {
                const auto frame = clientB.recvFrame(1000, timedOut, err);
                if (frame.has_value() && frame->type == castor::protocol::FrameType::TerminalOutput) {
                    received += frame->payloadAsString();
                }
            }
            RT_CHECK(received.find("LIVE-ONE|") != std::string::npos);
            RT_CHECK(received.find("BACKGROUND-DETACHED-REPLAY|") != std::string::npos);
            RT_CHECK(received.find("REATTACH-LIVE|") != std::string::npos);
            RT_CHECK(received.find("BACKGROUND-DETACHED-REPLAY|") < received.find("REATTACH-LIVE|"));

            const auto getRes = clientB.rpcCall(
                "session.get", JsonValue::object({{"sessionId", sessionId}}), 5000);
            RT_CHECK(getRes.ok && getRes.result.getString("id") == sessionId);
            RT_CHECK(getRes.result.getString("status") == "idle");

            const auto listRes = clientB.rpcCall("terminal.list", JsonValue::object(), 5000);
            RT_CHECK(listRes.ok);
            bool foundListed = false;
            const JsonValue listed = listRes.result["sessions"];
            for (const auto &item : listed.asArray()) {
                if (item.getString("id") == sessionId) foundListed = true;
            }
            RT_CHECK(foundListed);

            // Agent-driver RPC surface: invalid providers are rejected headlessly
            // and history replay works for any registered session.
            const auto badPrompt = clientB.rpcCall(
                "session.prompt",
                JsonValue::object({
                    {"sessionId", "pool-rpc"},
                    {"prompt", "x"},
                    {"provider", "gemini"},
                }),
                5000);
            RT_CHECK(!badPrompt.ok && badPrompt.errorCodeStr == "ERR_AGENT_PROMPT");

            const auto histRes = clientB.rpcCall(
                "session.history",
                JsonValue::object({{"sessionId", sessionId}, {"afterSeq", 0}}),
                5000);
            RT_CHECK(histRes.ok && histRes.result.getString("sessionId") == sessionId);
            RT_CHECK(histRes.result["events"].size() == 0);

            // A real ConPTY keeps running across the same detach/attach cycle.
            const auto ptyRes = clientB.rpcCall(
                "terminal.create",
                JsonValue::object({
                    {"title", "LivePty"},
                    {"cols", 100},
                    {"rows", 30},
                    {"command", "cmd.exe /c ping -n 4 127.0.0.1 >nul"},
                    {"spawnPty", true},
                }),
                8000);
            RT_CHECK(ptyRes.ok);
            const std::string ptyId = ptyRes.result.getString("id");
            const auto ptyDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
            bool ptyRunning = false;
            while (std::chrono::steady_clock::now() < ptyDeadline) {
                const auto probe = clientB.rpcCall(
                    "session.get", JsonValue::object({{"sessionId", ptyId}}), 5000);
                if (probe.ok && probe.result.getString("status") == "running") {
                    ptyRunning = true;
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            RT_CHECK(ptyRunning);

            const auto ptyAttach = clientB.rpcCall(
                "terminal.attach", JsonValue::object({{"sessionId", ptyId}}), 5000);
            RT_CHECK(ptyAttach.ok);
            const auto ptyGet = clientB.rpcCall(
                "session.get", JsonValue::object({{"sessionId", ptyId}}), 5000);
            RT_CHECK(ptyGet.ok && ptyGet.result.getString("status") == "running");

            while (true) {
                const auto drain = clientB.recvFrame(250, timedOut, err);
                if (!drain.has_value()) break;
            }

            const auto stopRes = clientB.rpcCall("runtime.stop", JsonValue::object(), 5000);
            RT_CHECK(stopRes.ok);
            return true;
        };
        ok.store(run(), std::memory_order_release);
        if (!ok.load(std::memory_order_acquire)) {
            server.stop();
            sched.stop();
        }
    });

    sched.run();
    clientThread.join();
    RT_CHECK(ok.load(std::memory_order_acquire));
#endif
    return true;
}

// Proves two independent headless agent sessions stream concurrently into the
// registry without external binaries, and missed events replay cleanly.
bool testAgentSessionPoolHeadlessConcurrency()
{
    castor::runtime::SessionRegistry reg;
    std::vector<JsonValue> codexSent;
    std::vector<JsonValue> claudeSent;
    std::shared_ptr<CodexDriver> codexDriver;
    std::shared_ptr<ClaudeDriver> claudeDriver;

    auto makeCollector = [](std::vector<JsonValue> &sink) {
        return [&sink](std::string_view line) {
            auto parsed = castor::json::parseJson(line);
            if (parsed.ok && parsed.value.isObject()) sink.push_back(std::move(parsed.value));
            return true;
        };
    };

    castor::runtime::AgentDriverFactory factory;
    factory.makeCodex = [&]() {
        codexDriver = std::make_shared<CodexDriver>(makeCollector(codexSent));
        return codexDriver;
    };
    factory.makeClaude = [&]() {
        claudeDriver = std::make_shared<ClaudeDriver>(makeCollector(claudeSent));
        return claudeDriver;
    };

    castor::runtime::AgentSessionPool pool(reg, factory);
    std::string err;

    RT_CHECK(pool.startPrompt("pool-codex",
                              castor::runtime::PromptRequest{
                                  .prompt = "hi codex", .provider = "codex", .cwd = ".",
                              },
                              err));
    RT_CHECK(err.empty());
    RT_CHECK(pool.startPrompt("pool-claude",
                              castor::runtime::PromptRequest{
                                  .prompt = "hi claude", .provider = "claude", .cwd = ".",
                              },
                              err));
    RT_CHECK(pool.activeDriverCount() == 2);
    RT_CHECK(reg.getSession("pool-codex").has_value());
    RT_CHECK(reg.getSession("pool-claude").has_value());

    RT_CHECK(!pool.startPrompt("pool-x",
                               castor::runtime::PromptRequest{
                                   .prompt = "p", .provider = "gemini", .cwd = ".",
                               },
                               err));
    RT_CHECK(!err.empty());

    // Drive the codex session: handshake, thread open, live turn with interrupt.
    RT_CHECK(codexSent.size() == 1 && codexSent[0]["method"] == "initialize");
    const int codexInitId = codexSent[0]["id"].asInt();
    codexDriver->feedOutputForTesting(
        JsonValue::object({{"id", codexInitId}, {"result", JsonValue::object()}}).dump() + "\n");
    RT_CHECK(codexSent.size() == 3 && codexSent[2]["method"] == "thread/start");
    const int codexThreadId = codexSent[2]["id"].asInt();
    codexDriver->feedOutputForTesting(
        JsonValue::object({
            {"id", codexThreadId},
            {"result", JsonValue::object({{"thread", JsonValue::object({{"id", "thr-pool-1"}})}})},
        }).dump() + "\n");
    RT_CHECK(codexSent.size() == 4 && codexSent[3]["method"] == "turn/start");
    const int codexTurnId = codexSent[3]["id"].asInt();

    std::string codexStream;
    codexStream += JsonValue::object({{"id", codexTurnId}, {"result", JsonValue::object({{"turn", JsonValue::object({{"id", "pool-turn"}})}})}}).dump() + "\n";
    codexStream += JsonValue::object({{"method", "turn/started"}, {"params", JsonValue::object({{"turn", JsonValue::object({{"id", "pool-turn"}})}})}}).dump() + "\n";
    codexStream += JsonValue::object({{"method", "item/agentMessage/delta"}, {"params", JsonValue::object({{"turnId", "pool-turn"}, {"delta", "Pool "}})}}).dump() + "\n";
    codexStream += JsonValue::object({{"method", "item/agentMessage/delta"}, {"params", JsonValue::object({{"turnId", "pool-turn"}, {"delta", "Codex!"}})}}).dump() + "\n";
    codexStream += JsonValue::object({{"method", "turn/completed"}, {"params", JsonValue::object({{"turn", JsonValue::object({{"id", "pool-turn"}, {"status", "completed"}})}})}}).dump() + "\n";
    codexDriver->feedOutputForTesting(codexStream);

    // Drive the claude session concurrently: init, deltas, success result.
    RT_CHECK(!claudeSent.empty() && claudeSent[0]["type"] == "user");
    std::string claudeNdjson;
    claudeNdjson += JsonValue::object({
        {"type", "system"}, {"subtype", "init"},
        {"session_id", "claude-pool-42"}, {"model", "claude-sonnet-4-5"},
    }).dump() + "\n";
    claudeNdjson += JsonValue::object({
        {"type", "stream_event"},
        {"event", JsonValue::object({
            {"type", "content_block_delta"}, {"index", 0},
            {"delta", JsonValue::object({{"type", "text_delta"}, {"text", "Pool "}})},
        })},
    }).dump() + "\n";
    claudeNdjson += JsonValue::object({
        {"type", "stream_event"},
        {"event", JsonValue::object({
            {"type", "content_block_delta"}, {"index", 0},
            {"delta", JsonValue::object({{"type", "text_delta"}, {"text", "Claude!"}})},
        })},
    }).dump() + "\n";
    claudeNdjson += JsonValue::object({
        {"type", "result"}, {"subtype", "success"}, {"is_error", false}, {"result", "Pool Claude!"},
    }).dump() + "\n";
    claudeDriver->injectSyntheticNdjsonForTesting(claudeNdjson);

    // Both sessions kept independent, strictly monotonic event sequences.
    const auto codexEvents = reg.replayEvents("pool-codex", 0);
    const auto claudeEvents = reg.replayEvents("pool-claude", 0);
    for (std::size_t i = 0; i < codexEvents.size(); ++i) {
        RT_CHECK(codexEvents[i].seq == i + 1);
    }
    for (std::size_t i = 0; i < claudeEvents.size(); ++i) {
        RT_CHECK(claudeEvents[i].seq == i + 1);
    }

    std::string codexTypes;
    std::uint64_t codexFirstDeltaSeq = 0;
    for (const auto &ev : codexEvents) {
        codexTypes += ev.type + ",";
        if (ev.type == "agent.thread_ready") {
            RT_CHECK(ev.payload.getString("threadId") == "thr-pool-1");
        }
        if (ev.type == "agent.turn_completed") {
            RT_CHECK(ev.payload.getString("status") == "completed");
        }
        if (ev.type == "agent.delta" && codexFirstDeltaSeq == 0) {
            codexFirstDeltaSeq = ev.seq;
        }
    }
    RT_CHECK(codexTypes.find("agent.prompt,") != std::string::npos);
    RT_CHECK(codexTypes.find("agent.thread_ready,") != std::string::npos);
    RT_CHECK(codexTypes.find("agent.delta,") != std::string::npos);
    RT_CHECK(codexTypes.find("agent.turn_completed,") != std::string::npos);
    const auto codexRec = reg.getSession("pool-codex");
    RT_CHECK(codexRec.has_value() && codexRec->status == "completed");

    std::string claudeText;
    for (const auto &ev : claudeEvents) {
        if (ev.type == "agent.delta") claudeText += ev.payload.getString("text");
        if (ev.type == "agent.thread_ready") {
            RT_CHECK(ev.payload.getString("threadId") == "claude-pool-42");
        }
    }
    RT_CHECK(claudeText == "Pool Claude!");
    const auto claudeRec = reg.getSession("pool-claude");
    RT_CHECK(claudeRec.has_value() && claudeRec->status == "completed");

    // session.history semantics: replay after the first delta omits earlier events.
    const auto resumed = reg.replayEvents("pool-codex", codexFirstDeltaSeq);
    RT_CHECK(!resumed.empty());
    RT_CHECK(resumed.front().seq == codexFirstDeltaSeq + 1);
    for (const auto &ev : resumed) {
        RT_CHECK(ev.type != "agent.prompt");
    }

    // Verify mid-turn interrupt on a subsequent turn emits turn/interrupt cleanly.
    castor::runtime::PromptRequest codexReq2;
    codexReq2.provider = "codex";
    codexReq2.prompt = "second turn";
    codexReq2.cwd = ".";
    std::string err2;
    RT_CHECK(pool.startPrompt("pool-codex", codexReq2, err2));
    RT_CHECK(!codexSent.empty() && codexSent.back()["method"] == "turn/start");
    const int codexTurn2Id = codexSent.back()["id"].asInt();
    codexDriver->feedOutputForTesting(
        JsonValue::object({{"id", codexTurn2Id}, {"result", JsonValue::object({{"turn", JsonValue::object({{"id", "pool-turn-2"}})}})}}).dump() + "\n" +
        JsonValue::object({{"method", "turn/started"}, {"params", JsonValue::object({{"turn", JsonValue::object({{"id", "pool-turn-2"}})}})}}).dump() + "\n");
    RT_CHECK(pool.interrupt("pool-codex"));
    RT_CHECK(!codexSent.empty() && codexSent.back()["method"] == "turn/interrupt");

    pool.stopSession("pool-claude");
    RT_CHECK(pool.activeDriverCount() == 1);
    pool.stopAll();
    RT_CHECK(pool.activeDriverCount() == 0);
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

    if (!testTerminalAttachDetachReplayAcrossClients()) return 1;
    std::fprintf(stdout, "PASS testTerminalAttachDetachReplayAcrossClients\n");

    if (!testAgentSessionPoolHeadlessConcurrency()) return 1;
    std::fprintf(stdout, "PASS testAgentSessionPoolHeadlessConcurrency\n");

    // Regression tests for security, concurrency, and lifecycle fixes.
    auto testEncodeFrameRejectsOversized = []() -> bool {
        castor::protocol::Frame huge;
        huge.type = castor::protocol::FrameType::TerminalOutput;
        huge.payload.resize(castor::protocol::kMaxFramePayloadBytes + 1, 0x41);
        bool threw = false;
        try {
            (void)castor::protocol::encodeFrame(huge);
        } catch (const std::length_error &) {
            threw = true;
        }
        RT_CHECK(threw);
        return true;
    };
    if (!testEncodeFrameRejectsOversized()) return 1;
    std::fprintf(stdout, "PASS testEncodeFrameRejectsOversized\n");

    auto testDuplicateCustomIdAndPreSubBuffer = []() -> bool {
        castor::runtime::SessionRegistry reg;
        std::string err1;
        const auto first = reg.createTerminalSession("First", "", 80, 24, "", false, err1, "dup-term");
        RT_CHECK(!first.id.empty() && err1.empty());

        std::string err2;
        const auto second = reg.createTerminalSession("Second", "", 80, 24, "", false, err2, "dup-term");
        RT_CHECK(second.id.empty() && !err2.empty());

        // Chat create with colliding customId preserves the live terminal without overwriting.
        const auto chatAttempt = reg.createChatSession("Collide", "", "", "openai", "dup-term");
        RT_CHECK(chatAttempt.id == "dup-term");
        RT_CHECK(chatAttempt.kind == castor::runtime::SessionKind::Terminal);

        // Pre-subscription output buffer flushes in order on sink attach.
        const std::string early = "early-output-123";
        reg.pushTerminalOutput(first.streamId,
                               reinterpret_cast<const std::uint8_t *>(early.data()),
                               early.size());
        std::string received;
        reg.registerTerminalSink(
            first.streamId,
            55,
            [&](std::uint32_t sid, const std::uint8_t *data, std::size_t len) {
                if (sid == first.streamId) {
                    received.append(reinterpret_cast<const char *>(data), len);
                }
            },
            8);
        RT_CHECK(received == "early-ou");
        reg.grantFlowCredit(first.streamId, 55, 16);
        RT_CHECK(received == early);
        return true;
    };
    if (!testDuplicateCustomIdAndPreSubBuffer()) return 1;
    std::fprintf(stdout, "PASS testDuplicateCustomIdAndPreSubBuffer\n");

    auto testFastExitingTerminalRecordsExit = []() -> bool {
#ifdef _WIN32
        castor::runtime::SessionRegistry reg;
        std::string err;
        const auto term = reg.createTerminalSession(
            "FastExit", "", 80, 24, "cmd.exe /c exit 0", true, err, "fast-exit-term");
        RT_CHECK(!term.id.empty() && err.empty());

        bool sawTerminalState = false;
        bool sawExitEvent = false;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        while (std::chrono::steady_clock::now() < deadline) {
            const auto rec = reg.getSession(term.id);
            if (rec.has_value() && rec->status != "starting" && rec->status != "running") {
                sawTerminalState = true;
            }
            const auto events = reg.replayEvents(term.id, 0);
            for (const auto &ev : events) {
                if (ev.type == "terminal.exit") {
                    sawExitEvent = true;
                }
            }
            if (sawTerminalState && sawExitEvent) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        RT_CHECK(sawTerminalState);
        RT_CHECK(sawExitEvent);

        // Verify ConPTY merges fresh registry env with process env and deduplicates PATH segments.
        const auto envDir = makeTempDir("conpty_env");
        const auto outFile = envDir / "env_out.txt";
        const auto probeFile = envDir / "probe.cmd";
        writeAllFile(
            probeFile,
            "@echo off\r\n"
            ">env_out.txt echo TERM=%TERM%\r\n"
            ">>env_out.txt echo COLORTERM=%COLORTERM%\r\n"
            ">>env_out.txt echo TERM_PROGRAM=%TERM_PROGRAM%\r\n"
            ">>env_out.txt echo FORCE_COLOR=%FORCE_COLOR%\r\n"
            ">>env_out.txt echo WT_SESSION=%WT_SESSION%\r\n"
            ">>env_out.txt echo INJECTED=%CASTOR_TEST_INJECTED%\r\n"
            ">>env_out.txt echo PATH_VAL=%PATH%\r\n");

        const DWORD savedPathLen = GetEnvironmentVariableW(L"PATH", nullptr, 0);
        std::wstring savedPath(savedPathLen > 0 ? savedPathLen : 1, L'\0');
        if (savedPathLen > 0) {
            const DWORD w = GetEnvironmentVariableW(L"PATH", savedPath.data(), savedPathLen);
            savedPath.resize(w);
        } else {
            savedPath.clear();
        }
        struct EnvGuard {
            std::wstring prevPath;
            bool hadPath;
            ~EnvGuard() {
                SetEnvironmentVariableW(L"CASTOR_TEST_INJECTED", nullptr);
                SetEnvironmentVariableW(L"PATH", hadPath ? prevPath.c_str() : nullptr);
            }
        } envGuard{savedPath, savedPathLen > 0};

        const std::string tag = "C:\\castor_env_merge_" + std::to_string(GetCurrentProcessId());
        const std::wstring tagW(tag.begin(), tag.end());
        const std::wstring reducedPath = L"C:\\Windows\\System32;" + tagW + L";" + tagW + L"\\";
        SetEnvironmentVariableW(L"CASTOR_TEST_INJECTED", L"castor-survives-merge");
        SetEnvironmentVariableW(L"PATH", reducedPath.c_str());

        std::string envErr;
        const auto envTerm = reg.createTerminalSession(
            "EnvProbe", envDir.string(), 120, 30, "cmd.exe /c .\\probe.cmd", true, envErr, "env-probe-term");
        RT_CHECK(!envTerm.id.empty() && envErr.empty());

        const auto envDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        while (std::chrono::steady_clock::now() < envDeadline) {
            const auto rec = reg.getSession(envTerm.id);
            std::error_code ec;
            if (rec.has_value() && rec->status != "starting" && rec->status != "running" &&
                std::filesystem::exists(outFile, ec)) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }

        const std::string envOut = readAllFile(outFile);
        RT_CHECK(envOut.find("TERM=xterm-256color") != std::string::npos);
        RT_CHECK(envOut.find("COLORTERM=truecolor") != std::string::npos);
        RT_CHECK(envOut.find("TERM_PROGRAM=Castor") != std::string::npos);
        RT_CHECK(envOut.find("FORCE_COLOR=1") != std::string::npos);
        RT_CHECK(envOut.find("INJECTED=castor-survives-merge") != std::string::npos);
        const std::size_t wtPos = envOut.find("WT_SESSION=");
        RT_CHECK(wtPos != std::string::npos);
        const std::size_t wtEnd = envOut.find_first_of("\r\n", wtPos);
        const std::string wtVal = envOut.substr(wtPos + 11, wtEnd == std::string::npos ? wtEnd : wtEnd - (wtPos + 11));
        RT_CHECK(wtVal.size() >= 32);

        const std::size_t pathPos = envOut.find("PATH_VAL=");
        RT_CHECK(pathPos != std::string::npos);
        std::string pathVal = envOut.substr(pathPos + 9);
        for (char &ch : pathVal) {
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        }
        std::string tagLower = tag;
        for (char &ch : tagLower) {
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        }
        std::size_t tagCount = 0;
        for (std::size_t pos = pathVal.find(tagLower); pos != std::string::npos;
             pos = pathVal.find(tagLower, pos + tagLower.size())) {
            ++tagCount;
        }
        RT_CHECK(tagCount == 1);

        std::error_code rmEc;
        std::filesystem::remove_all(envDir, rmEc);
#endif
        return true;
    };
    if (!testFastExitingTerminalRecordsExit()) return 1;
    std::fprintf(stdout, "PASS testFastExitingTerminalRecordsExit\n");

    auto testSecurityRbacAsyncWaitAndSingleInstance = []() -> bool {
#ifdef _WIN32
        castor::runtime::Scheduler sched(4);
        castor::core::Libgit2Service git;
        castor::runtime::SessionRegistry sessions;
        const std::string rootToken = castor::protocol::generateCapabilityToken();
        const std::string pipeName = R"(\\.\pipe\castor-sec-test-)" +
                                     std::to_string(GetCurrentProcessId()) + "-" +
                                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());

        castor::orchestration::Orchestrator orch({}, rootToken);
        const auto childTask = orch.spawn(rootToken, castor::orchestration::SpawnRequest{
            .prompt = "Scoped worker",
            .mode = castor::orchestration::OrchestrationMode::Attached,
            .agentType = "codex",
        });
        RT_CHECK(childTask.ok && !childTask.task.scopedToken.empty());
        const std::string childToken = childTask.task.scopedToken;

        castor::runtime::IpcServerConfig cfg;
        cfg.endpoint = pipeName;
        cfg.token = rootToken;
        cfg.instanceName = "sec-test";

        castor::runtime::IpcServer server(sched, sessions, git, cfg);
        server.setExtraTokenValidator([&orch](std::string_view tok) { return orch.hasToken(tok); });
        server.setConnectionClosedHook([&orch](std::uint64_t cid) { orch.cancelWaitsForOwner(cid); });
        for (const char *m : {"orch.spawn", "orch.status", "orch.stop"}) {
            const std::string method(m);
            server.registerRpcHandler(method, [&orch, method](const JsonValue &params, const std::string &tok) {
                return orch.handleRpc(method, params, tok);
            });
        }
        server.registerAsyncRpcHandler(
            "orch.wait",
            [&orch](const JsonValue &params,
                    const std::string &tok,
                    std::uint64_t cid,
                    castor::runtime::IpcServer::AsyncRpcCallback done) {
                std::vector<std::string> ids;
                if (params.contains("taskIds") && params["taskIds"].isArray()) {
                    for (const auto &v : params["taskIds"].asArray()) {
                        if (v.isString()) ids.push_back(v.asString());
                    }
                }
                const auto timeoutMs = static_cast<std::uint32_t>(params.getUInt64("timeoutMs", 0));
                orch.waitAsync(
                    tok, ids, timeoutMs, true,
                    [done](const castor::orchestration::WaitResult &r) {
                        if (!r.ok) {
                            done(JsonValue::object({{"error", JsonValue::object({{"code", r.rpcCode},
                                                                                 {"message", r.errorMessage},
                                                                                 {"data", JsonValue::object({{"errorCode", r.errorCode}})}})}}));
                            return;
                        }
                        JsonValue tasks = JsonValue::array();
                        for (const auto &t : r.tasks) tasks.append(t.toJson(false));
                        done(JsonValue::object({{"timedOut", r.timedOut}, {"wakeReason", r.wakeReason}, {"tasks", std::move(tasks)}}));
                    },
                    cid);
            });
        server.setStopHandler([&]() {
            asio::post(sched.ioContext(), [&]() {
                orch.shutdown();
                server.stop();
                sched.stop();
            });
        });

        std::string err1;
        RT_CHECK(server.start(err1));

        // P0-5: Second server on the same endpoint must fail immediately without harming live server.
        {
            castor::runtime::Scheduler sched2(1);
            castor::runtime::SessionRegistry sess2;
            castor::core::Libgit2Service git2;
            castor::runtime::IpcServer dupServer(sched2, sess2, git2, cfg);
            std::string dupErr;
            const auto t0 = std::chrono::steady_clock::now();
            const bool dupStarted = dupServer.start(dupErr);
            const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::steady_clock::now() - t0)
                                       .count();
            RT_CHECK(!dupStarted);
            RT_CHECK(!dupErr.empty());
            RT_CHECK(elapsedMs < 500);
        }

        std::atomic<bool> ok{false};
        std::thread tester([&]() {
            auto run = [&]() -> bool {
                // P0-1: Malformed Hello JSON types rejected cleanly, server stays alive.
                {
                    castor::ipc::PipeEndpointConfig badCfg;
                    badCfg.pipePath = pipeName;
                    castor::ipc::WinPipeClient bad(badCfg);
                    std::string badErr;
                    bool timedOut = false;
                    RT_CHECK(bad.connect(badErr));
                    const std::string badHello = R"({"version":"2","token":123})";
                    RT_CHECK(bad.sendFrame(
                        makeProtocolFrame(castor::protocol::FrameType::Hello, badHello), badErr));
                    const auto f = bad.recvFrame(5000, timedOut, badErr);
                    RT_CHECK(f.has_value() && f->type == castor::protocol::FrameType::Error);
                    const auto closed = bad.recvFrame(5000, timedOut, badErr);
                    RT_CHECK(!closed.has_value() && !timedOut);
                }

                // Root client confirms daemon survived malformed Hello.
                castor::ipc::PipeEndpointConfig rootCfg;
                rootCfg.pipePath = pipeName;
                rootCfg.token = rootToken;
                castor::ipc::WinPipeClient rootCli(rootCfg);
                std::string connErr;
                RT_CHECK(rootCli.connect(connErr));
                RT_CHECK(rootCli.hello("root-check", connErr));
                const auto pingRes = rootCli.rpcCall("runtime.ping", JsonValue::object());
                RT_CHECK(pingRes.ok && pingRes.result["ok"] == true);

                // P0-2 + P0-3: Scoped child token authenticates, denied on built-ins & streams & orch.spawn.
                castor::ipc::PipeEndpointConfig childCfg;
                childCfg.pipePath = pipeName;
                childCfg.token = childToken;
                castor::ipc::WinPipeClient childCli(childCfg);
                RT_CHECK(childCli.connect(connErr));
                RT_CHECK(childCli.hello("scoped-child", connErr));

                for (const char *deniedMethod : {"runtime.stop", "runtime.status", "session.create", "terminal.create", "git.status"}) {
                    const auto denied = childCli.rpcCall(deniedMethod, JsonValue::object());
                    RT_CHECK(!denied.ok);
                    RT_CHECK(denied.errorCodeStr == "ERR_UNAUTHORIZED");
                }
                const auto childPing = childCli.rpcCall("runtime.ping", JsonValue::object());
                RT_CHECK(childPing.ok);

                // Scoped token attempting grandchild spawn (even with spoofed callerToken) is rejected.
                const auto spawnDenied = childCli.rpcCall(
                    "orch.spawn",
                    JsonValue::object({{"prompt", "Grandchild"}, {"callerToken", rootToken}}));
                RT_CHECK(!spawnDenied.ok);
                RT_CHECK(spawnDenied.errorCodeStr == "ERR_MAX_DEPTH_EXCEEDED");

                // Scoped token denied on Subscribe frame.
                castor::protocol::Frame subFrame;
                subFrame.type = castor::protocol::FrameType::Subscribe;
                const std::string subBody = R"({"sessionId":"any"})";
                subFrame.payload.assign(subBody.begin(), subBody.end());
                RT_CHECK(childCli.sendFrame(subFrame, connErr));
                bool timedOut = false;
                const auto subResp = childCli.recvFrame(2000, timedOut, connErr);
                RT_CHECK(subResp.has_value() && subResp->type == castor::protocol::FrameType::Error);
                childCli.disconnect();

                // P0-4: 8 concurrent orch.wait RPCs on 4-thread Scheduler must NOT starve orch.status/stop.
                std::vector<std::thread> waiters;
                std::atomic<int> waitsCompleted{0};
                for (int i = 0; i < 8; ++i) {
                    waiters.emplace_back([&]() {
                        castor::ipc::WinPipeClient w(rootCfg);
                        std::string e;
                        if (!w.connect(e) || !w.hello("waiter", e)) return;
                        const auto wr = w.rpcCall(
                            "orch.wait",
                            JsonValue::object({{"taskIds", JsonValue::array({childTask.task.taskId})}, {"timeoutMs", 10000}}),
                            15000);
                        if (wr.ok && !wr.result.getBool("timedOut", true)) {
                            waitsCompleted.fetch_add(1, std::memory_order_release);
                        }
                    });
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(150));

                const auto stStart = std::chrono::steady_clock::now();
                const auto stRes = rootCli.rpcCall("orch.status", JsonValue::object({{"taskId", childTask.task.taskId}}), 3000);
                const auto stMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now() - stStart)
                                      .count();
                RT_CHECK(stRes.ok && stMs < 2000);

                const auto stopTaskRes = rootCli.rpcCall("orch.stop", JsonValue::object({{"taskId", childTask.task.taskId}}), 3000);
                RT_CHECK(stopTaskRes.ok && stopTaskRes.result["task"]["state"] == "stopped");

                for (auto &t : waiters) t.join();
                RT_CHECK(waitsCompleted.load(std::memory_order_acquire) == 8);

                const auto stopRuntime = rootCli.rpcCall("runtime.stop", JsonValue::object(), 3000);
                RT_CHECK(stopRuntime.ok);
                return true;
            };
            ok.store(run(), std::memory_order_release);
            if (!ok.load(std::memory_order_acquire)) {
                orch.shutdown();
                server.stop();
                sched.stop();
            }
        });

        sched.run();
        tester.join();
        RT_CHECK(ok.load(std::memory_order_acquire));
#endif
        return true;
    };
    if (!testSecurityRbacAsyncWaitAndSingleInstance()) return 1;
    std::fprintf(stdout, "PASS testSecurityRbacAsyncWaitAndSingleInstance\n");

    auto testTerminalRpcExtendedSurface = []() -> bool {
#ifdef _WIN32
        castor::runtime::Scheduler sched(4);
        castor::core::Libgit2Service git;
        castor::runtime::SessionRegistry sessions;

        const std::string token = castor::protocol::generateCapabilityToken();
        const std::string pipeName = R"(\\.\pipe\castor-termrpc-test-)" +
                                     std::to_string(GetCurrentProcessId()) + "-" +
                                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());

        castor::runtime::IpcServerConfig cfg;
        cfg.endpoint = pipeName;
        cfg.token = token;
        cfg.instanceName = "termrpc-test";

        castor::runtime::IpcServer server(sched, sessions, git, cfg);
        server.setStopHandler([&]() {
            server.stop();
            sched.stop();
        });

        std::string startErr;
        RT_CHECK(server.start(startErr));

        std::atomic<bool> ok{false};
        std::thread tester([&]() {
            auto run = [&]() -> bool {
                castor::ipc::PipeEndpointConfig cliCfg;
                cliCfg.pipePath = pipeName;
                cliCfg.token = token;
                castor::ipc::WinPipeClient cli(cliCfg);
                std::string err;
                RT_CHECK(cli.connect(err));
                RT_CHECK(cli.hello("termrpc-tester", err));

                const auto created = cli.rpcCall(
                    "terminal.create",
                    JsonValue::object({
                        {"workspace", "ws-alpha"},
                        {"title", "Server"},
                        {"slot", "srv"},
                        {"command", "echo hi"},
                        {"spawnPty", false},
                    }),
                    5000);
                RT_CHECK(created.ok);
                const std::string id1 = created.result.getString("id");
                const auto stream1 = static_cast<std::uint32_t>(created.result.getUInt64("streamId", 0));
                RT_CHECK(!id1.empty() && stream1 > 0);
                RT_CHECK(created.result.getString("outcome") == "created");
                RT_CHECK(created.result.getString("workspaceId") == "ws-alpha");
                RT_CHECK(created.result.getString("slot") == "srv");

                const auto conflict = cli.rpcCall(
                    "terminal.create",
                    JsonValue::object({{"workspace", "ws-alpha"}, {"slot", "srv"}, {"spawnPty", false}}),
                    5000);
                RT_CHECK(!conflict.ok && conflict.errorCodeStr == "ERR_TERMINAL_IN_USE");

                const auto reused = cli.rpcCall(
                    "terminal.create",
                    JsonValue::object({{"workspace", "ws-alpha"}, {"slot", "srv"}, {"reuse", true}, {"spawnPty", false}}),
                    5000);
                RT_CHECK(reused.ok && reused.result.getString("id") == id1);
                RT_CHECK(reused.result.getString("outcome") == "reused");

                const std::string sample = "\x1b[32mline1\x1b[0m\r\nline2\r\nline3\r\n";
                sessions.pushTerminalOutput(stream1, reinterpret_cast<const std::uint8_t *>(sample.data()), sample.size());

                const auto showRes = cli.rpcCall("terminal.show", JsonValue::object({{"sessionId", id1}}), 5000);
                RT_CHECK(showRes.ok && showRes.result["tail"].size() == 3);
                RT_CHECK(showRes.result["tail"][0].asString() == "line1");

                const auto readRes = cli.rpcCall(
                    "terminal.read",
                    JsonValue::object({{"sessionId", id1}, {"cursor", 1}, {"limit", 1}}),
                    5000);
                RT_CHECK(readRes.ok && readRes.result["tail"].size() == 1);
                RT_CHECK(readRes.result["tail"][0].asString() == "line2");
                RT_CHECK(readRes.result.getBool("limited", false));
                RT_CHECK(readRes.result.getUInt64("nextCursor", 0) == 2);
                RT_CHECK(readRes.result.getString("source") == "stream");

                const auto screenRes = cli.rpcCall(
                    "terminal.read",
                    JsonValue::object({{"sessionId", id1}, {"screen", true}}),
                    5000);
                RT_CHECK(screenRes.ok && screenRes.result.getString("source") == "screen-unavailable");

                const auto renamed = cli.rpcCall(
                    "terminal.rename",
                    JsonValue::object({{"sessionId", id1}, {"title", "ApiServer"}}),
                    5000);
                RT_CHECK(renamed.ok && renamed.result.getString("title") == "ApiServer");

                const auto switched = cli.rpcCall("terminal.switch", JsonValue::object({{"sessionId", id1}}), 5000);
                RT_CHECK(switched.ok && switched.result.getString("sessionId") == id1);

                const auto listRes = cli.rpcCall(
                    "terminal.list",
                    JsonValue::object({{"workspace", "ws-alpha"}, {"includeVisualLayouts", true}}),
                    5000);
                RT_CHECK(listRes.ok && listRes.result["terminals"].size() == 1);
                RT_CHECK(listRes.result["sessions"].size() == 1);
                RT_CHECK(listRes.result["visualLayouts"].isArray());

                const auto waitTimeout = cli.rpcCall(
                    "terminal.wait",
                    JsonValue::object({{"sessionId", id1}, {"for", "exit"}, {"timeoutMs", 80}}),
                    3000);
                RT_CHECK(waitTimeout.ok && waitTimeout.result.getBool("timedOut", false));
                RT_CHECK(waitTimeout.result.getString("wakeReason") == "timeout");

                const auto waitIdle = cli.rpcCall(
                    "terminal.wait",
                    JsonValue::object({{"sessionId", id1}, {"for", "tui-idle"}, {"timeoutMs", 1500}}),
                    3000);
                RT_CHECK(waitIdle.ok && !waitIdle.result.getBool("timedOut", true));
                RT_CHECK(waitIdle.result.getString("wakeReason") == "tui-idle");

                const auto restarted = cli.rpcCall(
                    "terminal.create",
                    JsonValue::object({{"workspace", "ws-alpha"}, {"slot", "srv"}, {"restart", true}, {"spawnPty", false}}),
                    5000);
                RT_CHECK(restarted.ok && restarted.result.getString("outcome") == "restarted");
                const std::string id2 = restarted.result.getString("id");
                RT_CHECK(id2 != id1);

                const auto closeAll = cli.rpcCall(
                    "terminal.close",
                    JsonValue::object({{"workspace", "ws-alpha"}, {"all", true}}),
                    5000);
                RT_CHECK(closeAll.ok && closeAll.result.getInt("closedCount", 0) == 2);

                const auto stopRes = cli.rpcCall("runtime.stop", JsonValue::object(), 3000);
                RT_CHECK(stopRes.ok);
                return true;
            };
            ok.store(run(), std::memory_order_release);
            if (!ok.load(std::memory_order_acquire)) {
                server.stop();
                sched.stop();
            }
        });

        sched.run();
        tester.join();
        RT_CHECK(ok.load(std::memory_order_acquire));
#endif
        return true;
    };
    if (!testTerminalRpcExtendedSurface()) return 1;
    std::fprintf(stdout, "PASS testTerminalRpcExtendedSurface\n");

    return 0;
}
