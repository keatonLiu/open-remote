#pragma once

#include <atomic>
#include <QButtonGroup>
#include <QElapsedTimer>
#include <QSize>
#include <QFrame>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QMainWindow>
#include <QMutex>
#include <QPointer>
#include <QPushButton>
#include <QSlider>
#include <QTimer>
#include <QSettings>
#include <QVariantAnimation>
#include <QWidget>

#include "remote_viewer.h"

namespace openremote {

class FileTransferDialog;
class RemoteTerminalDialog;
class PortMappingDialog;

enum class PendingToolAction {
    None = 0,
    FileTransfer,
    Terminal,
    PortMapping,
    LaunchApp,
};

// Chrome-style browser tab strip matching top floating bar:
// White active tab with rounded top corners & concave bottom flares, vector monitor icon,
// display index + hardware model name, hairline dividers, and optional "+" virtual screen button.
class ScreenTabBarWidget : public QWidget {
    Q_OBJECT
public:
    struct TabItem {
        uint8_t index = 0;
        uint32_t display_id = 0;
        bool is_primary = false;
        uint16_t width = 0;
        uint16_t height = 0;
        int16_t left = 0;
        int16_t top = 0;
        QString model_name;
    };

    explicit ScreenTabBarWidget(QWidget* parent = nullptr);

    void SetDisplays(const QList<TabItem>& tabs, int active_index, bool show_plus, bool virtual_active);
    void SetActiveIndex(int active_index);
    void SetMaxAvailableWidth(int max_w);
    QSize sizeHint() const override;

signals:
    void tabSelected(uint8_t index, uint32_t display_id);
    void virtualDisplayToggled(bool want_enable);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    QRect TabRectAt(int i) const;
    QRect PlusRect() const;
    int HitTest(const QPoint& pos) const; // >=0 tab idx, -2 plus button, -1 none
    void RecomputeLayout();

    QList<TabItem> tabs_;
    QList<int> tab_widths_;
    int active_index_ = 0;
    int hover_hit_ = -1;
    int prev_hover_hit_ = -1;
    double hover_alpha_ = 0.0;
    QVariantAnimation* hover_anim_ = nullptr;
    int max_avail_width_ = 960;
    bool show_plus_ = false;
    bool virtual_active_ = false;
};

// 4-bar signal strength icon matching screenshot (green/amber/red by RTT)
class SignalBarsWidget : public QWidget {
    Q_OBJECT
public:
    explicit SignalBarsWidget(QWidget* parent = nullptr);
    void SetRttMs(double rtt_ms, bool connected);

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    int bars_ = 4;
    QColor active_color_{16, 185, 129}; // emerald green
};

class VideoCanvasWidget : public QWidget {
    Q_OBJECT
public:
    explicit VideoCanvasWidget(RemoteViewer* viewer, QWidget* parent = nullptr);

    void UpdateFrame(const QImage& img);
    void UpdateFrameFromRaw(const uint8_t* bgra, uint32_t width, uint32_t height);
    void SetStatusText(const QString& text);
    void SetNotice(const QString& text); // banner over a frozen picture; empty hides it
    void ClearNotice(const QString& text);
    QImage SnapshotFrame() const;
    QRect WholePixels() const;
    void SetInputEnabled(bool enabled) { input_enabled_ = enabled; }
    bool IsInputEnabled() const { return input_enabled_; }
    void SetMacKeyMapEnabled(bool enabled) { mac_key_map_ = enabled; }
    bool IsMacKeyMapEnabled() const { return mac_key_map_; }
    void SetLocalCursorEnabled(bool enabled);
    void ApplyRemoteCursorShape(const CursorShapePayload& cp);
    void SendHookedKey(uint32_t vk, uint32_t scan_code, bool extended, bool down);
    void ReleaseGrabbedModifiers();

signals:
    void canvasClicked();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;

private:
    bool MapToNormalized(const QPointF& pos, uint16_t& out_x, uint16_t& out_y) const;
    QRectF ComputeDrawRect() const;

