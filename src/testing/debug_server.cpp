#include "debug_server.h"

#include "app/bridge/agent_bridge.h"
#include "app/terminal/terminal_item.h"
#include "platform/desktop/window_host.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHash>
#include <QHostAddress>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMetaObject>
#include <QPointer>
#include <QQuickItem>
#include <QTcpSocket>
#include <QTest>
#include <QVariant>
#include <QWheelEvent>

namespace {

bool parseKeyCombo(const QString &keyName, const QStringList &mods,
                   Qt::Key &outKey, Qt::KeyboardModifiers &outMods, QString &outText) {
    static const QHash<QString, QString> kAliases = {
        {QStringLiteral("enter"), QStringLiteral("Return")},
        {QStringLiteral("bs"), QStringLiteral("Backspace")},
        {QStringLiteral("esc"), QStringLiteral("Esc")},
        {QStringLiteral("escape"), QStringLiteral("Esc")},
        {QStringLiteral("del"), QStringLiteral("Del")},
        {QStringLiteral("delete"), QStringLiteral("Del")},
        {QStringLiteral("ins"), QStringLiteral("Ins")},
        {QStringLiteral("insert"), QStringLiteral("Ins")},
        {QStringLiteral("pgup"), QStringLiteral("PgUp")},
        {QStringLiteral("pageup"), QStringLiteral("PgUp")},
        {QStringLiteral("pgdn"), QStringLiteral("PgDown")},
        {QStringLiteral("pagedown"), QStringLiteral("PgDown")},
        {QStringLiteral("ctrl"), QStringLiteral("Ctrl")},
        {QStringLiteral("control"), QStringLiteral("Ctrl")},
    };
    const QString trimmedKey = keyName.trimmed();
    if (trimmedKey.isEmpty())
        return false;

    QStringList parts;
    for (const QString &m : mods) {
        const QString t = m.trimmed();
        if (!t.isEmpty())
            parts.append(kAliases.value(t.toLower(), t));
    }
    parts.append(kAliases.value(trimmedKey.toLower(), trimmedKey));

    const QKeySequence seq =
        QKeySequence::fromString(parts.join(QLatin1Char('+')), QKeySequence::PortableText);
    if (!seq.isEmpty()) {
        outKey = seq[0].key();
        outMods = seq[0].keyboardModifiers();
    } else if (trimmedKey.size() == 1) {
        parts.last() = QStringLiteral("A");
        const QKeySequence modSeq =
            QKeySequence::fromString(parts.join(QLatin1Char('+')), QKeySequence::PortableText);
        outMods = modSeq.isEmpty() ? Qt::NoModifier : modSeq[0].keyboardModifiers();
        outKey = static_cast<Qt::Key>(trimmedKey.at(0).toUpper().unicode());
    } else {
        return false;
    }
    if (outKey == Qt::Key_unknown)
        return false;

    if (outMods & Qt::ControlModifier) {
        outText.clear();
    } else {
        switch (outKey) {
        case Qt::Key_Return:
        case Qt::Key_Enter:     outText = QStringLiteral("\r"); break;
        case Qt::Key_Backspace: outText = QStringLiteral("\b"); break;
        case Qt::Key_Tab:       outText = QStringLiteral("\t"); break;
        case Qt::Key_Escape:    outText = QStringLiteral("\x1b"); break;
        case Qt::Key_Space:     outText = QStringLiteral(" "); break;
        default: if (trimmedKey.size() == 1) outText = trimmedKey; break;
        }
    }
    return true;
}

Qt::KeyboardModifiers parseModifiersValue(const QJsonValue &val) {
    Qt::KeyboardModifiers mods = Qt::NoModifier;
    auto applyToken = [&](const QString &raw) {
        const QString t = raw.trimmed().toLower();
        if (t == QLatin1String("shift")) {
            mods |= Qt::ShiftModifier;
        } else if (t == QLatin1String("ctrl") || t == QLatin1String("control")) {
            mods |= Qt::ControlModifier;
        } else if (t == QLatin1String("alt")) {
            mods |= Qt::AltModifier;
        } else if (t == QLatin1String("meta")) {
            mods |= Qt::MetaModifier;
        }
    };
    if (val.isString()) {
        for (const QString &part : val.toString().split(QLatin1Char('+'))) {
            applyToken(part);
        }
    } else if (val.isArray()) {
        for (const QJsonValue &entry : val.toArray()) {
            applyToken(entry.toString());
        }
    }
    return mods;
}

int countTerminals(QQuickItem *item) {
    if (!item)
        return 0;
    int n = qobject_cast<TerminalItem *>(item) ? 1 : 0;
    for (QQuickItem *c : item->childItems()) {
        n += countTerminals(c);
    }
    return n;
}

QQuickItem *findVisualByObjectName(QQuickItem *root, const QString &name) {
    if (!root)
        return nullptr;
    if (root->objectName() == name)
        return root;
    for (QQuickItem *child : root->childItems()) {
        if (QQuickItem *hit = findVisualByObjectName(child, name)) {
            return hit;
        }
    }
    return nullptr;
}

// Fallback selector by visible text ("text=New Task" or bare text match)
QQuickItem *findVisualByText(QQuickItem *root, const QString &label) {
    if (!root || !root->isVisible())
        return nullptr;
    const QVariant textProp = root->property("text");
    if (textProp.isValid() && textProp.toString().trimmed() == label) {
        return root;
    }
    for (QQuickItem *child : root->childItems()) {
        if (QQuickItem *hit = findVisualByText(child, label)) {
            return hit;
        }
    }
    return nullptr;
}

} // namespace

