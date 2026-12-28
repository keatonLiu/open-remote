#include "video_window.h"

#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>

namespace uuremote {

// ======================= VideoCanvasWidget =======================

VideoCanvasWidget::VideoCanvasWidget(RemoteViewer* viewer, QWidget* parent)
    : QWidget(parent), viewer_(viewer)
{
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_OpaquePaintEvent);
}

void VideoCanvasWidget::UpdateFrame(const QImage& img) {
    {
        QMutexLocker lk(&frame_mtx_);
        frame_ = img;
    }
    update();
}

QRectF VideoCanvasWidget::ComputeDrawRect() const {
    if (frame_.isNull() || frame_.width() == 0 || frame_.height() == 0) {
        return rect();
    }
    double win_w = width();
    double win_h = height();
    double aspect = static_cast<double>(frame_.width()) / frame_.height();
    double draw_w = win_w;
    double draw_h = win_w / aspect;
    if (draw_h > win_h) {
        draw_h = win_h;
        draw_w = win_h * aspect;
    }
    double x = (win_w - draw_w) * 0.5;
    double y = (win_h - draw_h) * 0.5;
    return QRectF(x, y, draw_w, draw_h);
}

void VideoCanvasWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(9, 13, 20));

    QImage local;
    {
        QMutexLocker lk(&frame_mtx_);
        local = frame_;
    }

    if (local.isNull()) {
        p.setPen(QColor(132, 150, 176));
        QFont f = p.font();
        f.setPointSize(13);
        p.setFont(f);
        p.drawText(rect(), Qt::AlignCenter, QStringLiteral("正在进行 P2P 打洞并等待远端首帧画面 (H.264)..."));
        return;
    }

    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    QRectF target = ComputeDrawRect();
    p.drawImage(target, local);
}

bool VideoCanvasWidget::MapToNormalized(const QPointF& pos, uint16_t& out_x, uint16_t& out_y) const {
    QMutexLocker lk(&frame_mtx_);
    if (frame_.isNull()) return false;
    QRectF r = ComputeDrawRect();
    if (r.width() <= 1.0 || r.height() <= 1.0) return false;
    double nx = (pos.x() - r.left()) / r.width();
    double ny = (pos.y() - r.top()) / r.height();
    nx = std::clamp(nx, 0.0, 1.0);
    ny = std::clamp(ny, 0.0, 1.0);
    out_x = static_cast<uint16_t>(nx * 65535.0);
    out_y = static_cast<uint16_t>(ny * 65535.0);
    return true;
}

void VideoCanvasWidget::mouseMoveEvent(QMouseEvent* event) {
    if (!input_enabled_ || !viewer_) return;
    uint16_t nx = 0, ny = 0;
    if (!MapToNormalized(event->position(), nx, ny)) return;
    InputEventPayload ev{};
    ev.event_type = INPUT_MOUSE_MOVE;
    ev.x = nx;
    ev.y = ny;
    viewer_->SendInputEvent(ev, false);
}

void VideoCanvasWidget::mousePressEvent(QMouseEvent* event) {
    setFocus();
    if (!input_enabled_ || !viewer_) return;
    uint16_t nx = 0, ny = 0;
    if (!MapToNormalized(event->position(), nx, ny)) return;
    InputEventPayload ev{};
    ev.event_type = INPUT_MOUSE_DOWN;
    ev.x = nx;
    ev.y = ny;
    if (event->button() == Qt::LeftButton) ev.button = 1;
    else if (event->button() == Qt::RightButton) ev.button = 2;
    else if (event->button() == Qt::MiddleButton) ev.button = 3;
    else return;
    viewer_->SendInputEvent(ev, true);
}

void VideoCanvasWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (!input_enabled_ || !viewer_) return;
    uint16_t nx = 0, ny = 0;
    if (!MapToNormalized(event->position(), nx, ny)) return;
    InputEventPayload ev{};
    ev.event_type = INPUT_MOUSE_UP;
    ev.x = nx;
    ev.y = ny;
    if (event->button() == Qt::LeftButton) ev.button = 1;
    else if (event->button() == Qt::RightButton) ev.button = 2;
    else if (event->button() == Qt::MiddleButton) ev.button = 3;
    else return;
    viewer_->SendInputEvent(ev, true);
}

