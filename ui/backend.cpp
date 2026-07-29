#include "backend.hpp"

#include <QJsonDocument>
#include <QJsonObject>

Backend::Backend(QString socketPath, QObject* parent)
    : QObject(parent), m_path(std::move(socketPath)) {
    connect(&m_socket, &QLocalSocket::connected, this, &Backend::onConnected);
    connect(&m_socket, &QLocalSocket::disconnected, this, &Backend::onDisconnected);
    connect(&m_socket, &QLocalSocket::readyRead, this, &Backend::onReadyRead);

    m_reconnect.setInterval(1000);
    connect(&m_reconnect, &QTimer::timeout, this, &Backend::tryConnect);
    m_reconnect.start();
    tryConnect();
}

void Backend::tryConnect() {
    if (m_socket.state() == QLocalSocket::UnconnectedState)
        m_socket.connectToServer(m_path);
}

void Backend::onConnected() {
    m_connected = true;
    emit connectedChanged();
}

void Backend::onDisconnected() {
    m_connected = false;
    emit connectedChanged();
}

void Backend::send(const QString& cmd) {
    if (m_socket.state() == QLocalSocket::ConnectedState) {
        m_socket.write((cmd + "\n").toUtf8());
        m_socket.flush();
    }
}

void Backend::onReadyRead() {
    m_rx.append(m_socket.readAll());
    int nl;
    while ((nl = m_rx.indexOf('\n')) >= 0) {
        QByteArray line = m_rx.left(nl);
        m_rx.remove(0, nl + 1);
        if (line.startsWith("stats "))
            parseStats(QString::fromUtf8(line.mid(6)));
        else if (line.startsWith("state "))
            parseState(QString::fromUtf8(line.mid(6)));
    }
}

void Backend::parseState(const QString& json) {
    QJsonParseError err{};
    auto doc = QJsonDocument::fromJson(json.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return;
    auto o = doc.object();
    emit stateSync(o.value("fg").toInt() != 0, o.value("multiplier").toInt(2),
                   o.value("flow").toDouble(1.0), o.value("present").toString(),
                   o.value("overlay").toInt() != 0,
                   o.value("fullscreen").toInt() != 0,
                   o.value("scenecut").toInt(45), o.value("dedup").toInt(90),
                   o.value("upscale").toInt() != 0,
                   o.value("a4k_strength").toDouble(0.4),
                   o.value("a4k_sharpness").toDouble(0.35));
}

void Backend::parseStats(const QString& json) {
    QJsonParseError err{};
    auto doc = QJsonDocument::fromJson(json.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return;
    auto o = doc.object();
    m_captureFps = o.value("capture_fps").toDouble();
    m_uniqueFps = o.value("unique_fps").toDouble();
    m_presentFps = o.value("present_fps").toDouble();
    m_generatedFps = o.value("generated_fps").toDouble();
    m_genShownFps = o.value("gen_shown_fps").toDouble();
    m_sourceFps = o.value("source_fps").toDouble();
    m_latencyMs = o.value("latency_ms").toDouble();
    m_dmabuf = o.value("dmabuf").toInt() != 0;
    m_interpolating = o.value("interpolating").toInt() != 0;
    m_pattern = o.value("pattern").toString();
    m_device = o.value("device").toString();
    m_srcW = o.value("src_w").toInt();
    m_srcH = o.value("src_h").toInt();
    m_outW = o.value("out_w").toInt();
    m_outH = o.value("out_h").toInt();
    emit statsChanged();
}
