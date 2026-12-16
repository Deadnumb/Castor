#pragma once

#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QTcpServer>

class AgentBridge;
class WinAcrylicController;

// Zero-overhead local JSON-lines automation bridge (Qt6Test-backed CDP equivalent for Qt Quick).
// Only instantiated when `--debug-port <port>` is explicitly passed on the CLI.
class CastorDebugServer : public QObject {
    Q_OBJECT

public:
    CastorDebugServer(QQuickWindow *window,
                      WinAcrylicController *acrylic,
                      AgentBridge *agentBridge,
                      const QString &dataDir,
                      const QString &workDir,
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
    bool clickItem(QQuickItem *item, QString &err);
    bool sendKeyToItem(QQuickItem *item, const QString &keyName, const QStringList &mods, QString &err);
    bool typeTextToItem(QQuickItem *item, const QString &text, QString &err);

    QTcpServer m_server;
    QPointer<QQuickWindow> m_window;
    QPointer<WinAcrylicController> m_acrylic;
    QPointer<AgentBridge> m_agentBridge;
    QString m_dataDir;
    QString m_workDir;
};
