#pragma once

#include <QButtonGroup>
#include <QFrame>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QMainWindow>
#include <QMutex>
#include <QPushButton>
#include <QTimer>
#include <QWidget>

#include "remote_viewer.h"

namespace uuremote {

class VideoCanvasWidget : public QWidget {
    Q_OBJECT
public:
    explicit VideoCanvasWidget(RemoteViewer* viewer, QWidget* parent = nullptr);

    void UpdateFrame(const QImage& img);
    void SetInputEnabled(bool enabled) { input_enabled_ = enabled; }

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
    QImage frame_;
    bool input_enabled_ = true;
};

class VideoWindow : public QMainWindow {
    Q_OBJECT
public:
    VideoWindow(const QString& session_id, const QString& target_id,
                const QString& target_alias,
                UdpP2PTransport* transport, const PeerCandidates& peer,
                int init_bitrate_kbps = 8000, int init_fps = 60,
                bool auto_clipboard = true,
                QWidget* parent = nullptr);
    ~VideoWindow() override;

    QString SessionId() const { return session_id_; }
    QString TargetId() const { return target_id_; }

signals:
    void sessionClosed(const QString& session_id, const QString& target_id);

protected:
    void closeEvent(QCloseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private slots:
    void onStatsTick();
    void onLocalClipboardChanged();
    void onToggleControlCenter();
    void onTogglePrivacyScreen(bool checked);
    void onToggleAutoClipboard(bool checked);
    void onApplyQuality(int bitrate_kbps, int fps);
    void onToggleFullscreen();

private:
    void BuildFloatingControlCenter();
    void RepositionOverlays();
    void RebuildDisplayButtons(const DisplayListPayload& list);

    QString session_id_;
    QString target_id_;
    QString target_alias_;
    RemoteViewer viewer_;

    int cur_bitrate_kbps_ = 8000;
    int cur_fps_ = 60;
    bool auto_clipboard_ = true;
    bool ignore_next_clip_ = false;
    QString last_remote_clip_;

    VideoCanvasWidget* canvas_ = nullptr;

    // Top-right UU-style Floating Hub Capsule + Expandable Control Center Drawer
    QFrame* hub_bar_ = nullptr;
    QLabel* hub_dot_lbl_ = nullptr;
    QLabel* hub_status_lbl_ = nullptr;
    QPushButton* hub_cc_btn_ = nullptr;

    QFrame* cc_panel_ = nullptr;
    QLabel* cc_link_badge_ = nullptr;
    QLabel* cc_metrics_lbl_ = nullptr;
    QWidget* display_btn_container_ = nullptr;
    QHBoxLayout* display_btn_layout_ = nullptr;
    QButtonGroup* bitrate_group_ = nullptr;
    QButtonGroup* fps_group_ = nullptr;
    QPushButton* tile_privacy_btn_ = nullptr;
    QPushButton* tile_clipboard_btn_ = nullptr;
    QPushButton* tile_fullscreen_btn_ = nullptr;

    QTimer stats_timer_;
};

} // namespace uuremote
