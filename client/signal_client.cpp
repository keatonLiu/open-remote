#include "signal_client.h"

#include <QJsonArray>
#include <QJsonDocument>

namespace openremote {

SignalClient::SignalClient(QObject* parent) : QObject(parent) {
    connect(&socket_, &QTcpSocket::connected, this, &SignalClient::onSocketConnected);
    connect(&socket_, &QTcpSocket::disconnected, this, &SignalClient::onSocketDisconnected);
    connect(&socket_, &QTcpSocket::readyRead, this, &SignalClient::onSocketReadyRead);
    connect(&socket_, &QTcpSocket::errorOccurred, this, &SignalClient::onSocketError);

    heartbeat_timer_.setInterval(10000);
    connect(&heartbeat_timer_, &QTimer::timeout, this, &SignalClient::onHeartbeat);

    reconnect_timer_.setInterval(3000);
    reconnect_timer_.setSingleShot(true);
    connect(&reconnect_timer_, &QTimer::timeout, this, &SignalClient::onReconnect);
}

void SignalClient::ConnectToServer(const QString& host, quint16 port,
                                   const QString& device_id, const QString& token,
                                   const QStringList& lan_ips, quint16 udp_port,
                                   const QString& pub_ip, quint16 pub_port, const QString& nat_type) {
    host_ = host.trimmed();
    port_ = port;
    device_id_ = device_id;
    token_ = token;
    lan_ips_ = lan_ips;
    udp_port_ = udp_port;
    pub_ip_ = pub_ip;
    pub_port_ = pub_port;
    nat_type_ = nat_type;
    auto_reconnect_ = true;

    reconnect_timer_.stop();
    socket_.abort();
    rx_buf_.clear();
    emit logMessage(QStringLiteral("[信令] 正在连接 %1:%2 ...").arg(host_).arg(port_));
    socket_.connectToHost(host_, port_);
}

void SignalClient::DisconnectFromServer() {
    auto_reconnect_ = false;
    reconnect_timer_.stop();
    heartbeat_timer_.stop();
    socket_.abort();
}

void SignalClient::QueryStatus(const QStringList& device_ids) {
    QJsonObject obj;
    obj["type"] = "query_status";
    obj["ids"] = QJsonArray::fromStringList(device_ids);
    SendJson(obj);
}

void SignalClient::SendUpdating() {
    QJsonObject obj;
    obj["type"] = "updating";
    SendJson(obj);
}

void SignalClient::SignOff() {
    auto_reconnect_ = false;
    reconnect_timer_.stop();
    heartbeat_timer_.stop();
    socket_.disconnectFromHost();
    if (socket_.state() != QAbstractSocket::UnconnectedState) socket_.waitForDisconnected(800);
}

void SignalClient::ForceReconnect() {
    if (!auto_reconnect_ || host_.isEmpty()) return;
    heartbeat_timer_.stop();
    reconnect_timer_.stop();
    socket_.abort();
    rx_buf_.clear();
    emit connectionStateChanged(false);
    emit logMessage(QStringLiteral("[信令] 检测到系统唤醒/网络恢复，立即重连信令服务器..."));
    socket_.connectToHost(host_, port_);
}

void SignalClient::SendJson(const QJsonObject& obj) {
    if (socket_.state() != QAbstractSocket::ConnectedState) return;
    QByteArray line = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    line.append('\n');
    socket_.write(line);
    socket_.flush();
}

void SignalClient::onSocketConnected() {
    socket_.setSocketOption(QAbstractSocket::KeepAliveOption, 1);
    last_rx_timer_.restart();
    emit connectionStateChanged(true);
    heartbeat_timer_.start();
    emit logMessage(QStringLiteral("[信令] TCP 已连接，注册本机设备 %1 (NAT: %2)").arg(device_id_, nat_type_));

    QJsonArray lans;
    for (const auto& ip : lan_ips_) lans.append(ip);

    QJsonObject reg;
    reg["type"] = "register";
    reg["device_id"] = device_id_;
    reg["token"] = token_;
    reg["lan_ips"] = lans;
    reg["udp_port"] = static_cast<int>(udp_port_);
    reg["pub_ip"] = pub_ip_;
    reg["pub_port"] = static_cast<int>(pub_port_);
    reg["nat_type"] = nat_type_;
    SendJson(reg);
}

void SignalClient::onSocketDisconnected() {
    heartbeat_timer_.stop();
    emit connectionStateChanged(false);
    if (auto_reconnect_) {
        emit logMessage(QStringLiteral("[信令] 连接断开，3 秒后自动重连..."));
        reconnect_timer_.start();
    }
}

void SignalClient::onSocketError(QAbstractSocket::SocketError) {
    emit logMessage(QStringLiteral("[信令] 错误: %1").arg(socket_.errorString()));
    if (auto_reconnect_ && socket_.state() == QAbstractSocket::UnconnectedState) {
        reconnect_timer_.start();
    }
}

void SignalClient::onHeartbeat() {
    // Detect half-open / zombie TCP sockets after OS sleep or Wi-Fi drop:
    // Server replies {"type":"pong"} to every 10s ping; if silent > 28s, abort & reconnect immediately!
    if (last_rx_timer_.isValid() && last_rx_timer_.elapsed() > 28000) {
        emit logMessage(QStringLiteral("[信令] 心跳响应超时（休眠/网络切换导致僵尸连接），立即重连..."));
        ForceReconnect();
        return;
    }
    QJsonObject ping;
    ping["type"] = "ping";
    SendJson(ping);
}

void SignalClient::onReconnect() {
    if (!auto_reconnect_ || host_.isEmpty()) return;
    socket_.abort();
    rx_buf_.clear();
    socket_.connectToHost(host_, port_);
}

void SignalClient::UpdateEndpoint(const QStringList& lan_ips, quint16 udp_port,
                                  const QString& pub_ip, quint16 pub_port, const QString& nat_type,
                                  const QString& token) {
    lan_ips_ = lan_ips;
    udp_port_ = udp_port;
    pub_ip_ = pub_ip;
    pub_port_ = pub_port;
    nat_type_ = nat_type;
    token_ = token;

    if (!IsConnected()) return;
    QJsonArray lans;
    for (const auto& ip : lan_ips_) lans.append(ip);
    QJsonObject reg;
    reg["type"] = "register";
    reg["device_id"] = device_id_;
    reg["token"] = token_;
    reg["lan_ips"] = lans;
    reg["udp_port"] = static_cast<int>(udp_port_);
    reg["pub_ip"] = pub_ip_;
    reg["pub_port"] = static_cast<int>(pub_port_);
    reg["nat_type"] = nat_type_;
    SendJson(reg);
}

void SignalClient::RequestConnect(const QString& session_id, const QString& target_id, const QString& token,
                                  const QStringList& from_lan_ips, quint16 from_udp_port,
                                  const QString& from_pub_ip, quint16 from_pub_port, const QString& from_nat_type,
                                  int fps, int bitrate_kbps) {
    QJsonArray lans;
    for (const auto& ip : from_lan_ips) lans.append(ip);

    QJsonObject req;
    req["type"] = "connect_req";
    req["session_id"] = session_id;
    req["from_id"] = device_id_;
    req["target_id"] = target_id;
    req["token"] = token;
    req["from_lan_ips"] = lans;
    req["from_udp_port"] = static_cast<int>(from_udp_port);
    req["from_pub_ip"] = from_pub_ip;
    req["from_pub_port"] = static_cast<int>(from_pub_port);
    req["from_nat_type"] = from_nat_type;
    req["fps"] = fps;
    req["bitrate_kbps"] = bitrate_kbps;
    SendJson(req);
}

void SignalClient::SendDisconnect(const QString& session_id, const QString& target_id, const QString& reason) {
    QJsonObject obj;
    obj["type"] = "disconnect";
    // Embed optional reason in session_id ("sid|reason") for zero-downtime compatibility with deployed relay/signal server
    obj["session_id"] = reason.isEmpty() ? session_id : (session_id + QLatin1Char('|') + reason);
    obj["target_id"] = target_id;
    if (!reason.isEmpty()) obj["reason"] = reason;
    SendJson(obj);
}

void SignalClient::onSocketReadyRead() {
    last_rx_timer_.restart();
    rx_buf_.append(socket_.readAll());
    int nl = -1;
    while ((nl = rx_buf_.indexOf('\n')) >= 0) {
        QByteArray line = rx_buf_.left(nl).trimmed();
        rx_buf_.remove(0, nl + 1);
        if (!line.isEmpty()) HandleLine(line);
    }
}

void SignalClient::HandleLine(const QByteArray& line) {
    QJsonParseError err{};
    QJsonDocument doc = QJsonDocument::fromJson(line, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return;
    QJsonObject obj = doc.object();
    QString type = obj.value("type").toString();

    auto parse_candidates = [&](const QJsonObject& o) -> PeerCandidates {
        PeerCandidates c;
        for (const auto& v : o.value("peer_lan_ips").toArray()) {
            c.lan_ips.push_back(v.toString().toStdString());
        }
        c.lan_udp_port = static_cast<uint16_t>(o.value("peer_udp_port").toInt());
        c.pub_ip = o.value("peer_pub_ip").toString().toStdString();
        c.pub_port = static_cast<uint16_t>(o.value("peer_pub_port").toInt());
        c.nat_type = o.value("peer_nat_type").toString("unknown").toStdString();
        c.relay_server_ip = host_.toStdString();
        c.relay_server_port = static_cast<uint16_t>(o.value("relay_port").toInt(kDefaultRelayPort));
        c.relay_token = static_cast<uint32_t>(o.value("relay_token").toInteger(0));
        return c;
    };

    if (type == "registered") {
        bool ok = obj.value("ok").toBool();
        emit registered(ok, obj.value("obs_ip").toString(),
                        static_cast<quint16>(obj.value("relay_port").toInt(kDefaultRelayPort)),
                        obj.value("error").toString());
    } else if (type == "incoming_call") {
        IncomingCallInfo info;
        info.session_id = obj.value("session_id").toString();
        info.peer_id = obj.value("peer_id").toString();
        info.candidates = parse_candidates(obj);
        info.fps = obj.value("fps").toInt(60);
        info.bitrate_kbps = obj.value("bitrate_kbps").toInt(8000);
        emit incomingCall(info);
    } else if (type == "connect_ack") {
        ConnectAckInfo ack;
        ack.ok = obj.value("ok").toBool();
        ack.error = obj.value("error").toString();
        ack.session_id = obj.value("session_id").toString();
        ack.peer_id = obj.value("peer_id").toString();
        if (ack.ok) ack.candidates = parse_candidates(obj);
        emit connectAck(ack);
    } else if (type == "device_status") {
        auto list = [&](const char* key) {
            QStringList out;
            for (const auto& v : obj.value(QLatin1String(key)).toArray()) out << v.toString();
            return out;
        };
        emit deviceStatus(list("online"), list("updating"));
    } else if (type == "peer_disconnected") {
        QString raw_sid = obj.value("session_id").toString();
        QString reason = obj.value("reason").toString();
        int sep = raw_sid.indexOf(QLatin1Char('|'));
        if (sep >= 0) {
            if (reason.isEmpty()) reason = raw_sid.mid(sep + 1);
            raw_sid = raw_sid.left(sep);
        }
        emit peerDisconnected(raw_sid, reason);
    }
}

} // namespace openremote