void VideoCanvasWidget::wheelEvent(QWheelEvent* event) {
    if (!input_enabled_ || !viewer_) return;
    InputEventPayload ev{};
    ev.event_type = INPUT_MOUSE_WHEEL;
    ev.wheel_delta = static_cast<int16_t>(event->angleDelta().y());
    viewer_->SendInputEvent(ev, false);
}

namespace {

uint32_t QtKeyToWinVk(const QKeyEvent* event) {
#ifdef _WIN32
    if (event->nativeVirtualKey() != 0) return event->nativeVirtualKey();
#endif
    int k = event->key();
    if (k >= Qt::Key_A && k <= Qt::Key_Z) return static_cast<uint32_t>(k);
    if (k >= Qt::Key_0 && k <= Qt::Key_9) return static_cast<uint32_t>(k);
    if (k >= Qt::Key_F1 && k <= Qt::Key_F12) return static_cast<uint32_t>(0x70 + (k - Qt::Key_F1));
    switch (k) {
    case Qt::Key_Backspace: return 0x08;
    case Qt::Key_Tab:       return 0x09;
    case Qt::Key_Return:
    case Qt::Key_Enter:     return 0x0D;
    case Qt::Key_Shift:     return 0x10;
    case Qt::Key_Control:   return 0x11;
    case Qt::Key_Alt:       return 0x12;
    case Qt::Key_CapsLock:  return 0x14;
    case Qt::Key_Escape:    return 0x1B;
    case Qt::Key_Space:     return 0x20;
    case Qt::Key_PageUp:    return 0x21;
    case Qt::Key_PageDown:  return 0x22;
    case Qt::Key_End:       return 0x23;
    case Qt::Key_Home:      return 0x24;
    case Qt::Key_Left:      return 0x25;
    case Qt::Key_Up:        return 0x26;
    case Qt::Key_Right:     return 0x27;
    case Qt::Key_Down:      return 0x28;
    case Qt::Key_Insert:    return 0x2D;
    case Qt::Key_Delete:    return 0x2E;
    case Qt::Key_Meta:      return 0x5B;
    case Qt::Key_Semicolon: return 0xBA;
    case Qt::Key_Equal:     return 0xBB;
    case Qt::Key_Comma:     return 0xBC;
    case Qt::Key_Minus:     return 0xBD;
    case Qt::Key_Period:    return 0xBE;
    case Qt::Key_Slash:     return 0xBF;
    case Qt::Key_QuoteLeft: return 0xC0;
    case Qt::Key_BracketLeft:  return 0xDB;
    case Qt::Key_Backslash:    return 0xDC;
    case Qt::Key_BracketRight: return 0xDD;
    case Qt::Key_Apostrophe:   return 0xDE;
    default: return 0;
    }
}

} // namespace

void VideoCanvasWidget::keyPressEvent(QKeyEvent* event) {
    if (!input_enabled_ || !viewer_) return;
    InputEventPayload ev{};
    ev.event_type = INPUT_KEY_DOWN;
    ev.vk_code = QtKeyToWinVk(event);
#ifdef _WIN32
    ev.scan_code = event->nativeScanCode();
#endif
    if (ev.vk_code != 0) {
        viewer_->SendInputEvent(ev, true);
    }
}

void VideoCanvasWidget::keyReleaseEvent(QKeyEvent* event) {
    if (!input_enabled_ || !viewer_) return;
    InputEventPayload ev{};
    ev.event_type = INPUT_KEY_UP;
    ev.vk_code = QtKeyToWinVk(event);
#ifdef _WIN32
    ev.scan_code = event->nativeScanCode();
#endif
    if (ev.vk_code != 0) {
        viewer_->SendInputEvent(ev, true);
    }
}

// ======================= VideoWindow =======================

