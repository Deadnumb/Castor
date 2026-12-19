#pragma once

#include <QString>
#include <QUrl>

class QQmlApplicationEngine;

namespace castor::testing {

// Runs a headless ConPTY/PTY + VT parser smoke test without creating any window.
int runHeadlessTerminalSelfTest();

// Runs a synchronous Codex app-server initialize + thread/start handshake probe.
int runCodexHandshakeSelfTest(const QString &workingDir);

// Compiles and instantiates the root QML component offscreen to catch syntax or binding errors.
int runHeadlessQmlCheck(QQmlApplicationEngine &engine, const QUrl &qmlUrl, const QString &logDir);

} // namespace castor::testing