CastorDebugServer::CastorDebugServer(QQuickWindow *window, castor::platform::WindowHost *windowHost,
                                     AgentBridge *agentBridge, const QString &dataDir,
                                     const QString &workDir, QObject *parent)
    : QObject(parent), m_window(window), m_windowHost(windowHost), m_agentBridge(agentBridge),
      m_dataDir(dataDir), m_workDir(workDir) {
    connect(&m_server, &QTcpServer::newConnection, this, &CastorDebugServer::onNewConnection);
}

CastorDebugServer::~CastorDebugServer() { m_server.close(); }

bool CastorDebugServer::listen(quint16 port) {
    return m_server.listen(QHostAddress::LocalHost, port);
}

void CastorDebugServer::onNewConnection() {
    while (QTcpSocket *rawSock = m_server.nextPendingConnection()) {
        QPointer<QTcpSocket> sock(rawSock);
        connect(rawSock, &QTcpSocket::readyRead, this, [this, sock]() {
            while (sock && sock->canReadLine()) {
                const QByteArray line = sock->readLine().trimmed();
                if (line.isEmpty())
                    continue;
                const QByteArray resp = handleRequest(line);
                if (!sock || sock->state() != QAbstractSocket::ConnectedState) {
                    return;
                }
                sock->write(resp);
                sock->write("\n");
                sock->flush();
            }
        });
        connect(rawSock, &QTcpSocket::disconnected, rawSock, &QObject::deleteLater);
    }
}

QQuickItem *CastorDebugServer::findItem(const QString &selector) const {
    if (!m_window || !m_window->contentItem())
        return nullptr;
    if (selector.isEmpty())
        return m_window->contentItem();
    if (selector.startsWith(QLatin1String("text="))) {
        return findVisualByText(m_window->contentItem(), selector.mid(5));
    }
    if (QQuickItem *byName = findVisualByObjectName(m_window->contentItem(), selector)) {
        return byName;
    }
    return findVisualByText(m_window->contentItem(), selector);
}

QVariantList CastorDebugServer::collectTree(QQuickItem *item) const {
    QVariantList out;
    if (!item)
        return out;

    const QString objName = item->objectName();
    if (!objName.isEmpty()) {
        const QPointF scenePos = item->mapToScene(QPointF(0, 0));
        QVariantMap node;
        node[QStringLiteral("objectName")] = objName;
        node[QStringLiteral("className")] = QString::fromLatin1(item->metaObject()->className());
        node[QStringLiteral("visible")] = item->isVisible();
        node[QStringLiteral("enabled")] = item->isEnabled();
        node[QStringLiteral("activeFocus")] = item->hasActiveFocus();
        node[QStringLiteral("x")] = qRound(scenePos.x());
        node[QStringLiteral("y")] = qRound(scenePos.y());
        node[QStringLiteral("w")] = qRound(item->width());
        node[QStringLiteral("h")] = qRound(item->height());
        const QVariant textProp = item->property("text");
        if (textProp.isValid() && !textProp.toString().isEmpty()) {
            node[QStringLiteral("text")] = textProp.toString().left(120);
        }
        out.append(node);
    }

    for (QQuickItem *child : item->childItems()) {
        out.append(collectTree(child));
    }
    return out;
}

