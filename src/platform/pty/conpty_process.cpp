#include "platform/pty/conpty_process.h"

#include <QByteArray>
#include <cstdint>
#include <string>
#include <utility>

#ifdef Q_OS_WIN
std::unique_ptr<PtyProcess> createPlatformPty()
{
    return std::make_unique<ConPtyProcess>();
}
#endif

bool ConPtyProcess::start(const QString &command,
                          const QString &workingDir,
                          int cols,
                          int rows,
                          OutputCallback onOutput,
                          ExitCallback onExit,
                          const QMap<QString, QString> &extraEnv)
{
    castor::platform::WinConPtyRaw::EnvList env;
    env.reserve(static_cast<std::size_t>(extraEnv.size()));
    for (auto it = extraEnv.cbegin(); it != extraEnv.cend(); ++it) {
        if (!it.key().isEmpty()) {
            env.emplace_back(it.key().toUtf8().toStdString(), it.value().toUtf8().toStdString());
        }
    }

    castor::platform::WinConPtyRaw::OutputCallback rawOutput;
    if (onOutput) {
        rawOutput = [cb = std::move(onOutput)](const std::uint8_t *data, std::size_t len) {
            cb(reinterpret_cast<const char *>(data), len);
        };
    }

    std::string errorOut;
    return m_raw.start(command.toUtf8().toStdString(),
                       workingDir.toUtf8().toStdString(),
                       cols,
                       rows,
                       std::move(rawOutput),
                       std::move(onExit),
                       errorOut,
                       env);
}

void ConPtyProcess::write(const char *data, size_t len)
{
    if (!data || len == 0) {
        return;
    }
    m_raw.write(reinterpret_cast<const std::uint8_t *>(data), len);
}

void ConPtyProcess::sendInterrupt()
{
    m_raw.sendInterrupt();
}

void ConPtyProcess::resize(int cols, int rows)
{
    m_raw.resize(cols, rows);
}

void ConPtyProcess::stop()
{
    m_raw.stop();
}

bool ConPtyProcess::isRunning() const
{
    return m_raw.isRunning();
}