    RemoteViewer* viewer_ = nullptr;
    mutable QMutex frame_mtx_;
    QImage frame_;          // picture on screen
    QImage back_[2];        // spare buffers, so a new picture never has to copy one that is being painted
    QString status_text_{QStringLiteral("正在进行 P2P 打洞并等待远端首帧画面...")};
    QString notice_;
    std::atomic<bool> paint_pending_{false};
    // Gaming mice report 1000 times a second; the remote window system handles every single drag step
    void FlushMouseMove();
    QTimer move_timer_;
    QElapsedTimer move_clock_;
    InputEventPayload pending_move_{};
    bool move_pending_ = false;
    bool input_enabled_ = true;
#ifdef _WIN32
    bool mac_key_map_ = false; // Windows default: physical Win -> macOS Command, Ctrl -> Control (optional Ctrl<->Win swap)
#else
    bool mac_key_map_ = true;  // macOS default: physical Command -> Windows Ctrl
#endif
    bool local_cursor_enabled_ = true;
};

class HostUpdateOverlay;

class VideoWindow : public QMainWindow {
    Q_OBJECT
public:
    VideoWindow(const QString& session_id, const QString& target_id,
                const QString& target_alias,
                const QString& local_pub_ip,
                UdpP2PTransport* transport, const PeerCandidates& peer,
                int init_bitrate_kbps = 30000, int init_fps = 60,
                bool auto_clipboard = true,
                bool view_only = false,
                QWidget* parent = nullptr);
    ~VideoWindow() override;

    QString SessionId() const { return session_id_; }
    QString TargetId() const { return target_id_; }
    RemoteViewer* Viewer() { return &viewer_; }
    void SetKeyMap(bool on) { tile_keymap_btn_->setChecked(on); } // see "键盘" in the settings
    bool IsLinkConnected() const { return link_connected_; }
    QString TargetAlias() const { return target_alias_; }
    bool IsViewOnly() const { return view_only_; }

    // The host restarts for an update: ends the stream, keeps the window and covers the last picture
    void EnterUpdateWait(bool updating = true); // false: the host vanished without saying why
    bool IsWaitingForUpdate() const { return update_overlay_ != nullptr; }
    void ShowUpdateFailed(const QString& why);

