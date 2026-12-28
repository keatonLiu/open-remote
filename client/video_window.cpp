#include "video_window.h"

#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>

namespace uuremote {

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
    p.fillRect(rect(), QColor(8, 11, 17));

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
    emit canvasClicked();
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
                         const QString& target_alias,
                         UdpP2PTransport* transport, const PeerCandidates& peer,
                         int init_bitrate_kbps, int init_fps, bool auto_clipboard,
                         QWidget* parent)
    : QMainWindow(parent),
      session_id_(session_id),
      target_id_(target_id),
      target_alias_(target_alias),
      cur_bitrate_kbps_(init_bitrate_kbps),
      cur_fps_(init_fps),
      auto_clipboard_(auto_clipboard)
{
    QString title = target_alias_.isEmpty()
        ? QStringLiteral("UU Remote - 设备 %1").arg(target_id_)
        : QStringLiteral("UU Remote - %1 (%2)").arg(target_alias_, target_id_);
    setWindowTitle(title);
    resize(1340, 820);

    canvas_ = new VideoCanvasWidget(&viewer_, this);
    setCentralWidget(canvas_);

    BuildFloatingControlCenter();

    // Clicking the video canvas collapses the Control Center drawer automatically
    connect(canvas_, &VideoCanvasWidget::canvasClicked, this, [this]() {
        if (cc_panel_ && cc_panel_->isVisible()) {
            cc_panel_->hide();
            hub_cc_btn_->setText(QStringLiteral("⚙ 控制中心 ▾"));
        }
    });

    // Auto clipboard sync: local -> remote
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, &VideoWindow::onLocalClipboardChanged);

    // Start Viewer streaming engine with DisplayList & PrivacyState callbacks
    viewer_.Start(
        transport, peer,
        [this](const uint8_t* bgra, uint32_t w, uint32_t h) {
            QImage img(bgra, static_cast<int>(w), static_cast<int>(h), static_cast<int>(w * 4), QImage::Format_RGB32);
            QImage owned = img.copy();
            QMetaObject::invokeMethod(this, [this, owned]() {
                if (canvas_) canvas_->UpdateFrame(owned);
            }, Qt::QueuedConnection);
        },
        [this](const std::string& utf8_text) {
            QString qtext = QString::fromUtf8(utf8_text.data(), static_cast<qsizetype>(utf8_text.size()));
            QMetaObject::invokeMethod(this, [this, qtext]() {
                if (!auto_clipboard_ || qtext.isEmpty() || qtext == last_remote_clip_) return;
                last_remote_clip_ = qtext;
                ignore_next_clip_ = true;
                QApplication::clipboard()->setText(qtext);
            }, Qt::QueuedConnection);
        },
        [this](const DisplayListPayload& dl) {
            QMetaObject::invokeMethod(this, [this, dl]() {
                RebuildDisplayButtons(dl);
            }, Qt::QueuedConnection);
        },
        [this](bool enabled, bool /*supported*/) {
            QMetaObject::invokeMethod(this, [this, enabled]() {
                if (tile_privacy_btn_) {
                    QSignalBlocker b(tile_privacy_btn_);
                    tile_privacy_btn_->setChecked(enabled);
                    tile_privacy_btn_->setText(enabled ? QStringLiteral("🛡 隐私屏 (已开启)") : QStringLiteral("🛡 隐私屏"));
                }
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

void VideoWindow::BuildFloatingControlCenter() {
    // -------- 1. Top-Right Floating Capsule Bar (UU Remote style) --------
    hub_bar_ = new QFrame(canvas_);
    hub_bar_->setObjectName("FloatingHubBar");
    auto* hb = new QHBoxLayout(hub_bar_);
    hb->setContentsMargins(12, 5, 8, 5);
    hb->setSpacing(8);

    hub_dot_lbl_ = new QLabel(QStringLiteral("●"), hub_bar_);
    hub_dot_lbl_->setStyleSheet("color:#9FB0C7; font-size:11px; background:transparent;");
    hb->addWidget(hub_dot_lbl_);

    hub_status_lbl_ = new QLabel(QStringLiteral("打洞中..."), hub_bar_);
    hub_status_lbl_->setStyleSheet("color:#DCE8F8; font-family:Consolas,'SF Mono',monospace; font-size:12px; font-weight:600; background:transparent;");
    hb->addWidget(hub_status_lbl_);

    hub_cc_btn_ = new QPushButton(QStringLiteral("⚙ 控制中心 ▾"), hub_bar_);
    hub_cc_btn_->setProperty("class", "HubAccentBtn");
    connect(hub_cc_btn_, &QPushButton::clicked, this, &VideoWindow::onToggleControlCenter);
    hb->addWidget(hub_cc_btn_);

    auto* quick_fs = new QPushButton(QStringLiteral("⛶"), hub_bar_);
    quick_fs->setToolTip(QStringLiteral("切换全屏"));
    quick_fs->setProperty("class", "HubBtn");
    quick_fs->setFixedWidth(30);
    connect(quick_fs, &QPushButton::clicked, this, &VideoWindow::onToggleFullscreen);
    hb->addWidget(quick_fs);

    auto* quick_close = new QPushButton(QStringLiteral("✕"), hub_bar_);
    quick_close->setToolTip(QStringLiteral("断开远程连接"));
    quick_close->setStyleSheet("background-color:rgba(244,63,94,0.22); color:#FB7185; border:1px solid rgba(244,63,94,0.45); border-radius:13px; padding:4px 8px; font-weight:700;");
    quick_close->setFixedWidth(30);
    connect(quick_close, &QPushButton::clicked, this, &VideoWindow::close);
    hb->addWidget(quick_close);

    hub_bar_->adjustSize();
    hub_bar_->show();

    // -------- 2. Top-Right Expandable Control Center Drawer --------
    cc_panel_ = new QFrame(canvas_);
    cc_panel_->setObjectName("ControlCenterPanel");
    cc_panel_->setFixedWidth(372);
    auto* lay = new QVBoxLayout(cc_panel_);
    lay->setContentsMargins(16, 14, 16, 16);
    lay->setSpacing(12);

    // Header: Device + Link Badge
    auto* hdr = new QHBoxLayout();
    QString head_title = target_alias_.isEmpty()
        ? QStringLiteral("设备 %1").arg(target_id_)
        : QStringLiteral("%1 (%2)").arg(target_alias_, target_id_);
    auto* dev_lbl = new QLabel(head_title, cc_panel_);
    dev_lbl->setStyleSheet("color:#FFFFFF; font-size:14px; font-weight:700; background:transparent;");
    hdr->addWidget(dev_lbl);
    hdr->addStretch(1);

    cc_link_badge_ = new QLabel(QStringLiteral("打洞中"), cc_panel_);
    cc_link_badge_->setStyleSheet("background-color:#263449; color:#9FB0C7; border-radius:9px; padding:3px 9px; font-size:11px; font-weight:700;");
    hdr->addWidget(cc_link_badge_);
    lay->addLayout(hdr);

    // Realtime Telemetry Strip
    cc_metrics_lbl_ = new QLabel(QStringLiteral("等待画面..."), cc_panel_);
    cc_metrics_lbl_->setWordWrap(true);
    cc_metrics_lbl_->setStyleSheet("background-color:#0D131E; border:1px solid #1E2C42; border-radius:8px; padding:8px 10px; color:#9AB0C9; font-family:Consolas,'SF Mono',monospace; font-size:11px;");
    lay->addWidget(cc_metrics_lbl_);

    // Multi-Screen Switcher
    auto* disp_lbl = new QLabel(QStringLiteral("多屏幕切换"), cc_panel_);
    disp_lbl->setProperty("class", "SectionTitle");
    disp_lbl->setStyleSheet("background:transparent;");
    lay->addWidget(disp_lbl);

    display_btn_container_ = new QWidget(cc_panel_);
    display_btn_container_->setStyleSheet("background:transparent;");
    display_btn_layout_ = new QHBoxLayout(display_btn_container_);
    display_btn_layout_->setContentsMargins(0, 0, 0, 0);
    display_btn_layout_->setSpacing(6);
    auto* placeholder_scr = new QPushButton(QStringLiteral("屏幕 1 (主)"), display_btn_container_);
    placeholder_scr->setProperty("class", "SegBtn");
    placeholder_scr->setCheckable(true);
    placeholder_scr->setChecked(true);
    display_btn_layout_->addWidget(placeholder_scr);
    lay->addWidget(display_btn_container_);

    // Video Quality (Bitrate) Segmented Buttons
    auto* q_lbl = new QLabel(QStringLiteral("画质码率"), cc_panel_);
    q_lbl->setProperty("class", "SectionTitle");
    q_lbl->setStyleSheet("background:transparent;");
    lay->addWidget(q_lbl);

    auto* br_row = new QHBoxLayout();
    br_row->setSpacing(6);
    bitrate_group_ = new QButtonGroup(cc_panel_);
    bitrate_group_->setExclusive(true);
    struct BrOpt { const char* name; int kbps; };
    BrOpt br_opts[] = {{"流畅 4M", 4000}, {"高清 8M", 8000}, {"超清 16M", 16000}, {"蓝光 30M", 30000}};
    for (const auto& o : br_opts) {
        auto* b = new QPushButton(QString::fromUtf8(o.name), cc_panel_);
        b->setProperty("class", "SegBtn");
        b->setCheckable(true);
        if (o.kbps == cur_bitrate_kbps_) b->setChecked(true);
        bitrate_group_->addButton(b, o.kbps);
        connect(b, &QPushButton::clicked, this, [this, kbps = o.kbps]() {
            onApplyQuality(kbps, cur_fps_);
        });
        br_row->addWidget(b);
    }
    lay->addLayout(br_row);

    // Frame Rate Segmented Buttons
    auto* fps_lbl = new QLabel(QStringLiteral("帧率上限"), cc_panel_);
    fps_lbl->setProperty("class", "SectionTitle");
    fps_lbl->setStyleSheet("background:transparent;");
    lay->addWidget(fps_lbl);

    auto* fps_row = new QHBoxLayout();
    fps_row->setSpacing(6);
    fps_group_ = new QButtonGroup(cc_panel_);
    fps_group_->setExclusive(true);
    int fps_opts[] = {30, 60, 90};
    for (int f : fps_opts) {
        auto* b = new QPushButton(QStringLiteral("%1 FPS").arg(f), cc_panel_);
        b->setProperty("class", "SegBtn");
        b->setCheckable(true);
        if (f == cur_fps_) b->setChecked(true);
        fps_group_->addButton(b, f);
        connect(b, &QPushButton::clicked, this, [this, f]() {
            onApplyQuality(cur_bitrate_kbps_, f);
        });
        fps_row->addWidget(b);
    }
    lay->addLayout(fps_row);

    // Quick Action Tiles (3x2 UU Remote Control Center Grid)
    auto* fn_lbl = new QLabel(QStringLiteral("快捷功能"), cc_panel_);
    fn_lbl->setProperty("class", "SectionTitle");
    fn_lbl->setStyleSheet("background:transparent;");
    lay->addWidget(fn_lbl);

    auto* grid = new QGridLayout();
    grid->setSpacing(8);

    tile_privacy_btn_ = new QPushButton(QStringLiteral("🛡 隐私屏"), cc_panel_);
    tile_privacy_btn_->setProperty("class", "TileBtn");
    tile_privacy_btn_->setCheckable(true);
    connect(tile_privacy_btn_, &QPushButton::toggled, this, &VideoWindow::onTogglePrivacyScreen);
    grid->addWidget(tile_privacy_btn_, 0, 0);

    tile_clipboard_btn_ = new QPushButton(QStringLiteral("📋 自动剪贴板"), cc_panel_);
    tile_clipboard_btn_->setProperty("class", "TileBtn");
    tile_clipboard_btn_->setCheckable(true);
    tile_clipboard_btn_->setChecked(auto_clipboard_);
    connect(tile_clipboard_btn_, &QPushButton::toggled, this, &VideoWindow::onToggleAutoClipboard);
    grid->addWidget(tile_clipboard_btn_, 0, 1);

    auto* tile_cad = new QPushButton(QStringLiteral("⌨ 任务管理器"), cc_panel_);
    tile_cad->setProperty("class", "TileBtn");
    connect(tile_cad, &QPushButton::clicked, this, [this]() {
        InputEventPayload ev{};
        ev.event_type = INPUT_SPECIAL_CAD;
        viewer_.SendInputEvent(ev, true);
    });
    grid->addWidget(tile_cad, 0, 2);

    auto* tile_idr = new QPushButton(QStringLiteral("🔄 刷新画面"), cc_panel_);
    tile_idr->setProperty("class", "TileBtn");
    connect(tile_idr, &QPushButton::clicked, this, [this]() { viewer_.RequestKeyFrame(); });
    grid->addWidget(tile_idr, 1, 0);

    tile_fullscreen_btn_ = new QPushButton(QStringLiteral("⛶ 全屏显示"), cc_panel_);
    tile_fullscreen_btn_->setProperty("class", "TileBtn");
    connect(tile_fullscreen_btn_, &QPushButton::clicked, this, &VideoWindow::onToggleFullscreen);
    grid->addWidget(tile_fullscreen_btn_, 1, 1);

    auto* tile_disc = new QPushButton(QStringLiteral("🔌 断开连接"), cc_panel_);
    tile_disc->setProperty("class", "TileDangerBtn");
    connect(tile_disc, &QPushButton::clicked, this, &VideoWindow::close);
    grid->addWidget(tile_disc, 1, 2);

    lay->addLayout(grid);

    cc_panel_->adjustSize();
    cc_panel_->hide();
    RepositionOverlays();
}

void VideoWindow::RepositionOverlays() {
    if (!canvas_ || !hub_bar_ || !cc_panel_) return;
    hub_bar_->adjustSize();
    int margin_r = 16;
    int margin_t = 12;
    int hx = std::max(8, canvas_->width() - hub_bar_->width() - margin_r);
    hub_bar_->move(hx, margin_t);
    hub_bar_->raise();

    cc_panel_->adjustSize();
    int cx = std::max(8, canvas_->width() - cc_panel_->width() - margin_r);
    int cy = margin_t + hub_bar_->height() + 8;
    cc_panel_->move(cx, cy);
    cc_panel_->raise();
}

void VideoWindow::RebuildDisplayButtons(const DisplayListPayload& list) {
    if (!display_btn_layout_ || list.count == 0) return;

    while (QLayoutItem* item = display_btn_layout_->takeAt(0)) {
        if (QWidget* w = item->widget()) w->deleteLater();
        delete item;
    }

    for (uint8_t i = 0; i < list.count; ++i) {
        const auto& d = list.displays[i];
        QString label = d.is_primary
            ? QStringLiteral("屏 %1 (主) %2×%3").arg(i + 1).arg(d.width).arg(d.height)
            : QStringLiteral("屏 %1 %2×%3").arg(i + 1).arg(d.width).arg(d.height);
        auto* btn = new QPushButton(label, display_btn_container_);
        btn->setProperty("class", "SegBtn");
        btn->setCheckable(true);
        btn->setChecked(i == list.active_index);
        connect(btn, &QPushButton::clicked, this, [this, idx = i]() {
            viewer_.SwitchDisplay(idx);
        });
        display_btn_layout_->addWidget(btn);
    }
    RepositionOverlays();
}

void VideoWindow::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    RepositionOverlays();
}

void VideoWindow::closeEvent(QCloseEvent* event) {
    stats_timer_.stop();
    viewer_.Stop();
    emit sessionClosed(session_id_, target_id_);
    QMainWindow::closeEvent(event);
}

void VideoWindow::onToggleControlCenter() {
    if (!cc_panel_) return;
    bool show = !cc_panel_->isVisible();
    cc_panel_->setVisible(show);
    hub_cc_btn_->setText(show ? QStringLiteral("⚙ 控制中心 ▴") : QStringLiteral("⚙ 控制中心 ▾"));
    RepositionOverlays();
}

void VideoWindow::onTogglePrivacyScreen(bool checked) {
    viewer_.SetPrivacyScreen(checked);
    tile_privacy_btn_->setText(checked ? QStringLiteral("🛡 隐私屏 (已开启)") : QStringLiteral("🛡 隐私屏"));
}

void VideoWindow::onToggleAutoClipboard(bool checked) {
    auto_clipboard_ = checked;
    if (checked) {
        onLocalClipboardChanged();
    }
}

void VideoWindow::onLocalClipboardChanged() {
    if (!auto_clipboard_) return;
    if (ignore_next_clip_) {
        ignore_next_clip_ = false;
        return;
    }
    QString txt = QApplication::clipboard()->text();
    if (txt.isEmpty() || txt == last_remote_clip_) return;
    last_remote_clip_ = txt;
    viewer_.SendClipboard(txt.toUtf8().toStdString());
}

void VideoWindow::onApplyQuality(int bitrate_kbps, int fps) {
    cur_bitrate_kbps_ = bitrate_kbps;
    cur_fps_ = fps;
    QosConfigPayload cfg{};
    cfg.target_bitrate_kbps = static_cast<uint32_t>(cur_bitrate_kbps_);
    cfg.target_fps = static_cast<uint16_t>(cur_fps_);
    cfg.fec_enabled = 1;
    viewer_.SendQosConfig(cfg);
}

void VideoWindow::onToggleFullscreen() {
    if (isFullScreen()) {
        showNormal();
        if (tile_fullscreen_btn_) tile_fullscreen_btn_->setText(QStringLiteral("⛶ 全屏显示"));
    } else {
        showFullScreen();
        if (tile_fullscreen_btn_) tile_fullscreen_btn_->setText(QStringLiteral("⛶ 退出全屏"));
    }
}

void VideoWindow::onStatsTick() {
    auto st = viewer_.GetStats();
    QString short_mode = QStringLiteral("打洞中");
    QString dot_color = "#9FB0C7";

    switch (st.transport.mode) {
    case LinkMode::P2P_LAN:
        short_mode = QStringLiteral("P2P局域网");
        dot_color = "#00DFA2";
        cc_link_badge_->setText(QStringLiteral("● P2P 局域网直连"));
        cc_link_badge_->setStyleSheet("background-color:rgba(0,223,162,0.18); color:#00DFA2; border-radius:9px; padding:3px 9px; font-size:11px; font-weight:700;");
        break;
    case LinkMode::P2P_WAN:
        short_mode = QStringLiteral("P2P公网");
        dot_color = "#60A5FA";
        cc_link_badge_->setText(QStringLiteral("● P2P 公网打洞直连"));
        cc_link_badge_->setStyleSheet("background-color:rgba(43,127,255,0.22); color:#60A5FA; border-radius:9px; padding:3px 9px; font-size:11px; font-weight:700;");
        break;
    case LinkMode::RELAY:
        short_mode = QStringLiteral("中继");
        dot_color = "#FBBF24";
        cc_link_badge_->setText(QStringLiteral("● 服务器中继转发"));
        cc_link_badge_->setStyleSheet("background-color:rgba(245,158,11,0.22); color:#FBBF24; border-radius:9px; padding:3px 9px; font-size:11px; font-weight:700;");
        break;
    default:
        cc_link_badge_->setText(QStringLiteral("○ 正在打洞..."));
        cc_link_badge_->setStyleSheet("background-color:#263449; color:#9FB0C7; border-radius:9px; padding:3px 9px; font-size:11px; font-weight:700;");
        break;
    }

    hub_dot_lbl_->setStyleSheet(QStringLiteral("color:%1; font-size:11px; background:transparent;").arg(dot_color));
    hub_status_lbl_->setText(QStringLiteral("%1  %2ms · %3FPS")
        .arg(short_mode)
        .arg(st.transport.rtt_ms, 0, 'f', 1)
        .arg(st.render_fps, 0, 'f', 0));

    cc_metrics_lbl_->setText(
        QStringLiteral("分辨率: %1×%2   帧率: %3 FPS   码率: %4 Mbps\n延迟 RTT: %5 ms   编码: %6 ms   解码: %7 ms   FEC修复: %8")
            .arg(st.width).arg(st.height)
            .arg(st.render_fps, 0, 'f', 0)
            .arg(st.bitrate_mbps, 0, 'f', 1)
            .arg(st.transport.rtt_ms, 0, 'f', 1)
            .arg(st.encode_ms, 0, 'f', 0)
            .arg(st.decode_ms, 0, 'f', 0)
            .arg(st.fec_recovered_frags));

    RepositionOverlays();
}

} // namespace uuremote