bool CastorDebugServer::clickItem(QQuickItem *item, QString &err, Qt::MouseButton button) {
    if (!m_window || !item) {
        err = QStringLiteral("target item not found");
        return false;
    }
    if (!item->isVisible() || item->width() <= 0 || item->height() <= 0) {
        err = QStringLiteral("target item is not visible or has zero size");
        return false;
    }
    const QPointF center = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
    const QPoint pt(qRound(center.x()), qRound(center.y()));
    // Synthesize a full Qt6Test move -> press -> release sequence with real timestamps.
    QTest::mouseMove(m_window.data(), pt, 5);
    QTest::mouseClick(m_window.data(), button, Qt::NoModifier, pt, 15);
    QCoreApplication::processEvents(QEventLoop::ExcludeSocketNotifiers);
    return true;
}

bool CastorDebugServer::sendKeyToItem(QQuickItem *item, const QString &keyName,
                                      const QStringList &mods, QString &err) {
    if (!m_window) {
        err = QStringLiteral("window unavailable");
        return false;
    }
    if (item) {
        item->forceActiveFocus(Qt::OtherFocusReason);
    }
    Qt::Key qtKey = Qt::Key_unknown;
    Qt::KeyboardModifiers km = Qt::NoModifier;
    QString text;
    if (!parseKeyCombo(keyName, mods, qtKey, km, text)) {
        err = QStringLiteral("unknown key: %1").arg(keyName);
        return false;
    }

    if (item) {
        QKeyEvent press(QEvent::KeyPress, qtKey, km, text);
        QKeyEvent release(QEvent::KeyRelease, qtKey, km, text);
        QCoreApplication::sendEvent(item, &press);
        QCoreApplication::sendEvent(item, &release);
    } else {
        if (!m_window->activeFocusItem() && m_window->contentItem()) {
            const auto children = m_window->contentItem()->childItems();
            if (!children.isEmpty() && children.first()) {
                children.first()->forceActiveFocus(Qt::OtherFocusReason);
            }
        }
        QTest::keyClick(m_window.data(), qtKey, km, 10);
    }
    QCoreApplication::processEvents(QEventLoop::ExcludeSocketNotifiers);
    return true;
}

bool CastorDebugServer::typeTextToItem(QQuickItem *item, const QString &text, QString &err) {
    if (!m_window || !item) {
        err = QStringLiteral("target item not found");
        return false;
    }
    item->forceActiveFocus(Qt::OtherFocusReason);
    for (int i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        const QString s(ch);
        int qtKey = static_cast<int>(ch.toUpper().unicode());
        if (ch == QLatin1Char('\n') || ch == QLatin1Char('\r')) {
            qtKey = Qt::Key_Return;
        } else if (ch == QLatin1Char('\t')) {
            qtKey = Qt::Key_Tab;
        }
        QKeyEvent press(QEvent::KeyPress, qtKey, Qt::NoModifier, s);
        QKeyEvent release(QEvent::KeyRelease, qtKey, Qt::NoModifier, s);
        QCoreApplication::sendEvent(item, &press);
        QCoreApplication::sendEvent(item, &release);
    }
    QCoreApplication::processEvents(QEventLoop::ExcludeSocketNotifiers);
    return true;
}

