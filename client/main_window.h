#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTimer>

#include "remote_host.h"
#include "signal_client.h"
#include "udp_transport.h"
#include "video_window.h"

namespace uuremote {

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(const QString& profile_name = "default", QWidget* parent = nullptr);
    ~MainWindow() override;

private slots:
    void onSwitchPage(int index);
    void onProbeAndRegister();
    void onConnectClicked();
    void onKickHostSession();
    void onSignalStateChanged(bool connected);
    void onRegistered(bool ok, const QString& obs_ip, quint16 relay_port, const QString& error);
    void onIncomingCall(const IncomingCallInfo& info);
    void onConnectAck(const ConnectAckInfo& info);
    void onPeerDisconnected(const QString& session_id);
    void onHostStatsTick();
    void onAppendLog(const QString& msg);

private:
    void BuildUi();
    void LoadSettings();
    void SaveSettings();
    void SaveRecentDevice(const QString& dev_id, const QString& pwd);
    QString GenerateDeviceId() const;
    QString GeneratePassword() const;

    QString profile_name_;
    QString device_id_;
    QStringList lan_ips_;
    NatProbeResult nat_info_;

    // Separate UDP sockets for Host (listening/controlled) and Viewer (initiating/controller)
    UdpP2PTransport host_transport_;
    UdpP2PTransport viewer_transport_;
    RemoteHost remote_host_;
    SignalClient signal_client_;

    QString active_host_session_id_;
    QString active_host_peer_id_;
    QString pending_viewer_session_id_;
    VideoWindow* video_window_ = nullptr;

    // UI elements
    QPushButton* nav_home_btn_ = nullptr;
    QPushButton* nav_settings_btn_ = nullptr;
    QPushButton* nav_logs_btn_ = nullptr;
    QStackedWidget* pages_ = nullptr;

    QLabel* signal_status_lbl_ = nullptr;
    QLabel* nat_badge_lbl_ = nullptr;

    // Home - Local Host Card
    QLabel* device_id_lbl_ = nullptr;
    QLineEdit* password_edit_ = nullptr;
    QCheckBox* allow_control_chk_ = nullptr;
    QCheckBox* allow_input_chk_ = nullptr;
    QLabel* host_state_lbl_ = nullptr;
    QPushButton* kick_btn_ = nullptr;

    // Home - Remote Connect Card
    QLineEdit* target_id_edit_ = nullptr;
    QLineEdit* target_pwd_edit_ = nullptr;
    QComboBox* init_quality_combo_ = nullptr;
    QComboBox* init_fps_combo_ = nullptr;
    QPushButton* connect_btn_ = nullptr;
    QListWidget* recent_list_ = nullptr;

    // Settings page
    QLineEdit* server_host_edit_ = nullptr;
    QSpinBox* signal_port_spin_ = nullptr;
    QSpinBox* stun1_port_spin_ = nullptr;
    QSpinBox* stun2_port_spin_ = nullptr;
    QSpinBox* relay_port_spin_ = nullptr;
    QComboBox* max_res_combo_ = nullptr;
    QCheckBox* fec_chk_ = nullptr;
    QLabel* endpoint_detail_lbl_ = nullptr;

    // Log page
    QPlainTextEdit* log_edit_ = nullptr;
    QTimer host_stats_timer_;
};

} // namespace uuremote
