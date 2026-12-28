#pragma once

#include <QComboBox>
#include <QImage>
#include <QLabel>
#include <QMainWindow>
#include <QMutex>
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
                UdpP2PTransport* transport, const PeerCandidates& peer,
                QWidget* parent = nullptr);
    ~VideoWindow() override;

    QString SessionId() const { return session_id_; }
    QString TargetId() const { return target_id_; }

signals:
    void sessionClosed(const QString& session_id, const QString& target_id);

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onStatsTick();
    void onQualityChanged();
    void onSendClipboard();
    void onToggleFullscreen();

private:
    QString session_id_;
    QString target_id_;
    RemoteViewer viewer_;

    VideoCanvasWidget* canvas_ = nullptr;
    QLabel* link_badge_ = nullptr;
    QLabel* metrics_label_ = nullptr;
    QComboBox* bitrate_combo_ = nullptr;
    QComboBox* fps_combo_ = nullptr;
    QTimer stats_timer_;
};

} // namespace uuremote
