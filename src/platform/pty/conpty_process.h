#pragma once

#include "platform/pty/pty_process.h"
#include "platform/pty/win_conpty_raw.h"

/**
 * Qt PtyProcess adapter backed by castor::platform::WinConPtyRaw.
 */
class ConPtyProcess final : public PtyProcess {
public:
    ConPtyProcess() = default;
    ~ConPtyProcess() override { stop(); }

    ConPtyProcess(const ConPtyProcess &) = delete;
    ConPtyProcess &operator=(const ConPtyProcess &) = delete;

    bool start(const QString &command,
               const QString &workingDir,
               int cols,
               int rows,
               OutputCallback onOutput,
               ExitCallback onExit,
               const QMap<QString, QString> &extraEnv = {}) override;

    void write(const char *data, size_t len) override;
    void sendInterrupt() override;
    void resize(int cols, int rows) override;
    void stop() override;
    bool isRunning() const override;

private:
    castor::platform::WinConPtyRaw m_raw;
};
