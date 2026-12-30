#pragma once

#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QTcpSocket>
#include <QTimer>

#include "udp_transport.h"

namespace openremote {

struct IncomingCallInfo {
    QString session_id;
    QString peer_id;
    PeerCandidates candidates;
    int fps = 60;
    int bitrate_kbps = 8000;
};

struct ConnectAckInfo {
    bool ok = false;
    QString error;
    QString session_id;
    QString peer_id;
    PeerCandidates candidates;
};

class SignalClient : public QObject {
    Q_OBJECT
public:
    explicit SignalClient(QObject* parent = nullptr);

    void ConnectToServer(const QString& host, quint16 port,
                         const QString& device_id, const QString& token,
                         const QStringList& lan_ips, quint16 udp_port,
                         const QString& pub_ip, quint16 pub_port, const QString& nat_type);
    void UpdateEndpoint(const QStringList& lan_ips, quint16 udp_port,
                        const QString& pub_ip, quint16 pub_port, const QString& nat_type,
                        const QString& token);
    void RequestConnect(const QString& session_id, const QString& target_id, const QString& token,
                        const QStringList& from_lan_ips, quint16 from_udp_port,
                        const QString& from_pub_ip, quint16 from_pub_port, const QString& from_nat_type,
                        int fps, int bitrate_kbps);
    void SendDisconnect(const QString& session_id, const QString& target_id, const QString& reason = {});
    void DisconnectFromServer();
    void QueryStatus(const QStringList& device_ids); // answered by deviceStatus, or not at all by an old server
    void SendUpdating(); // this computer goes offline for an update
    void SignOff(); // delivers what was sent, then goes offline
    void ForceReconnect();

    bool IsConnected() const { return socket_.state() == QAbstractSocket::ConnectedState; }
    QString ServerHost() const { return host_; }

signals:
    void connectionStateChanged(bool connected);
    void registered(bool ok, const QString& obs_ip, quint16 relay_port, const QString& error);
    void incomingCall(const IncomingCallInfo& info);
    void connectAck(const ConnectAckInfo& info);
    void deviceStatus(const QStringList& online, const QStringList& updating);
    void peerDisconnected(const QString& session_id, const QString& reason);
    void logMessage(const QString& msg);

private slots:
    void onSocketConnected();
    void onSocketDisconnected();
    void onSocketReadyRead();
    void onSocketError(QAbstractSocket::SocketError err);
    void onHeartbeat();
    void onReconnect();

private:
    void SendJson(const QJsonObject& obj);
    void HandleLine(const QByteArray& line);

    QTcpSocket socket_;
    QTimer heartbeat_timer_;
    QTimer reconnect_timer_;
    QElapsedTimer last_rx_timer_;
    QByteArray rx_buf_;

    QString host_;
    quint16 port_ = kDefaultSignalPort;
    QString device_id_;
    QString token_;
    QStringList lan_ips_;
    quint16 udp_port_ = 0;
    QString pub_ip_;
    quint16 pub_port_ = 0;
    QString nat_type_ = "unknown";
    bool auto_reconnect_ = false;
};

} // namespace openremote
