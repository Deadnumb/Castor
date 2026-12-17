#pragma once

#include <QMap>
#include <QString>
#include <cstddef>
#include <functional>
#include <memory>

/**
 * Platform-independent pseudo-terminal (PTY) process interface.
 *
 * Threading: onOutput and onExit are invoked from an internal reader thread.
 * write(), sendInterrupt(), resize(), and stop() are safe to call from the GUI
 * or controller thread.
 */
class PtyProcess {
public:
    using OutputCallback = std::function<void(const char *data, size_t len)>;
    using ExitCallback = std::function<void(int exitCode)>;

    virtual ~PtyProcess() = default;

    virtual bool start(const QString &command,
                       const QString &workingDir,
                       int cols,
                       int rows,
                       OutputCallback onOutput,
                       ExitCallback onExit,
                       const QMap<QString, QString> &extraEnv = {}) = 0;

    virtual void write(const char *data, size_t len) = 0;
    virtual void sendInterrupt() = 0;
    virtual void resize(int cols, int rows) = 0;
    virtual void stop() = 0;
    virtual bool isRunning() const = 0;
};

std::unique_ptr<PtyProcess> createPlatformPty();