// Dispatch one newline-delimited JSON command (doctor, tree, prop, click, drag, type, fill, key,
// term_read, screenshot, quit).
QByteArray CastorDebugServer::handleRequest(const QByteArray &line) {
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(line, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        return QJsonDocument(
                   QJsonObject{{QStringLiteral("ok"), false},
                               {QStringLiteral("error"),
                                QStringLiteral("invalid json: %1").arg(pe.errorString())}})
            .toJson(QJsonDocument::Compact);
    }

    const QJsonObject req = doc.object();
    const QString cmd = req.value(QStringLiteral("cmd")).toString();

    if (cmd == QLatin1String("doctor")) {
        const QString logDir =
            m_dataDir.isEmpty() ? QCoreApplication::applicationDirPath() : m_dataDir;
        const QString logPath = QDir(logDir).filePath(QStringLiteral("castor_qml.log"));
        QStringList warnings;
        if (QFile::exists(logPath)) {
            QFile f(logPath);
            if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
                warnings =
                    QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            }
        }
        int lastMsgChars = 0;
        if (m_agentBridge) {
            const QVariantList msgs = m_agentBridge->messages();
            if (!msgs.isEmpty()) {
                const QVariantMap last = msgs.last().toMap();
                const QString body = last.value(QStringLiteral("text")).toString();
                lastMsgChars = static_cast<int>(body.size());
            }
        }
        QJsonObject res{
            {QStringLiteral("ok"), true},
            {QStringLiteral("pid"), static_cast<qint64>(QCoreApplication::applicationPid())},
            {QStringLiteral("hwnd"), m_window ? static_cast<qint64>(m_window->winId()) : 0},
            {QStringLiteral("port"), static_cast<int>(m_server.serverPort())},
            {QStringLiteral("appVersion"), QStringLiteral("0.1.0")},
            {QStringLiteral("dataDir"), m_dataDir},
            {QStringLiteral("workDir"), m_workDir},
            {QStringLiteral("windowVisible"), m_window ? m_window->isVisible() : false},
            {QStringLiteral("x"), m_window ? m_window->x() : 0},
            {QStringLiteral("y"), m_window ? m_window->y() : 0},
            {QStringLiteral("width"), m_window ? m_window->width() : 0},
            {QStringLiteral("height"), m_window ? m_window->height() : 0},
            {QStringLiteral("dpr"), m_window ? m_window->effectiveDevicePixelRatio() : 1.0},
            {QStringLiteral("darkMode"), m_windowHost ? m_windowHost->darkMode() : false},
            {QStringLiteral("privateWsMb"), m_windowHost ? m_windowHost->privateWsMb() : 0.0},
            {QStringLiteral("privateBytesMb"), m_windowHost ? m_windowHost->privateBytesMb() : 0.0},
            {QStringLiteral("memoryText"), m_windowHost ? m_windowHost->memoryText() : QString()},
            {QStringLiteral("activeWorkspace"),
             m_agentBridge ? m_agentBridge->workspaceName() : QString()},
            {QStringLiteral("streaming"), m_agentBridge ? m_agentBridge->streaming() : false},
            {QStringLiteral("messageCount"),
             m_agentBridge ? static_cast<int>(m_agentBridge->messages().size()) : 0},
            {QStringLiteral("lastMessageChars"), lastMsgChars},
            {QStringLiteral("terminalCount"),
             m_window ? countTerminals(m_window->contentItem()) : 0},
            {QStringLiteral("qmlWarnings"), QJsonArray::fromStringList(warnings)}};
        return QJsonDocument(res).toJson(QJsonDocument::Compact);
    }

    if (cmd == QLatin1String("tree")) {
        const QVariantList nodes = m_window ? collectTree(m_window->contentItem()) : QVariantList{};
        return QJsonDocument(
                   QJsonObject{{QStringLiteral("ok"), true},
                               {QStringLiteral("items"), QJsonArray::fromVariantList(nodes)}})
            .toJson(QJsonDocument::Compact);
    }

    if (cmd == QLatin1String("prop")) {
        const QString target = req.value(QStringLiteral("target")).toString();
        const QString propName = req.value(QStringLiteral("name")).toString();
        QQuickItem *item = findItem(target);
        if (!item) {
            return QJsonDocument(QJsonObject{{QStringLiteral("ok"), false},
                                             {QStringLiteral("error"),
                                              QStringLiteral("item not found: %1").arg(target)}})
                .toJson(QJsonDocument::Compact);
        }
        const QVariant val = item->property(propName.toUtf8().constData());
        return QJsonDocument(QJsonObject{{QStringLiteral("ok"), val.isValid()},
                                         {QStringLiteral("target"), target},
                                         {QStringLiteral("name"), propName},
                                         {QStringLiteral("value"), QJsonValue::fromVariant(val)}})
            .toJson(QJsonDocument::Compact);
    }

    if (cmd == QLatin1String("set_prop")) {
        const QString target = req.value(QStringLiteral("target")).toString();
        const QString propName = req.value(QStringLiteral("name")).toString();
        QQuickItem *item = findItem(target);
        if (!item) {
            return QJsonDocument(QJsonObject{{QStringLiteral("ok"), false},
                                             {QStringLiteral("error"),
                                              QStringLiteral("item not found: %1").arg(target)}})
                .toJson(QJsonDocument::Compact);
        }
        const QByteArray propBytes = propName.toUtf8();
        if (item->metaObject()->indexOfProperty(propBytes.constData()) < 0) {
            return QJsonDocument(
                       QJsonObject{{QStringLiteral("ok"), false},
                                   {QStringLiteral("error"),
                                    QStringLiteral("unknown property: %1").arg(propName)}})
                .toJson(QJsonDocument::Compact);
        }
        const bool ok = item->setProperty(propBytes.constData(),
                                          req.value(QStringLiteral("value")).toVariant());
        return QJsonDocument(
                   QJsonObject{{QStringLiteral("ok"), ok},
                               {QStringLiteral("target"), target},
                               {QStringLiteral("name"), propName},
                               {QStringLiteral("value"),
                                QJsonValue::fromVariant(item->property(propBytes.constData()))}})
            .toJson(QJsonDocument::Compact);
    }

    if (cmd == QLatin1String("set_session_status") && m_agentBridge) {
        const QString sid = req.value(QStringLiteral("sessionId")).toString();
        const QString status = req.value(QStringLiteral("status")).toString();
        m_agentBridge->setSessionStatus(sid, status);
        return QJsonDocument(QJsonObject{{QStringLiteral("ok"), true},
                                         {QStringLiteral("sessionId"), sid},
                                         {QStringLiteral("status"), status}})
            .toJson(QJsonDocument::Compact);
    }

    if (cmd == QLatin1String("inject_stream_turn") && m_agentBridge) {
        const QString prompt = req.value(QStringLiteral("prompt")).toString();
        const QString ndjson = req.value(QStringLiteral("ndjson")).toString();
        m_agentBridge->injectSyntheticStreamTurnForTesting(prompt, ndjson);
        return QJsonDocument(QJsonObject{{QStringLiteral("ok"), true}})
            .toJson(QJsonDocument::Compact);
    }

    if (cmd == QLatin1String("clipboard")) {
        QClipboard *cb = QGuiApplication::clipboard();
        if (!cb) {
            return QJsonDocument(QJsonObject{{QStringLiteral("ok"), false},
                                             {QStringLiteral("error"),
                                              QStringLiteral("clipboard unavailable")}})
                .toJson(QJsonDocument::Compact);
        }
        if (req.contains(QStringLiteral("set")) && req.value(QStringLiteral("set")).isString()) {
            cb->setText(req.value(QStringLiteral("set")).toString());
        }
        return QJsonDocument(QJsonObject{{QStringLiteral("ok"), true},
                                         {QStringLiteral("text"), cb->text()}})
            .toJson(QJsonDocument::Compact);
    }

    if (cmd == QLatin1String("click")) {
        const QString target = req.value(QStringLiteral("target")).toString();
        const QString btnName = req.value(QStringLiteral("button")).toString().toLower();
        const Qt::MouseButton button = (btnName == QLatin1String("right"))
                                           ? Qt::RightButton
                                           : (btnName == QLatin1String("middle") ? Qt::MiddleButton : Qt::LeftButton);
        const int clicks = qBound(1, req.value(QStringLiteral("clicks")).toInt(1), 3);
        const Qt::KeyboardModifiers mods = parseModifiersValue(req.value(QStringLiteral("modifiers")));
        const bool hasLocalPt = req.contains(QStringLiteral("x")) && req.contains(QStringLiteral("y"));
        QQuickItem *item = findItem(target);
        if (!hasLocalPt && clicks == 1 && mods == Qt::NoModifier) {
            QString err;
            const bool ok = clickItem(item, err, button);
            return QJsonDocument(QJsonObject{{QStringLiteral("ok"), ok},
                                             {QStringLiteral("target"), target},
                                             {QStringLiteral("error"), err}})
                .toJson(QJsonDocument::Compact);
        }
        if (!m_window || !item || !item->isVisible() || item->width() <= 0 || item->height() <= 0) {
            return QJsonDocument(QJsonObject{{QStringLiteral("ok"), false},
                                             {QStringLiteral("target"), target},
                                             {QStringLiteral("error"),
                                              QStringLiteral("target item not found or hidden")}})
                .toJson(QJsonDocument::Compact);
        }
        const QPointF localPt = hasLocalPt
                                    ? QPointF(req.value(QStringLiteral("x")).toDouble(),
                                              req.value(QStringLiteral("y")).toDouble())
                                    : QPointF(item->width() * 0.5, item->height() * 0.5);
        const QPointF scenePt = item->mapToScene(localPt);
        const QPoint pt(qRound(scenePt.x()), qRound(scenePt.y()));
        QTest::mouseMove(m_window.data(), pt, 5);
        for (int i = 0; i < clicks; ++i) {
            if (clicks > 1) {
                QTest::mousePress(m_window.data(), button, mods, pt, i == 0 ? 10 : 15);
                QTest::mouseRelease(m_window.data(), button, mods, pt, 10);
            } else {
                QTest::mouseClick(m_window.data(), button, mods, pt, 10);
            }
        }
        QCoreApplication::processEvents(QEventLoop::ExcludeSocketNotifiers);
        return QJsonDocument(QJsonObject{{QStringLiteral("ok"), true},
                                         {QStringLiteral("target"), target},
                                         {QStringLiteral("clicks"), clicks},
                                         {QStringLiteral("error"), QString()}})
            .toJson(QJsonDocument::Compact);
    }

    if (cmd == QLatin1String("drag_points")) {
        if (!m_window) {
            return QJsonDocument(QJsonObject{{QStringLiteral("ok"), false},
                                             {QStringLiteral("error"),
                                              QStringLiteral("window unavailable")}})
                .toJson(QJsonDocument::Compact);
        }
        const QString target = req.value(QStringLiteral("target")).toString();
        QPointF p0(req.value(QStringLiteral("x1")).toDouble(),
                   req.value(QStringLiteral("y1")).toDouble());
        QPointF p1(req.value(QStringLiteral("x2")).toDouble(),
                   req.value(QStringLiteral("y2")).toDouble());
        if (!target.isEmpty()) {
            QQuickItem *item = findItem(target);
            if (!item || !item->isVisible()) {
                return QJsonDocument(QJsonObject{{QStringLiteral("ok"), false},
                                                 {QStringLiteral("error"),
                                                  QStringLiteral("drag_points target not found: %1").arg(target)}})
                    .toJson(QJsonDocument::Compact);
            }
            p0 = item->mapToScene(p0);
            p1 = item->mapToScene(p1);
        }
        const int steps = qBound(1, req.value(QStringLiteral("steps")).toInt(10), 120);
        const Qt::KeyboardModifiers mods = parseModifiersValue(req.value(QStringLiteral("modifiers")));
        const QPoint startPt(qRound(p0.x()), qRound(p0.y()));
        const QPoint endPt(qRound(p1.x()), qRound(p1.y()));
        QTest::mouseMove(m_window.data(), startPt, 5);
        QTest::mousePress(m_window.data(), Qt::LeftButton, mods, startPt, 10);
        for (int s = 1; s <= steps; ++s) {
            const double t = static_cast<double>(s) / steps;
            const QPoint mid(qRound(p0.x() + (p1.x() - p0.x()) * t),
                             qRound(p0.y() + (p1.y() - p0.y()) * t));
            QTest::mouseMove(m_window.data(), mid, 10);
        }
        QTest::mouseRelease(m_window.data(), Qt::LeftButton, mods, endPt, 10);
        QCoreApplication::processEvents(QEventLoop::ExcludeSocketNotifiers);
        return QJsonDocument(QJsonObject{{QStringLiteral("ok"), true},
                                         {QStringLiteral("x1"), startPt.x()},
                                         {QStringLiteral("y1"), startPt.y()},
                                         {QStringLiteral("x2"), endPt.x()},
                                         {QStringLiteral("y2"), endPt.y()},
                                         {QStringLiteral("steps"), steps}})
            .toJson(QJsonDocument::Compact);
    }

    if (cmd == QLatin1String("drag")) {
        const QString fromSel = req.value(QStringLiteral("from")).toString();
        const QString toSel = req.value(QStringLiteral("to")).toString();
        const QString zone = req.value(QStringLiteral("zone")).toString(QStringLiteral("right"));
        QQuickItem *src = findItem(fromSel);
        QQuickItem *dst = findItem(toSel);
        if (!m_window || !src || !dst) {
            return QJsonDocument(QJsonObject{{QStringLiteral("ok"), false},
                                             {QStringLiteral("error"),
                                              QStringLiteral("drag source or target not found")}})
                .toJson(QJsonDocument::Compact);
        }
        const QPointF p0 = src->mapToScene(QPointF(src->width() * 0.5, src->height() * 0.5));
        double rx = 0.5, ry = 0.5;
        if (zone == QLatin1String("left")) {
            rx = 0.12;
            ry = 0.55;
        } else if (zone == QLatin1String("right")) {
            rx = 0.88;
            ry = 0.55;
        } else if (zone == QLatin1String("top")) {
            rx = 0.50;
            ry = 0.16;
        } else if (zone == QLatin1String("bottom")) {
            rx = 0.50;
            ry = 0.86;
        }
        const QPointF p1 = dst->mapToScene(QPointF(dst->width() * rx, dst->height() * ry));

        const QPoint startPt(qRound(p0.x()), qRound(p0.y()));
        const QPoint endPt(qRound(p1.x()), qRound(p1.y()));
        QTest::mouseMove(m_window.data(), startPt, 5);
        QTest::mousePress(m_window.data(), Qt::LeftButton, Qt::NoModifier, startPt, 10);
        constexpr int kSteps = 8;
        for (int s = 1; s <= kSteps; ++s) {
            const double t = static_cast<double>(s) / kSteps;
            const QPoint mid(qRound(p0.x() + (p1.x() - p0.x()) * t),
                             qRound(p0.y() + (p1.y() - p0.y()) * t));
            QTest::mouseMove(m_window.data(), mid, 10);
        }
        QTest::mouseRelease(m_window.data(), Qt::LeftButton, Qt::NoModifier, endPt, 10);
        QCoreApplication::processEvents(QEventLoop::ExcludeSocketNotifiers);
        return QJsonDocument(QJsonObject{{QStringLiteral("ok"), true},
                                         {QStringLiteral("from"), fromSel},
                                         {QStringLiteral("to"), toSel},
                                         {QStringLiteral("zone"), zone}})
            .toJson(QJsonDocument::Compact);
    }

    if (cmd == QLatin1String("wheel")) {
        const QString target = req.value(QStringLiteral("target")).toString();
        const int deltaY = req.value(QStringLiteral("deltaY")).toInt(120);
        const int deltaX = req.value(QStringLiteral("deltaX")).toInt(0);
        QQuickItem *item = findItem(target);
        if (!m_window || !item || !item->isVisible()) {
            return QJsonDocument(QJsonObject{{QStringLiteral("ok"), false},
                                             {QStringLiteral("error"),
                                              QStringLiteral("wheel target not found: %1").arg(target)}})
                .toJson(QJsonDocument::Compact);
        }
        const QPointF scenePos = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
        const QPointF globalPos = m_window->mapToGlobal(scenePos);
        QWheelEvent ev(scenePos, globalPos, QPoint(0, 0), QPoint(deltaX, deltaY),
                       Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(m_window.data(), &ev);
        QCoreApplication::processEvents(QEventLoop::ExcludeSocketNotifiers);
        return QJsonDocument(QJsonObject{{QStringLiteral("ok"), true},
                                         {QStringLiteral("target"), target},
                                         {QStringLiteral("accepted"), ev.isAccepted()}})
            .toJson(QJsonDocument::Compact);
    }

    if (cmd == QLatin1String("select_drag")) {
        const QString target = req.value(QStringLiteral("target")).toString();
        const double x1 = req.value(QStringLiteral("x1")).toDouble(0.05);
        const double y1 = req.value(QStringLiteral("y1")).toDouble(0.08);
        const double x2 = req.value(QStringLiteral("x2")).toDouble(0.85);
        const double y2 = req.value(QStringLiteral("y2")).toDouble(0.88);
        QQuickItem *item = findItem(target);
        if (!m_window || !item || !item->isVisible()) {
            return QJsonDocument(QJsonObject{{QStringLiteral("ok"), false},
                                             {QStringLiteral("error"),
                                              QStringLiteral("select_drag target not found: %1").arg(target)}})
                .toJson(QJsonDocument::Compact);
        }
        const QPointF p0 = item->mapToScene(QPointF(item->width() * x1, item->height() * y1));
        const QPointF p1 = item->mapToScene(QPointF(item->width() * x2, item->height() * y2));
        const QPoint startPt(qRound(p0.x()), qRound(p0.y()));
        const QPoint endPt(qRound(p1.x()), qRound(p1.y()));
        QTest::mouseMove(m_window.data(), startPt, 5);
        QTest::mousePress(m_window.data(), Qt::LeftButton, Qt::NoModifier, startPt, 10);
        constexpr int kSteps = 10;
        for (int s = 1; s <= kSteps; ++s) {
            const double t = static_cast<double>(s) / kSteps;
            const QPoint mid(qRound(p0.x() + (p1.x() - p0.x()) * t),
                             qRound(p0.y() + (p1.y() - p0.y()) * t));
            QTest::mouseMove(m_window.data(), mid, 10);
        }
        QTest::mouseRelease(m_window.data(), Qt::LeftButton, Qt::NoModifier, endPt, 10);
        QCoreApplication::processEvents(QEventLoop::ExcludeSocketNotifiers);
        return QJsonDocument(QJsonObject{{QStringLiteral("ok"), true},
                                         {QStringLiteral("target"), target}})
            .toJson(QJsonDocument::Compact);
    }

    if (cmd == QLatin1String("type")) {
        const QString target = req.value(QStringLiteral("target")).toString();
        const QString text = req.value(QStringLiteral("text")).toString();
        QQuickItem *item = findItem(target);
        QString err;
        const bool ok = typeTextToItem(item, text, err);
        return QJsonDocument(QJsonObject{{QStringLiteral("ok"), ok},
                                         {QStringLiteral("target"), target},
                                         {QStringLiteral("error"), err}})
            .toJson(QJsonDocument::Compact);
    }

    if (cmd == QLatin1String("fill")) {
        const QString target = req.value(QStringLiteral("target")).toString();
        const QString text = req.value(QStringLiteral("text")).toString();
        QPointer<QQuickItem> item(findItem(target));
        QString err;
        bool ok = clickItem(item.data(), err);
        if (ok) {
            if (!item) {
                ok = false;
                err = QStringLiteral("target item destroyed after click");
            } else {
                item->setProperty("text", QString());
                ok = typeTextToItem(item.data(), text, err);
            }
        }
        return QJsonDocument(QJsonObject{{QStringLiteral("ok"), ok},
                                         {QStringLiteral("target"), target},
                                         {QStringLiteral("error"), err}})
            .toJson(QJsonDocument::Compact);
    }

    if (cmd == QLatin1String("key")) {
        const QString target = req.value(QStringLiteral("target")).toString();
        const QString keyName = req.value(QStringLiteral("key")).toString();
        QStringList mods;
        for (const QJsonValue &v : req.value(QStringLiteral("mods")).toArray()) {
            mods.append(v.toString());
        }
        const bool windowTarget = target.isEmpty() || target == QLatin1String("main_window");
        QQuickItem *item =
            windowTarget ? findItem(QStringLiteral("window_root")) : findItem(target);
        if (!windowTarget && !item) {
            return QJsonDocument(QJsonObject{{QStringLiteral("ok"), false},
                                             {QStringLiteral("error"),
                                              QStringLiteral("item not found: %1").arg(target)}})
                .toJson(QJsonDocument::Compact);
        }
        QString err;
        const bool ok = sendKeyToItem(item, keyName, mods, err);
        return QJsonDocument(
                   QJsonObject{{QStringLiteral("ok"), ok}, {QStringLiteral("error"), err}})
            .toJson(QJsonDocument::Compact);
    }

    if (cmd == QLatin1String("term_read")) {
        const QString target =
            req.value(QStringLiteral("target")).toString(QStringLiteral("term_primary_0"));
        auto *term = qobject_cast<TerminalItem *>(findItem(target));
        if (!term) {
            return QJsonDocument(
                       QJsonObject{{QStringLiteral("ok"), false},
                                   {QStringLiteral("error"),
                                    QStringLiteral("terminal not found: %1").arg(target)}})
                .toJson(QJsonDocument::Compact);
        }
        return QJsonDocument(QJsonObject{{QStringLiteral("ok"), true},
                                         {QStringLiteral("target"), target},
                                         {QStringLiteral("running"), term->running()},
                                         {QStringLiteral("rows"), term->rows()},
                                         {QStringLiteral("cols"), term->cols()},
                                         {QStringLiteral("title"), term->title()},
                                         {QStringLiteral("text"), term->readScreenText()}})
            .toJson(QJsonDocument::Compact);
    }

    if (cmd == QLatin1String("screenshot")) {
        const QString outPath = req.value(QStringLiteral("path")).toString();
        if (!m_window || outPath.isEmpty()) {
            return QJsonDocument(QJsonObject{{QStringLiteral("ok"), false},
                                             {QStringLiteral("error"),
                                              QStringLiteral("window or path missing")}})
                .toJson(QJsonDocument::Compact);
        }
        QDir().mkpath(QFileInfo(outPath).absolutePath());
        const QImage img = m_window->grabWindow();
        const bool saved = !img.isNull() && img.save(outPath);
        return QJsonDocument(
                   QJsonObject{{QStringLiteral("ok"), saved},
                               {QStringLiteral("path"), outPath},
                               {QStringLiteral("width"), img.width()},
                               {QStringLiteral("height"), img.height()},
                               {QStringLiteral("bytes"), saved ? QFileInfo(outPath).size() : 0}})
            .toJson(QJsonDocument::Compact);
    }

    if (cmd == QLatin1String("quit")) {
        QMetaObject::invokeMethod(QCoreApplication::instance(), "quit", Qt::QueuedConnection);
        return QJsonDocument(QJsonObject{{QStringLiteral("ok"), true}})
            .toJson(QJsonDocument::Compact);
    }

    return QJsonDocument(
               QJsonObject{{QStringLiteral("ok"), false},
                           {QStringLiteral("error"), QStringLiteral("unknown cmd: %1").arg(cmd)}})
        .toJson(QJsonDocument::Compact);
}