    void SetPendingAction(PendingToolAction act,
                          const QString& launch_target = {},
                          const QString& launch_args = {});
    void OpenFileTransfer();
    void OpenTerminal();
    void OpenPortMapping();
    void LaunchRemoteApp(const QString& target, const QString& args = {});

signals:
    void sessionClosed(const QString& session_id, const QString& target_id);
    void coverCaptured(const QString& target_id, const QByteArray& jpeg);
    void qualityChanged(int bitrate_kbps, int fps);
    void launchResult(bool ok, const QString& message);
    void hostRestarting();     // entered the update wait
    void hostSilent();         // nothing heard for a while, repeated: is it still online?
    void reconnectRequested(); // "retry" on the update screen

protected:
    void closeEvent(QCloseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;
#ifdef _WIN32
    bool nativeEvent(const QByteArray& type, void* message, qintptr* result) override;
#endif

private slots:
    void onStatsTick();
    void onLocalClipboardChanged();
    void onToggleLatencyPopover();
    void onToggleControlCenter();
    void onTogglePrivacyScreen(bool checked);
    void onToggleAutoClipboard(bool checked);
    void onApplyQuality(int bitrate_kbps, int fps);
    void onToggleFullscreen();

private:
    void BuildFloatingTopBar();
    void BuildLatencyPopover();
    void BuildControlCenterPanel();
    void RepositionOverlays();
    // The window takes the shape of the remote screen, so that the picture fills it without black bars
    void ShapeWindow();
    int MinimumShapeWidth() const;
    double picture_aspect_ = 0; // width / height of the remote screen, 0 = not known yet
    // Full screen: the bar is out of the way until the handle at the top is touched
    void UpdateFullscreenBar();
    void ShowFloatingBar(bool on);
    bool bar_floating_ = false;
    int bar_away_ticks_ = 0;
    QTimer bar_timer_;
    QPushButton* bar_handle_ = nullptr;
    void ShowHint(const QString& text, int ms);
    bool old_host_told_ = false;
    void RebuildDisplayButtons(const DisplayListPayload& list);

    QString session_id_;
    QString target_id_;
    QString target_alias_;
    QString local_pub_ip_;
    QString remote_pub_ip_;
    RemoteViewer viewer_;

    StreamMetaPayload stream_meta_{};
    bool has_stream_meta_ = false;
    void ApplyHostStatus(const HostStatusPayload& status);
    void ApplyHostUpdate(const HostUpdatePayload& update);
    HostUpdateOverlay* update_overlay_ = nullptr;
    int silent_ticks_ = 0;
    QElapsedTimer update_notice_clock_; // running while the host reports a download
    QElapsedTimer host_status_clock_; // running while the host reports that it has no picture
    DisplayListPayload last_display_list_{};
    bool has_display_list_ = false;
    int pending_switch_idx_ = -1;
    uint32_t pending_switch_id_ = 0;
    qint64 pending_switch_ms_ = 0;
    QElapsedTimer session_clock_;

    int cur_bitrate_kbps_ = 30000;
    int cur_fps_ = 60;
    QSize sent_max_size_; // picture size limit the host was told
    QSize sent_view_size_; // picture area the host was told
    QSize last_view_size_; // at the last tick: the host hears of a resize once it is over
    QSize ViewPixels() const;
    QSize ScreenPixels() const;   // of the screen this window is on, landscape; empty if unknown
    QSize MaxPictureSize() const;
    uint8_t cur_codec_ = CODEC_H264;
    bool initial_qos_sent_ = false;
    bool auto_clipboard_ = true;
    bool view_only_ = false;
    bool ignore_next_clip_ = false;
    bool cover_emitted_ = false;
    int decoded_frame_counter_ = 0;
    QString last_remote_clip_;

    VideoCanvasWidget* canvas_ = nullptr;

    // 1. Frameless Chrome-Style Top Bar (Screen Tabs + Signal Bars + Duration + Control Center + Window Controls)
    QFrame* hub_bar_ = nullptr;
    ScreenTabBarWidget* screen_tab_bar_ = nullptr;
    QFrame* sig_pill_ = nullptr;
    SignalBarsWidget* top_signal_bars_ = nullptr;
    QPushButton* signal_capsule_btn_ = nullptr;
    QPushButton* hub_cc_btn_ = nullptr;
    QPushButton* win_max_btn_ = nullptr;
    QWidget* size_grip_ = nullptr;

    // 2. Screenshot-Matched Latency Detail Popover
    QFrame* latency_popover_ = nullptr;
    SignalBarsWidget* pop_signal_bars_ = nullptr;
    QLabel* pop_net_delay_lbl_ = nullptr;
    QLabel* pop_frame_delay_val_ = nullptr;
    QLabel* pop_fps_val_ = nullptr;
    QLabel* pop_bandwidth_val_ = nullptr;
    QLabel* pop_loss_val_ = nullptr;
    QLabel* pop_channel_val_ = nullptr;
    QLabel* pop_host_ip_val_ = nullptr;
    QLabel* pop_ctrl_ip_val_ = nullptr;
    QLabel* pop_version_val_ = nullptr;
    QLabel* pop_os_val_ = nullptr;
    QLabel* pop_codec_hw_val_ = nullptr;
    QLabel* pop_codec_mode_val_ = nullptr;
    QLabel* pop_capture_val_ = nullptr;

    // 3. Top-Right Expandable Control Center Drawer
    QFrame* cc_panel_ = nullptr;
    QWidget* display_btn_container_ = nullptr;
    QHBoxLayout* display_btn_layout_ = nullptr;
    QButtonGroup* bitrate_group_ = nullptr;
    QButtonGroup* fps_group_ = nullptr;
    QButtonGroup* codec_group_ = nullptr;
    QPushButton* tile_privacy_btn_ = nullptr;
    QPushButton* tile_clipboard_btn_ = nullptr;
    QPushButton* tile_cursor_btn_ = nullptr;
    QPushButton* tile_keymap_btn_ = nullptr;
    QPushButton* tile_fullscreen_btn_ = nullptr;

    QPointer<FileTransferDialog> fs_dialog_;
    QPointer<RemoteTerminalDialog> term_dialog_;
    QPointer<PortMappingDialog> tunnel_dialog_;
    bool link_connected_ = false;
    PendingToolAction pending_action_ = PendingToolAction::None;
    QString pending_launch_target_;
    QString pending_launch_args_;
    uint32_t next_launch_id_ = 1;

    QTimer stats_timer_;

    // Remote sound
    bool audio_on_ = true;
    int audio_volume_ = 100;
    bool audio_mute_host_ = false;
    QPushButton* audio_btn_ = nullptr;
    QPushButton* audio_mute_btn_ = nullptr;
    QSlider* audio_slider_ = nullptr;
    QLabel* audio_hint_ = nullptr;
    void ApplyAudio(bool save);
    void UpdateAudioHint();
};

} // namespace openremote
