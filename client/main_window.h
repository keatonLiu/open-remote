#pragma once

#include <QAction>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QNetworkAccessManager>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QSystemTrayIcon>
#include <QElapsedTimer>
#include <QThread>

#include <memory>
#include <QTimer>
#include <QVBoxLayout>
#include <QHash>
#include <QVector>

#include "power_manager.h"
#include "remote_host.h"
#include "signal_client.h"
#include "udp_transport.h"
#include "update_reconnect.h"
#include "video_window.h"

namespace openremote {

class StatusPill;

struct SavedDevice {
    QString device_id;
    QString alias;
    QString password;
    bool favorite = false;
    QString last_connected;
    int connect_count = 0;
};

struct QuickLaunchItem {
    QString name;
    QString target;
    QString args;
};

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(const QString& profile_name = "default", QWidget* parent = nullptr);
    ~MainWindow() override;

    void ShowAndActivate();
    void PrepareQuit();
    void QuitForUpdate(); // another program puts the new version in place and starts it

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onSwitchPage(int index);
    bool ShowSessionWindow(); // false if there is none
    void onSelectSidebarDevice(const QString& dev_id);
    void onProbeAndRegister();
    void WatchNetwork();
    void onConnectClicked();
    void onQuickConnectDevice(const QString& dev_id, const QString& pwd, const QString& alias,
                              bool view_only = false,
                              PendingToolAction pending_act = PendingToolAction::None,
                              const QString& launch_target = {},
                              const QString& launch_args = {});
    void onTriggerDeviceTool(PendingToolAction act,
                             const QString& launch_target = {},
                             const QString& launch_args = {});
    void onAddQuickLaunchItem();
    void onKickHostSession();
    void onLocalClipboardChanged();
    void onSignalStateChanged(bool connected);
    void onRegistered(bool ok, const QString& obs_ip, quint16 relay_port, const QString& error);
    void onIncomingCall(const IncomingCallInfo& info);
    void onConnectAck(const ConnectAckInfo& info);
    void onPeerDisconnected(const QString& session_id, const QString& reason);
    void onHostStatsTick();
    void onAppendLog(const QString& msg);

private:
    void BuildUi();
    QWidget* BuildSettingsPage(); // settings_page.cpp
    void onProbed(const NatProbeResult& result);
    void RefreshNetworkStatus();
    static QStringList CurrentLanIps(); // and the public IPv6 addresses
#ifdef _WIN32
    void EnsureFirewallRule();
    bool firewall_blocked_ = false;
#endif
    void LoadSettings();
    void SaveSettings();
    void UpdatePowerAssertion();
    void SetupSystemTray();
    void UpdateTrayStatus();
    void ApplyAutoStart(bool enable);
    void CheckForUpdates(bool silent);
    void StartDownloadAndInstallUpdate(const QString& url_str, const QString& remote_version);
    void TellViewerAboutRestart();
    void RequestViewerSession(const QString& target_id, const QString& password);
    void StopUpdateReconnect();
    void QueryDeviceStatus();
    void onDeviceStatus(const QStringList& online, const QStringList& updating);
    void SaveDevicesStore();
    void UpsertDeviceRecord(const QString& dev_id, const QString& pwd, const QString& alias, bool mark_favorite_if_new);
    void ToggleFavoriteDevice(const QString& dev_id);
    void RenameDevice(const QString& dev_id);
    void DeleteDevice(const QString& dev_id);
    void RebuildDeviceViews();
    void RefreshSelectedDeviceHero();
    QList<QuickLaunchItem> LoadQuickLaunchItems(const QString& dev_id) const;
    void SaveQuickLaunchItems(const QString& dev_id, const QList<QuickLaunchItem>& items) const;
    void RebuildQuickLaunchPanel();
    void CopyWithFeedback(const QString& text, QPushButton* btn, const QString& done_text = QStringLiteral("✓ 已复制"));
    QString CoverImagePath(const QString& dev_id) const;
    void SaveDeviceCover(const QString& dev_id, const QByteArray& jpeg);
    QString FormatDeviceId(const QString& raw) const;
    QString LookupAlias(const QString& dev_id) const;
    QString GenerateDeviceId() const;
    static QString GeneratePassword();
    static bool IsGoodPassword(const QString& password);
    void SetPassword(const QString& password);

    QString profile_name_;
    QString device_id_;
    QString selected_device_id_; // "__SELF__" for local machine, or saved device_id
    QStringList lan_ips_;
    QStringList seen_lan_ips_; // at the last look, if different
    QString server_host_;
    uint16_t signal_port_ = 0, stun1_port_ = 0, stun2_port_ = 0;
    // The controlled side's session. Ending one takes a moment and happens beside the main thread.
    bool HostBusy() const { return remote_host_.IsRunning() || host_stop_thread_; }    // uses the UDP socket
    bool HostActive() const { return remote_host_.IsRunning() && !host_stop_thread_; } // may be used
    void EndHostSession(bool may_lock);
    bool WantsLock() const;
    void LogLock(bool ok);
    QThread* host_stop_thread_ = nullptr;
    QElapsedTimer host_stop_clock_;
    std::unique_ptr<IncomingCallInfo> pending_call_; // came while the one before was ending
    QThread* probe_thread_ = nullptr;
    bool probe_wanted_ = false; // as soon as the socket is free
    bool probe_again_ = false;  // a repeat after a failure, the connection to the server is fine
    int probe_failures_ = 0;
    qint64 next_probe_ms_ = 0;
    QTimer network_timer_;
    NatProbeResult nat_info_;
    QVector<SavedDevice> saved_devices_;

