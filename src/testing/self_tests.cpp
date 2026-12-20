#include "self_tests.h"

#include "runtime/drivers/codex_driver.h"
#include "platform/pty/pty_process.h"
#include "app/terminal/terminal_buffer.h"

#include <QDir>
#include <QFile>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QTextStream>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace castor::testing {

int runHeadlessTerminalSelfTest()
{
    TerminalBuffer buf(100, 30);
    auto pty = createPlatformPty();

    buf.setReplyCallback([&pty](const std::string &r) {
        pty->write(r.data(), r.size());
    });

    auto dumpText = [&buf]() {
        return buf.extractText(0, 0, 99, 29);
    };

    auto waitFor = [&](const QString &needle, int timeoutMs) -> bool {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < deadline) {
            if (dumpText().contains(needle)) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        return false;
    };

    if (!pty->start(QString(), QDir::currentPath(), 100, 30,
                    [&buf](const char *d, size_t n) { buf.feed(d, n); },
                    [](int) {})) {
        std::fprintf(stderr, "FAIL: PtyProcess::start failed\n");
        return 1;
    }

    // Wait for the login shell prompt to settle before sending test commands.
    std::this_thread::sleep_for(std::chrono::milliseconds(1800));

    // Verify typing + 3x Backspace (\x7f) + Enter (\r).
    const char *cmd1 = "echo \"CASTOR_BS_OK\"XXX\x7f\x7f\x7f\r";
    pty->write(cmd1, std::strlen(cmd1));
    const bool bsOk = waitFor(QStringLiteral("CASTOR_BS_OK"), 4000) &&
                      !dumpText().contains(QStringLiteral("CASTOR_BS_OKXXX"));

    // Verify Ctrl+C (\x03) interrupts a blocking command cleanly.
    const char *cmd2 = "ping -t 127.0.0.1\r";
    pty->write(cmd2, std::strlen(cmd2));
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    pty->sendInterrupt();
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    const char *cmd3 = "echo \"CASTOR_CTRLC_OK\"\r";
    pty->write(cmd3, std::strlen(cmd3));
    const bool ctrlCOk = waitFor(QStringLiteral("CASTOR_CTRLC_OK"), 4000);

    // Probe installed agent CLIs inside the PTY.
    const char *cmd4 = "codex --version; claude --version\r";
    pty->write(cmd4, std::strlen(cmd4));
    const bool cliOk = waitFor(QStringLiteral("codex-cli"), 5000) ||
                       waitFor(QStringLiteral("Claude Code"), 5000);

    pty->stop();

    QFile f(QDir::temp().filePath(QStringLiteral("castor_selftest_result.txt")));
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        QTextStream ts(&f);
        ts << "BACKSPACE_TEST=" << (bsOk ? "PASS" : "FAIL") << "\n";
        ts << "CTRL_C_TEST=" << (ctrlCOk ? "PASS" : "FAIL") << "\n";
        ts << "AGENT_CLI_TEST=" << (cliOk ? "PASS" : "FAIL") << "\n";
        ts << "=== SCREEN SNAPSHOT ===\n";
        ts << dumpText() << "\n";
    }

    return (bsOk && ctrlCOk) ? 0 : 2;
}

int runCodexHandshakeSelfTest(const QString &workingDir)
{
    std::string program;
    std::vector<std::string> prefixArgs;
    if (!CodexDriver::resolveCodexInvocation(program, prefixArgs)) {
        std::fprintf(stderr, "FAIL: codex binary not found\n");
        return 1;
    }

    CodexDriver driver;
    std::mutex mu;
    std::condition_variable cv;
    bool done = false;
    bool ok = false;
    std::string tid;
    std::string model;
    std::string errMsg;

    driver.onThreadOpened = [&](const std::string &t, const std::string &m) {
        std::lock_guard<std::mutex> lock(mu);
        if (!done) {
            ok = !t.empty();
            tid = t;
            model = m;
            done = true;
            cv.notify_one();
        }
    };
    driver.onErrorOccurred = [&](const std::string &e) {
        std::lock_guard<std::mutex> lock(mu);
        if (!done) {
            errMsg = e;
            done = true;
            cv.notify_one();
        }
    };

    const QByteArray cwdUtf8 = workingDir.toUtf8();
    if (driver.ensureStarted(std::string(cwdUtf8.constData(), static_cast<std::size_t>(cwdUtf8.size())))) {
        std::unique_lock<std::mutex> lock(mu);
        if (!cv.wait_for(lock, std::chrono::seconds(12), [&]() { return done; })) {
            errMsg = "handshake timed out (12s)";
        }
    }
    driver.stop();

    QByteArray joinedPrefix;
    for (std::size_t i = 0; i < prefixArgs.size(); ++i) {
        if (i > 0) joinedPrefix += ' ';
        joinedPrefix += QByteArray(prefixArgs[i].data(), static_cast<qsizetype>(prefixArgs[i].size()));
    }

    QFile out(QDir::temp().filePath(QStringLiteral("castor_codex_handshake.txt")));
    if (out.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        QByteArray report;
        report += "OK=" + QByteArray(ok ? "true" : "false") + "\n";
        report += "PROGRAM=" + QByteArray(program.data(), static_cast<qsizetype>(program.size())) + "\n";
        report += "PREFIX_ARGS=" + joinedPrefix + "\n";
        report += "THREAD_ID=" + QByteArray(tid.data(), static_cast<qsizetype>(tid.size())) + "\n";
        report += "MODEL=" + QByteArray(model.data(), static_cast<qsizetype>(model.size())) + "\n";
        report += "ERROR=" + QByteArray(errMsg.data(), static_cast<qsizetype>(errMsg.size())) + "\n";
        out.write(report);
    }

    return ok ? 0 : 2;
}

int runHeadlessQmlCheck(QQmlApplicationEngine &engine, const QUrl &qmlUrl, const QString &logDir)
{
    auto appendLog = [&logDir](const QString &line) {
        QDir().mkpath(logDir);
        QFile f(QDir(logDir).filePath(QStringLiteral("castor_qml.log")));
        if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
            QTextStream ts(&f);
            ts << line << "\n";
        }
    };

    QQmlComponent comp(&engine, qmlUrl);
    if (comp.isError()) {
        for (const auto &err : comp.errors()) {
            appendLog(err.toString());
        }
        return 2;
    }

    QObject *rootObj = comp.create();
    if (!rootObj || comp.isError()) {
        for (const auto &err : comp.errors()) {
            appendLog(err.toString());
        }
        delete rootObj;
        return 3;
    }

    delete rootObj;
    return 0;
}

} // namespace castor::testing