VideoWindow::VideoWindow(const QString& session_id, const QString& target_id,
                         UdpP2PTransport* transport, const PeerCandidates& peer,
                         QWidget* parent)
    : QMainWindow(parent), session_id_(session_id), target_id_(target_id)
{
    setWindowTitle(QStringLiteral("UURemote 远程控制 - 设备 %1").arg(target_id_));
    resize(1280, 780);

    auto* central = new QWidget(this);
    auto* root_lay = new QVBoxLayout(central);
    root_lay->setContentsMargins(0, 0, 0, 0);
    root_lay->setSpacing(0);

    // Top UU-style compact control toolbar
    auto* toolbar = new QWidget(central);
    toolbar->setObjectName("VideoToolbar");
    toolbar->setFixedHeight(44);
    auto* tb_lay = new QHBoxLayout(toolbar);
    tb_lay->setContentsMargins(12, 4, 12, 4);
    tb_lay->setSpacing(10);

    auto* dev_lbl = new QLabel(QStringLiteral("远程设备: %1").arg(target_id_), toolbar);
    dev_lbl->setStyleSheet("font-weight:700; color:#FFFFFF;");
    tb_lay->addWidget(dev_lbl);

    link_badge_ = new QLabel(QStringLiteral("打洞连接中..."), toolbar);
    link_badge_->setProperty("class", "Badge");
    link_badge_->setStyleSheet("background-color:#263449; color:#9FB0C7; border-radius:10px; padding:3px 10px; font-weight:700;");
    tb_lay->addWidget(link_badge_);

    metrics_label_ = new QLabel(QStringLiteral("RTT -- ms | -- FPS | -- Mbps"), toolbar);
    metrics_label_->setStyleSheet("color:#9AB0C9; font-family:Consolas,monospace; font-size:12px;");
    tb_lay->addWidget(metrics_label_);
    tb_lay->addStretch(1);

    bitrate_combo_ = new QComboBox(toolbar);
    bitrate_combo_->addItem(QStringLiteral("流畅 4Mbps"), 4000);
    bitrate_combo_->addItem(QStringLiteral("高清 8Mbps"), 8000);
    bitrate_combo_->addItem(QStringLiteral("超清 16Mbps"), 16000);
    bitrate_combo_->addItem(QStringLiteral("蓝光 30Mbps"), 30000);
    bitrate_combo_->setCurrentIndex(1);
    bitrate_combo_->setFixedHeight(30);
    connect(bitrate_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &VideoWindow::onQualityChanged);
    tb_lay->addWidget(bitrate_combo_);

    fps_combo_ = new QComboBox(toolbar);
    fps_combo_->addItem(QStringLiteral("30 FPS"), 30);
    fps_combo_->addItem(QStringLiteral("60 FPS"), 60);
    fps_combo_->addItem(QStringLiteral("90 FPS"), 90);
    fps_combo_->setCurrentIndex(1);
    fps_combo_->setFixedHeight(30);
    connect(fps_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &VideoWindow::onQualityChanged);
    tb_lay->addWidget(fps_combo_);

    auto* idr_btn = new QPushButton(QStringLiteral("刷新画面"), toolbar);
    idr_btn->setProperty("class", "SecondaryBtn");
    idr_btn->setFixedHeight(30);
    connect(idr_btn, &QPushButton::clicked, this, [this]() { viewer_.RequestKeyFrame(); });
    tb_lay->addWidget(idr_btn);

    auto* clip_btn = new QPushButton(QStringLiteral("传剪贴板"), toolbar);
    clip_btn->setProperty("class", "SecondaryBtn");
    clip_btn->setFixedHeight(30);
    connect(clip_btn, &QPushButton::clicked, this, &VideoWindow::onSendClipboard);
    tb_lay->addWidget(clip_btn);

    auto* taskmgr_btn = new QPushButton(QStringLiteral("任务管理器"), toolbar);
    taskmgr_btn->setProperty("class", "SecondaryBtn");
    taskmgr_btn->setFixedHeight(30);
    connect(taskmgr_btn, &QPushButton::clicked, this, [this]() {
        InputEventPayload ev{};
        ev.event_type = INPUT_SPECIAL_CAD;
        viewer_.SendInputEvent(ev, true);
    });
    tb_lay->addWidget(taskmgr_btn);

    auto* fs_btn = new QPushButton(QStringLiteral("全屏"), toolbar);
    fs_btn->setProperty("class", "SecondaryBtn");
    fs_btn->setFixedHeight(30);
    connect(fs_btn, &QPushButton::clicked, this, &VideoWindow::onToggleFullscreen);
    tb_lay->addWidget(fs_btn);

    auto* close_btn = new QPushButton(QStringLiteral("断开"), toolbar);
    close_btn->setProperty("class", "DangerBtn");
    close_btn->setFixedHeight(30);
    connect(close_btn, &QPushButton::clicked, this, &VideoWindow::close);
    tb_lay->addWidget(close_btn);

    root_lay->addWidget(toolbar);

    canvas_ = new VideoCanvasWidget(&viewer_, central);
    root_lay->addWidget(canvas_, 1);
    setCentralWidget(central);

    // Start Viewer streaming engine
    viewer_.Start(
        transport, peer,
        [this](const uint8_t* bgra, uint32_t w, uint32_t h) {
            // Deep-copy into QImage for thread-safe GUI delivery
            QImage img(bgra, static_cast<int>(w), static_cast<int>(h), static_cast<int>(w * 4), QImage::Format_RGB32);
            QImage owned = img.copy();
            QMetaObject::invokeMethod(this, [this, owned]() {
                if (canvas_) canvas_->UpdateFrame(owned);
            }, Qt::QueuedConnection);
        },
        [this](const std::string& utf8_text) {
            QString qtext = QString::fromUtf8(utf8_text.data(), static_cast<qsizetype>(utf8_text.size()));
            QMetaObject::invokeMethod(this, [qtext]() {
                QApplication::clipboard()->setText(qtext);
            }, Qt::QueuedConnection);
        });

    stats_timer_.setInterval(500);
    connect(&stats_timer_, &QTimer::timeout, this, &VideoWindow::onStatsTick);
    stats_timer_.start();
}