    UdpP2PTransport host_transport_;
    UdpP2PTransport viewer_transport_;
    RemoteHost remote_host_;
    SignalClient signal_client_;
    PowerManager power_mgr_;

    QString active_host_session_id_;
    QString active_host_peer_id_;
    QString pending_viewer_session_id_;
    QString pending_viewer_alias_;
    enum class DeviceState { Unknown, Online, Offline, Updating };
    DeviceState StateOf(const QString& dev_id) const;
    QHash<QString, DeviceState> device_states_; // what the server last said
    QTimer status_timer_;
    QString pending_viewer_pwd_;
    UpdateReconnector update_reconnect_; // the computer being viewed restarts for an update
    int pending_viewer_bitrate_ = 8000;
    int pending_viewer_fps_ = 60;
    bool pending_viewer_view_only_ = false;
    PendingToolAction pending_viewer_action_ = PendingToolAction::None;
    QString pending_viewer_launch_target_;
    QString pending_viewer_launch_args_;
    VideoWindow* video_window_ = nullptr;

    bool ignore_next_host_clip_ = false;
    QString last_host_clip_;
    bool loading_settings_ = false;

    // Left Sidebar (Screenshot-matched)
    QVBoxLayout* sidebar_devices_layout_ = nullptr;
    QWidget* sidebar_devices_scroll_ = nullptr;
    QPushButton* nav_all_devices_btn_ = nullptr;
    QPushButton* nav_assist_btn_ = nullptr;
    QPushButton* nav_favorites_btn_ = nullptr;
    QPushButton* nav_settings_btn_ = nullptr;
    QStackedWidget* pages_ = nullptr;

    // Page 0: Device Detail Hero View (1:1 Screenshot-matched!)
    StatusPill* hero_status_pill_ = nullptr;
    QLabel* hero_device_name_ = nullptr;
    QPushButton* hero_more_btn_ = nullptr;
    QFrame* hero_banner_ = nullptr;
    QLabel* hero_banner_tag_ = nullptr;
    QLabel* hero_banner_lbl_ = nullptr;
    QPushButton* hero_banner_btn_ = nullptr;
    QWidget* hero_backdrop_ = nullptr;
    QLabel* hero_center_status_lbl_ = nullptr;
    QPushButton* hero_primary_btn_ = nullptr;
    QPushButton* hero_file_btn_ = nullptr;
    QPushButton* hero_viewonly_btn_ = nullptr;
    QPushButton* hero_term_btn_ = nullptr;
    QPushButton* hero_tunnel_btn_ = nullptr;
    QPushButton* hero_grid_btn_ = nullptr;
    QWidget* quick_launch_section_ = nullptr;
    QWidget* quick_launch_tiles_ = nullptr;
    QWidget* self_cred_panel_ = nullptr;
    QLabel* device_id_lbl_ = nullptr;
    QLineEdit* password_edit_ = nullptr;
    QPushButton* weak_password_btn_ = nullptr;
    QString password_; // the one in use; password_edit_ may be half typed
    QCheckBox* allow_control_chk_ = nullptr;
    QCheckBox* allow_input_chk_ = nullptr;
    QCheckBox* auto_clip_chk_ = nullptr;
    QCheckBox* default_privacy_chk_ = nullptr;
    QCheckBox* lock_on_end_chk_ = nullptr;
#ifdef _WIN32
    void RefreshSecureService();
    void ChangeSecureService(bool install);
    QCheckBox* secure_service_chk_ = nullptr;
    QLabel* secure_service_hint_ = nullptr;
#endif
    bool session_locked_ = false; // already done for the current session

    // Page 1: Remote Assist & History
    QLabel* assist_my_id_lbl_ = nullptr;
    QLineEdit* target_id_edit_ = nullptr;
    QLineEdit* target_pwd_edit_ = nullptr;
    QComboBox* init_quality_combo_ = nullptr;
    QComboBox* init_fps_combo_ = nullptr;
    QCheckBox* fav_after_connect_chk_ = nullptr;
    QVBoxLayout* history_cards_layout_ = nullptr;

    // Page 2: Favorite Devices
    QVBoxLayout* fav_cards_layout_ = nullptr;

    // Page 3: Settings
    QComboBox* max_res_combo_ = nullptr;
    QCheckBox* fec_chk_ = nullptr;
    QCheckBox* prevent_sleep_chk_ = nullptr;
    QComboBox* close_action_combo_ = nullptr; // data: true = keep running in the tray
    QCheckBox* key_map_chk_ = nullptr;
    QCheckBox* auto_start_chk_ = nullptr;
    QCheckBox* auto_update_chk_ = nullptr;
    QPushButton* check_update_btn_ = nullptr;
    QLabel* endpoint_detail_lbl_ = nullptr;

    // Background System Tray / macOS Menu Bar Icon & Updater
    QSystemTrayIcon* tray_icon_ = nullptr;
    QMenu* tray_menu_ = nullptr;
    QAction* tray_id_act_ = nullptr;
    QAction* tray_allow_act_ = nullptr;
    QAction* tray_autostart_act_ = nullptr;
    QNetworkAccessManager* net_mgr_ = nullptr;
    bool checking_update_ = false;
    bool really_quit_ = false;

    // Page 4: Logs
    QPlainTextEdit* log_edit_ = nullptr;
    QTimer host_stats_timer_;
};

} // namespace openremote
