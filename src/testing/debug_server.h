#pragma once

#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QTcpServer>

class AgentBridge;

namespace castor::platform {
class WindowHost;
}

// Localhost-only JSON-lines UI automation bridge backed by Qt6Test.
// Instantiated strictly when `--debug-port <port>` is passed on the CLI.
class CastorDebugServer : public QObject {
    Q_OBJECT

  public:
    CastorDebugServer(QQuickWindow *window, castor::platform::WindowHost *windowHost,
                      AgentBridge *agentBridge, const QString &dataDir, const QString &workDir,
                      QObject *parent = nullptr);
    ~CastorDebugServer() override;

    bool listen(quint16 port);
    quint16 serverPort() const { return m_server.serverPort(); }

  private slots:
    void onNewConnection();

  private:
    QByteArray handleRequest(const QByteArray &line);
    QQuickItem *findItem(const QString &selector) const;
    QVariantList collectTree(QQuickItem *item) const;
    bool clickItem(QQuickItem *item, QString &err, Qt::MouseButton button = Qt::LeftButton);
    bool sendKeyToItem(QQuickItem *item, const QString &keyName, const QStringList &mods,
                       QString &err);
    bool typeTextToItem(QQuickItem *item, const QString &text, QString &err);

    QTcpServer m_server;
    QPointer<QQuickWindow> m_window;
    QPointer<castor::platform::WindowHost> m_windowHost;
    QPointer<AgentBridge> m_agentBridge;
    QString m_dataDir;
    QString m_workDir;
};