VideoWindow::~VideoWindow() {
    stats_timer_.stop();
    viewer_.Stop();
}

void VideoWindow::closeEvent(QCloseEvent* event) {
    stats_timer_.stop();
    viewer_.Stop();
    emit sessionClosed(session_id_, target_id_);
    QMainWindow::closeEvent(event);
}

void VideoWindow::onQualityChanged() {
    QosConfigPayload cfg{};
    cfg.target_bitrate_kbps = static_cast<uint32_t>(bitrate_combo_->currentData().toInt());
    cfg.target_fps = static_cast<uint16_t>(fps_combo_->currentData().toInt());
    cfg.fec_enabled = 1;
    viewer_.SendQosConfig(cfg);
}

void VideoWindow::onSendClipboard() {
    QString txt = QApplication::clipboard()->text();
    if (!txt.isEmpty()) {
        viewer_.SendClipboard(txt.toUtf8().toStdString());
    }
}

void VideoWindow::onToggleFullscreen() {
    if (isFullScreen()) showNormal();
    else showFullScreen();
}

void VideoWindow::onStatsTick() {
    auto st = viewer_.GetStats();
    switch (st.transport.mode) {
    case LinkMode::P2P_LAN:
        link_badge_->setText(QStringLiteral("● P2P 局域网直连"));
        link_badge_->setStyleSheet("background-color:rgba(0,223,162,0.18); color:#00DFA2; border-radius:10px; padding:3px 10px; font-weight:700;");
        break;
    case LinkMode::P2P_WAN:
        link_badge_->setText(QStringLiteral("● P2P 公网打洞直连"));
        link_badge_->setStyleSheet("background-color:rgba(43,127,255,0.22); color:#60A5FA; border-radius:10px; padding:3px 10px; font-weight:700;");
        break;
    case LinkMode::RELAY:
        link_badge_->setText(QStringLiteral("● 服务器中继转发"));
        link_badge_->setStyleSheet("background-color:rgba(245,158,11,0.22); color:#FBBF24; border-radius:10px; padding:3px 10px; font-weight:700;");
        break;
    default:
        link_badge_->setText(QStringLiteral("○ 正在打洞..."));
        link_badge_->setStyleSheet("background-color:#263449; color:#9FB0C7; border-radius:10px; padding:3px 10px; font-weight:700;");
        break;
    }

    metrics_label_->setText(QStringLiteral("%1x%2 | RTT %3ms | %4 FPS | %5 Mbps | Enc %6ms Dec %7ms | FEC+%8")
        .arg(st.width).arg(st.height)
        .arg(st.transport.rtt_ms, 0, 'f', 1)
        .arg(st.render_fps, 0, 'f', 0)
        .arg(st.bitrate_mbps, 0, 'f', 1)
        .arg(st.encode_ms, 0, 'f', 0)
        .arg(st.decode_ms, 0, 'f', 0)
        .arg(st.fec_recovered_frags));
}

} // namespace uuremote
