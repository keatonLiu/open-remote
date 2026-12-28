#include "main_window.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QSettings>
#include <QStyle>
#include <QSysInfo>
#include <QUuid>
#include <QVBoxLayout>

namespace uuremote {

namespace {
constexpr const char* kSelfDeviceKey = "__SELF__";
}

MainWindow::MainWindow(const QString& profile_name, QWidget* parent)
    : QMainWindow(parent), profile_name_(profile_name), selected_device_id_(kSelfDeviceKey)
{
    setWindowTitle(profile_name_ == "default"
        ? QStringLiteral("OpenRemote 远程控制")
        : QStringLiteral("OpenRemote 远程控制 [%1]").arg(profile_name_));
    resize(1020, 680);
    setMinimumSize(880, 580);

    host_transport_.BindLocal(0);
    viewer_transport_.BindLocal(0);

    for (const auto& ip : UdpP2PTransport::EnumerateLanIPv4s()) {
        lan_ips_.append(QString::fromStdString(ip));
    }

    BuildUi();
    LoadSettings();
    RebuildDeviceViews();
    RefreshSelectedDeviceHero();

    connect(&signal_client_, &SignalClient::connectionStateChanged, this, &MainWindow::onSignalStateChanged);
    connect(&signal_client_, &SignalClient::registered, this, &MainWindow::onRegistered);
    connect(&signal_client_, &SignalClient::incomingCall, this, &MainWindow::onIncomingCall);
    connect(&signal_client_, &SignalClient::connectAck, this, &MainWindow::onConnectAck);
    connect(&signal_client_, &SignalClient::peerDisconnected, this, &MainWindow::onPeerDisconnected);
    connect(&signal_client_, &SignalClient::logMessage, this, &MainWindow::onAppendLog);
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, &MainWindow::onLocalClipboardChanged);

    host_stats_timer_.setInterval(700);
    connect(&host_stats_timer_, &QTimer::timeout, this, &MainWindow::onHostStatsTick);
    host_stats_timer_.start();

    QTimer::singleShot(150, this, &MainWindow::onProbeAndRegister);
}

MainWindow::~MainWindow() {
    SaveSettings();
    if (video_window_) {
        video_window_->close();
        video_window_ = nullptr;
    }
    remote_host_.Stop();
    signal_client_.DisconnectFromServer();
}

QString MainWindow::GenerateDeviceId() const {
    uint32_t v = QRandomGenerator::global()->bounded(100000000u, 999999999u);
    return QString::number(v);
}

QString MainWindow::GeneratePassword() const {
    uint32_t v = QRandomGenerator::global()->bounded(100000u, 999999u);
    return QString::number(v);
}

void MainWindow::BuildUi() {
    auto* central = new QWidget(this);
    auto* root = new QHBoxLayout(central);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ================= Left Sidebar (Screenshot-matched Light Frost) =================
    auto* sidebar = new QWidget(central);
    sidebar->setObjectName("Sidebar");
    sidebar->setFixedWidth(232);
    auto* sb_lay = new QVBoxLayout(sidebar);
    sb_lay->setContentsMargins(12, 16, 12, 14);
    sb_lay->setSpacing(4);

    // Brand row
    auto* brand_row = new QHBoxLayout();
    brand_row->setContentsMargins(6, 0, 6, 10);
    auto* brand_icon = new QLabel(QStringLiteral("◆"), sidebar);
    brand_icon->setStyleSheet("color:#2B75F3; font-size:20px; font-weight:800; background:transparent;");
    brand_row->addWidget(brand_icon);
    auto* brand_title = new QLabel(QStringLiteral("OpenRemote"), sidebar);
    brand_title->setObjectName("BrandTitle");
    brand_row->addWidget(brand_title);
    brand_row->addStretch(1);
    sb_lay->addLayout(brand_row);

    // Group 1: 我的设备
    auto* g1 = new QLabel(QStringLiteral("💻  我的设备"), sidebar);
    g1->setProperty("class", "GroupHeader");
    sb_lay->addWidget(g1);

    auto* dev_scroll = new QScrollArea(sidebar);
    dev_scroll->setWidgetResizable(true);
    dev_scroll->setMaximumHeight(240);
    auto* dev_holder = new QWidget(dev_scroll);
    dev_holder->setStyleSheet("background:transparent;");
    sidebar_devices_layout_ = new QVBoxLayout(dev_holder);
    sidebar_devices_layout_->setContentsMargins(0, 0, 0, 0);
    sidebar_devices_layout_->setSpacing(3);
    dev_scroll->setWidget(dev_holder);
    sb_lay->addWidget(dev_scroll);

    nav_all_devices_btn_ = new QPushButton(QStringLiteral("  ⊞  全部设备"), sidebar);
    nav_all_devices_btn_->setProperty("class", "NavBtn");
    connect(nav_all_devices_btn_, &QPushButton::clicked, this, [this]() { onSwitchPage(1); });
    sb_lay->addWidget(nav_all_devices_btn_);

    sb_lay->addSpacing(8);

    // Group 2: 远程协助
    auto* g2 = new QLabel(QStringLiteral("🔗  远程协助"), sidebar);
    g2->setProperty("class", "GroupHeader");
    sb_lay->addWidget(g2);

    nav_assist_btn_ = new QPushButton(QStringLiteral("  ↗  开始协助"), sidebar);
    nav_assist_btn_->setProperty("class", "NavBtn");
    connect(nav_assist_btn_, &QPushButton::clicked, this, [this]() { onSwitchPage(1); });
    sb_lay->addWidget(nav_assist_btn_);

    nav_favorites_btn_ = new QPushButton(QStringLiteral("  ★  收藏设备"), sidebar);
    nav_favorites_btn_->setProperty("class", "NavBtn");
    connect(nav_favorites_btn_, &QPushButton::clicked, this, [this]() { onSwitchPage(2); });
    sb_lay->addWidget(nav_favorites_btn_);

    sb_lay->addStretch(1);

    // Bottom status & Settings
    nat_badge_lbl_ = new QLabel(QStringLiteral("NAT: 探测中..."), sidebar);
    nat_badge_lbl_->setStyleSheet("background-color:#EAEFF7; color:#4E5969; border-radius:7px; padding:5px 9px; font-size:11px;");
    sb_lay->addWidget(nat_badge_lbl_);

    signal_status_lbl_ = new QLabel(QStringLiteral("○ 信令未连接"), sidebar);
    signal_status_lbl_->setStyleSheet("color:#7B8597; font-size:11px; padding:2px 6px 6px 6px; background:transparent;");
    sb_lay->addWidget(signal_status_lbl_);

    auto* sb_div = new QFrame(sidebar);
    sb_div->setFrameShape(QFrame::HLine);
    sb_div->setFixedHeight(1);
    sb_div->setStyleSheet("background-color:#E2E8F0; border:none;");
    sb_lay->addWidget(sb_div);

    nav_settings_btn_ = new QPushButton(QStringLiteral("  ⚙  设置"), sidebar);
    nav_settings_btn_->setProperty("class", "NavBtn");
    connect(nav_settings_btn_, &QPushButton::clicked, this, [this]() { onSwitchPage(3); });
    sb_lay->addWidget(nav_settings_btn_);

    nav_logs_btn_ = new QPushButton(QStringLiteral("  📄  链路日志"), sidebar);
    nav_logs_btn_->setProperty("class", "NavBtn");
    connect(nav_logs_btn_, &QPushButton::clicked, this, [this]() { onSwitchPage(4); });
    sb_lay->addWidget(nav_logs_btn_);

    root->addWidget(sidebar);

    // ================= Right Main Content Pages =================
    pages_ = new QStackedWidget(central);
    root->addWidget(pages_, 1);

    // ---------- Page 0: Screenshot-Matched Device Detail Hero Page ----------
    auto* hero_page = new QWidget(pages_);
    auto* hp_lay = new QVBoxLayout(hero_page);
    hp_lay->setContentsMargins(34, 26, 34, 24);
    hp_lay->setSpacing(14);

    // Top row: [● 在线] Device Name [★] [备注]
    auto* title_row = new QHBoxLayout();
    title_row->setSpacing(10);
    hero_status_pill_ = new QLabel(QStringLiteral("● 在线"), hero_page);
    hero_status_pill_->setProperty("class", "OnlinePill");
    hero_status_pill_->setStyleSheet("background-color:#1A1E24; color:#FFFFFF; border-radius:11px; padding:4px 11px; font-size:12px; font-weight:700;");
    title_row->addWidget(hero_status_pill_);

    hero_device_name_ = new QLabel(QSysInfo::machineHostName(), hero_page);
    hero_device_name_->setStyleSheet("color:#111827; font-size:21px; font-weight:800; background:transparent;");
    title_row->addWidget(hero_device_name_);
    title_row->addStretch(1);

    hero_star_btn_ = new QPushButton(QStringLiteral("☆"), hero_page);
    hero_star_btn_->setProperty("class", "StarBtn");
    connect(hero_star_btn_, &QPushButton::clicked, this, [this]() {
        if (selected_device_id_ != kSelfDeviceKey) {
            ToggleFavoriteDevice(selected_device_id_);
            RefreshSelectedDeviceHero();
        }
    });
    title_row->addWidget(hero_star_btn_);

    hero_rename_btn_ = new QPushButton(QStringLiteral("重命名"), hero_page);
    hero_rename_btn_->setProperty("class", "SecondaryBtn");
    connect(hero_rename_btn_, &QPushButton::clicked, this, [this]() {
        if (selected_device_id_ != kSelfDeviceKey) {
            RenameDevice(selected_device_id_);
            RefreshSelectedDeviceHero();
        }
    });
    title_row->addWidget(hero_rename_btn_);
    hp_lay->addLayout(title_row);

    // Blue Info Banner (Matches "被控中 本机正在控制此电脑 [断开所有远控]")
    hero_banner_ = new QFrame(hero_page);
    hero_banner_->setObjectName("InfoBanner");
    auto* bn_lay = new QHBoxLayout(hero_banner_);
    bn_lay->setContentsMargins(16, 10, 14, 10);
    bn_lay->setSpacing(10);

    hero_banner_lbl_ = new QLabel(QStringLiteral("📡  就绪 · P2P 直连引擎已启动，支持多屏幕、隐私屏与自动剪贴板"), hero_banner_);
    hero_banner_lbl_->setStyleSheet("color:#1D63DB; font-size:13px; font-weight:600; background:transparent;");
    bn_lay->addWidget(hero_banner_lbl_, 1);

    hero_banner_disc_btn_ = new QPushButton(QStringLiteral("断开所有远控"), hero_banner_);
    hero_banner_disc_btn_->setProperty("class", "SecondaryBtn");
    hero_banner_disc_btn_->setVisible(false);
    connect(hero_banner_disc_btn_, &QPushButton::clicked, this, [this]() {
        if (remote_host_.IsRunning()) onKickHostSession();
        if (video_window_) video_window_->close();
        RefreshSelectedDeviceHero();
    });
    bn_lay->addWidget(hero_banner_disc_btn_);
    hp_lay->addWidget(hero_banner_);

    // Central Hero Preview Card + Bottom Action Bar (1:1 Screenshot structure!)
    auto* hero_card = new QFrame(hero_page);
    hero_card->setObjectName("HeroCard");
    auto* hc_lay = new QVBoxLayout(hero_card);
    hc_lay->setContentsMargins(0, 0, 0, 0);
    hc_lay->setSpacing(0);

    auto* backdrop = new QFrame(hero_card);
    backdrop->setObjectName("HeroBackdrop");
    backdrop->setMinimumHeight(250);
    auto* bd_lay = new QVBoxLayout(backdrop);
    bd_lay->setAlignment(Qt::AlignCenter);
    bd_lay->setSpacing(12);

    auto* big_icon = new QLabel(QStringLiteral("📡"), backdrop);
    big_icon->setAlignment(Qt::AlignCenter);
    big_icon->setStyleSheet("font-size:44px; color:#FFFFFF; background:transparent;");
    bd_lay->addWidget(big_icon);

    hero_center_status_lbl_ = new QLabel(QStringLiteral("本机已准备就绪，等待连接"), backdrop);
    hero_center_status_lbl_->setAlignment(Qt::AlignCenter);
    hero_center_status_lbl_->setStyleSheet("color:#F1F5F9; font-size:15px; font-weight:600; background:transparent;");
    bd_lay->addWidget(hero_center_status_lbl_);

    hero_primary_btn_ = new QPushButton(QStringLiteral("进入桌面"), backdrop);
    hero_primary_btn_->setProperty("class", "PrimaryBtn");
    hero_primary_btn_->setFixedWidth(168);
    connect(hero_primary_btn_, &QPushButton::clicked, this, [this]() {
        if (selected_device_id_ == kSelfDeviceKey) {
            onSwitchPage(1);
            return;
        }
        if (video_window_ && video_window_->TargetId() == selected_device_id_) {
            video_window_->showNormal();
            video_window_->raise();
            video_window_->activateWindow();
            return;
        }
        for (const auto& d : saved_devices_) {
            if (d.device_id == selected_device_id_) {
                onQuickConnectDevice(d.device_id, d.password, d.alias, false);
                return;
            }
        }
    });
    bd_lay->addWidget(hero_primary_btn_, 0, Qt::AlignCenter);
    hc_lay->addWidget(backdrop, 1);

    // Bottom White Toolbar inside Hero Card (观看模式 / 隐私屏 / 复制ID / 快捷连接)
    auto* bar = new QWidget(hero_card);
    bar->setFixedHeight(50);
    bar->setStyleSheet("background:#FFFFFF; border-bottom-left-radius:11px; border-bottom-right-radius:11px;");
    auto* bar_lay = new QHBoxLayout(bar);
    bar_lay->setContentsMargins(16, 4, 16, 4);
    bar_lay->setSpacing(6);

    hero_viewonly_btn_ = new QPushButton(QStringLiteral("👁  观看模式"), bar);
    hero_viewonly_btn_->setProperty("class", "HeroActionBtn");
    connect(hero_viewonly_btn_, &QPushButton::clicked, this, [this]() {
        for (const auto& d : saved_devices_) {
            if (d.device_id == selected_device_id_) {
                onQuickConnectDevice(d.device_id, d.password, d.alias, true);
                return;
            }
        }
        onSwitchPage(1);
    });
    bar_lay->addWidget(hero_viewonly_btn_, 1);

    hero_privacy_btn_ = new QPushButton(QStringLiteral("🛡  隐私屏"), bar);
    hero_privacy_btn_->setProperty("class", "HeroActionBtn");
    connect(hero_privacy_btn_, &QPushButton::clicked, this, [this]() {
        if (remote_host_.IsRunning()) {
            remote_host_.SetPrivacyScreen(!remote_host_.IsPrivacyScreenEnabled());
        } else {
            default_privacy_chk_->setChecked(!default_privacy_chk_->isChecked());
            SaveSettings();
        }
    });
    bar_lay->addWidget(hero_privacy_btn_, 1);

    hero_copy_btn_ = new QPushButton(QStringLiteral("📋  复制设备ID"), bar);
    hero_copy_btn_->setProperty("class", "HeroActionBtn");
    connect(hero_copy_btn_, &QPushButton::clicked, this, [this]() {
        QString id = (selected_device_id_ == kSelfDeviceKey) ? device_id_ : selected_device_id_;
        QApplication::clipboard()->setText(id);
        onAppendLog(QStringLiteral("[UI] 已复制设备 ID: %1").arg(id));
    });
    bar_lay->addWidget(hero_copy_btn_, 1);

    auto* go_settings_quick = new QPushButton(QStringLiteral("⚙  网络配置"), bar);
    go_settings_quick->setProperty("class", "HeroActionBtn");
    connect(go_settings_quick, &QPushButton::clicked, this, [this]() { onSwitchPage(3); });
    bar_lay->addWidget(go_settings_quick, 1);

    hc_lay->addWidget(bar);
    hp_lay->addWidget(hero_card);

    // Self-host credentials & toggles compact panel (shown when Local Machine is selected)
    self_cred_panel_ = new QFrame(hero_page);
    self_cred_panel_->setProperty("class", "SubCard");
    auto* scp = new QVBoxLayout(self_cred_panel_);
    scp->setContentsMargins(16, 12, 16, 12);
    scp->setSpacing(10);

    auto* cred_row = new QHBoxLayout();
    cred_row->setSpacing(14);
    auto* id_cap = new QLabel(QStringLiteral("本机 ID:"), self_cred_panel_);
    id_cap->setProperty("class", "Muted");
    cred_row->addWidget(id_cap);

    device_id_lbl_ = new QLabel(QStringLiteral("000 000 000"), self_cred_panel_);
    device_id_lbl_->setObjectName("DeviceIdLabel");
    cred_row->addWidget(device_id_lbl_);

    auto* pwd_cap = new QLabel(QStringLiteral("访问密码:"), self_cred_panel_);
    pwd_cap->setProperty("class", "Muted");
    cred_row->addSpacing(14);
    cred_row->addWidget(pwd_cap);

    password_edit_ = new QLineEdit(self_cred_panel_);
    password_edit_->setFixedWidth(120);
    cred_row->addWidget(password_edit_);

    auto* rand_pwd_btn = new QPushButton(QStringLiteral("刷新密码"), self_cred_panel_);
    rand_pwd_btn->setProperty("class", "SecondaryBtn");
    connect(rand_pwd_btn, &QPushButton::clicked, this, [this]() {
        password_edit_->setText(GeneratePassword());
        SaveSettings();
        signal_client_.UpdateEndpoint(lan_ips_, host_transport_.LocalPort(),
                                      QString::fromStdString(nat_info_.public_ip),
                                      nat_info_.public_port1,
                                      QString::fromStdString(nat_info_.nat_type),
                                      password_edit_->text());
    });
    cred_row->addWidget(rand_pwd_btn);
    cred_row->addStretch(1);
    scp->addLayout(cred_row);

    connect(password_edit_, &QLineEdit::editingFinished, this, [this]() {
        SaveSettings();
        signal_client_.UpdateEndpoint(lan_ips_, host_transport_.LocalPort(),
                                      QString::fromStdString(nat_info_.public_ip),
                                      nat_info_.public_port1,
                                      QString::fromStdString(nat_info_.nat_type),
                                      password_edit_->text());
    });

    auto* tog_row = new QHBoxLayout();
    tog_row->setSpacing(18);
    allow_control_chk_ = new QCheckBox(QStringLiteral("允许被远控"), self_cred_panel_);
    allow_control_chk_->setChecked(true);
    allow_input_chk_ = new QCheckBox(QStringLiteral("允许键鼠操作"), self_cred_panel_);
    allow_input_chk_->setChecked(true);
    connect(allow_input_chk_, &QCheckBox::toggled, this, [this](bool on) { remote_host_.SetAllowInput(on); });
    auto_clip_chk_ = new QCheckBox(QStringLiteral("自动双向剪贴板"), self_cred_panel_);
    auto_clip_chk_->setChecked(true);
    default_privacy_chk_ = new QCheckBox(QStringLiteral("被控默认隐私屏"), self_cred_panel_);
    default_privacy_chk_->setChecked(false);

    tog_row->addWidget(allow_control_chk_);
    tog_row->addWidget(allow_input_chk_);
    tog_row->addWidget(auto_clip_chk_);
    tog_row->addWidget(default_privacy_chk_);
    tog_row->addStretch(1);
    scp->addLayout(tog_row);

    hp_lay->addWidget(self_cred_panel_);
    hp_lay->addStretch(1);
    pages_->addWidget(hero_page);

    // ---------- Page 1: Remote Assist & Connection History ----------
    auto* assist_page = new QWidget(pages_);
    auto* assist_lay = new QVBoxLayout(assist_page);
    assist_lay->setContentsMargins(28, 24, 28, 22);
    assist_lay->setSpacing(16);

    auto* conn_card = new QFrame(assist_page);
    conn_card->setProperty("class", "Card");
    auto* cc_lay = new QVBoxLayout(conn_card);
    cc_lay->setContentsMargins(20, 18, 20, 18);
    cc_lay->setSpacing(12);

    auto* cc_title = new QLabel(QStringLiteral("开始远程协助"), conn_card);
    cc_title->setProperty("class", "CardTitle");
    cc_lay->addWidget(cc_title);

    auto* inp_row = new QHBoxLayout();
    inp_row->setSpacing(10);
    target_id_edit_ = new QLineEdit(conn_card);
    target_id_edit_->setPlaceholderText(QStringLiteral("输入对方 9 位设备 ID"));
    inp_row->addWidget(target_id_edit_, 2);

    target_pwd_edit_ = new QLineEdit(conn_card);
    target_pwd_edit_->setPlaceholderText(QStringLiteral("输入对方访问密码"));
    target_pwd_edit_->setEchoMode(QLineEdit::Password);
    inp_row->addWidget(target_pwd_edit_, 1);

    auto* conn_btn = new QPushButton(QStringLiteral("立即连接"), conn_card);
    conn_btn->setProperty("class", "PrimaryBtn");
    connect(conn_btn, &QPushButton::clicked, this, &MainWindow::onConnectClicked);
    inp_row->addWidget(conn_btn);
    cc_lay->addLayout(inp_row);

    auto* opt_row = new QHBoxLayout();
    opt_row->setSpacing(12);
    init_quality_combo_ = new QComboBox(conn_card);
    init_quality_combo_->addItem(QStringLiteral("流畅 4Mbps"), 4000);
    init_quality_combo_->addItem(QStringLiteral("高清 8Mbps"), 8000);
    init_quality_combo_->addItem(QStringLiteral("超清 16Mbps"), 16000);
    init_quality_combo_->addItem(QStringLiteral("蓝光 30Mbps"), 30000);
    init_quality_combo_->setCurrentIndex(1);
    opt_row->addWidget(init_quality_combo_);

    init_fps_combo_ = new QComboBox(conn_card);
    init_fps_combo_->addItem(QStringLiteral("30 FPS"), 30);
    init_fps_combo_->addItem(QStringLiteral("60 FPS"), 60);
    init_fps_combo_->addItem(QStringLiteral("90 FPS"), 90);
    init_fps_combo_->setCurrentIndex(1);
    opt_row->addWidget(init_fps_combo_);

    fav_after_connect_chk_ = new QCheckBox(QStringLiteral("连接时顺便收藏"), conn_card);
    opt_row->addWidget(fav_after_connect_chk_);
    opt_row->addStretch(1);
    cc_lay->addLayout(opt_row);
    assist_lay->addWidget(conn_card);

    auto* hist_card = new QFrame(assist_page);
    hist_card->setProperty("class", "Card");
    auto* hist_lay = new QVBoxLayout(hist_card);
    hist_lay->setContentsMargins(20, 16, 20, 16);
    hist_lay->setSpacing(10);

    auto* hist_hdr = new QHBoxLayout();
    auto* hist_title = new QLabel(QStringLiteral("最近连接历史"), hist_card);
    hist_title->setProperty("class", "CardTitle");
    hist_hdr->addWidget(hist_title);
    hist_hdr->addStretch(1);
    auto* hist_hint = new QLabel(QStringLiteral("点击 ★ 加入收藏设备"), hist_card);
    hist_hint->setProperty("class", "Muted");
    hist_hdr->addWidget(hist_hint);
    hist_lay->addLayout(hist_hdr);

    auto* hist_scroll = new QScrollArea(hist_card);
    hist_scroll->setWidgetResizable(true);
    auto* hist_holder = new QWidget(hist_scroll);
    hist_holder->setStyleSheet("background:transparent;");
    history_cards_layout_ = new QVBoxLayout(hist_holder);
    history_cards_layout_->setContentsMargins(0, 0, 4, 0);
    history_cards_layout_->setSpacing(8);
    hist_scroll->setWidget(hist_holder);
    hist_lay->addWidget(hist_scroll, 1);

    assist_lay->addWidget(hist_card, 1);
    pages_->addWidget(assist_page);

    // ---------- Page 2: Favorite Devices ----------
    auto* fav_page = new QWidget(pages_);
    auto* fav_lay = new QVBoxLayout(fav_page);
    fav_lay->setContentsMargins(28, 24, 28, 22);
    fav_lay->setSpacing(14);

    auto* fav_card = new QFrame(fav_page);
    fav_card->setProperty("class", "Card");
    auto* fc_lay = new QVBoxLayout(fav_card);
    fc_lay->setContentsMargins(20, 18, 20, 18);
    fc_lay->setSpacing(12);

    auto* fav_hdr = new QHBoxLayout();
    auto* fav_title = new QLabel(QStringLiteral("★ 收藏设备"), fav_card);
    fav_title->setProperty("class", "CardTitle");
    fav_hdr->addWidget(fav_title);
    fav_hdr->addStretch(1);
    fc_lay->addLayout(fav_hdr);

    auto* fav_scroll = new QScrollArea(fav_card);
    fav_scroll->setWidgetResizable(true);
    auto* fav_holder = new QWidget(fav_scroll);
    fav_holder->setStyleSheet("background:transparent;");
    fav_cards_layout_ = new QVBoxLayout(fav_holder);
    fav_cards_layout_->setContentsMargins(0, 0, 4, 0);
    fav_cards_layout_->setSpacing(8);
    fav_scroll->setWidget(fav_holder);
    fc_lay->addWidget(fav_scroll, 1);

    fav_lay->addWidget(fav_card, 1);
    pages_->addWidget(fav_page);

    // ---------- Page 3: Settings ----------
    auto* set_page = new QWidget(pages_);
    auto* set_lay = new QVBoxLayout(set_page);
    set_lay->setContentsMargins(28, 24, 28, 22);
    set_lay->setSpacing(16);

    auto* set_card = new QFrame(set_page);
    set_card->setProperty("class", "Card");
    auto* sc_lay = new QVBoxLayout(set_card);
    sc_lay->setContentsMargins(22, 20, 22, 20);
    sc_lay->setSpacing(14);

    auto* st_title = new QLabel(QStringLiteral("服务器与网络设置"), set_card);
    st_title->setProperty("class", "CardTitle");
    sc_lay->addWidget(st_title);

    auto* form = new QFormLayout();
    form->setSpacing(12);

    server_host_edit_ = new QLineEdit(set_card);
    form->addRow(QStringLiteral("服务器 IP / 域名:"), server_host_edit_);

    signal_port_spin_ = new QSpinBox(set_card);
    signal_port_spin_->setRange(1, 65535);
    signal_port_spin_->setValue(kDefaultSignalPort);
    form->addRow(QStringLiteral("信令 TCP 端口:"), signal_port_spin_);

    stun1_port_spin_ = new QSpinBox(set_card);
    stun1_port_spin_->setRange(1, 65535);
    stun1_port_spin_->setValue(kDefaultStunPort1);
    form->addRow(QStringLiteral("STUN UDP 主端口:"), stun1_port_spin_);

    stun2_port_spin_ = new QSpinBox(set_card);
    stun2_port_spin_->setRange(1, 65535);
    stun2_port_spin_->setValue(kDefaultStunPort2);
    form->addRow(QStringLiteral("STUN UDP 副端口 (对称NAT检测):"), stun2_port_spin_);

    relay_port_spin_ = new QSpinBox(set_card);
    relay_port_spin_->setRange(1, 65535);
    relay_port_spin_->setValue(kDefaultRelayPort);
    form->addRow(QStringLiteral("Relay 中继 UDP 端口:"), relay_port_spin_);

    max_res_combo_ = new QComboBox(set_card);
    max_res_combo_->addItem(QStringLiteral("1920 x 1080 (推荐低延迟)"), 1080);
    max_res_combo_->addItem(QStringLiteral("2560 x 1440 (2K)"), 1440);
    max_res_combo_->addItem(QStringLiteral("原始桌面分辨率"), 0);
    form->addRow(QStringLiteral("被控端最大编码分辨率:"), max_res_combo_);

    fec_chk_ = new QCheckBox(QStringLiteral("启用视频块级 FEC 前向纠错"), set_card);
    fec_chk_->setChecked(true);
    form->addRow(QStringLiteral("弱网抗丢包:"), fec_chk_);

    sc_lay->addLayout(form);

    auto* apply_row = new QHBoxLayout();
    auto* apply_btn = new QPushButton(QStringLiteral("保存并重新探测 NAT / 重连"), set_card);
    apply_btn->setProperty("class", "PrimaryBtn");
    connect(apply_btn, &QPushButton::clicked, this, [this]() {
        SaveSettings();
        onProbeAndRegister();
    });
    apply_row->addWidget(apply_btn);
    apply_row->addStretch(1);
    sc_lay->addLayout(apply_row);

    endpoint_detail_lbl_ = new QLabel(QStringLiteral("等待 STUN 探测..."), set_card);
    endpoint_detail_lbl_->setWordWrap(true);
    endpoint_detail_lbl_->setStyleSheet("background-color:#F8FAFD; border:1px solid #E2E8F0; border-radius:8px; padding:12px; color:#475569; font-family:Consolas,'SF Mono',monospace;");
    sc_lay->addWidget(endpoint_detail_lbl_);

    set_lay->addWidget(set_card);
    set_lay->addStretch(1);
    pages_->addWidget(set_page);

    // ---------- Page 4: Logs ----------
    auto* log_page = new QWidget(pages_);
    auto* log_lay = new QVBoxLayout(log_page);
    log_lay->setContentsMargins(28, 24, 28, 22);
    log_lay->setSpacing(10);

    auto* log_hdr = new QHBoxLayout();
    auto* log_title = new QLabel(QStringLiteral("实时链路与打洞日志"), log_page);
    log_title->setProperty("class", "CardTitle");
    log_hdr->addWidget(log_title);
    log_hdr->addStretch(1);
    auto* clear_btn = new QPushButton(QStringLiteral("清空"), log_page);
    clear_btn->setProperty("class", "SecondaryBtn");
    log_hdr->addWidget(clear_btn);
    log_lay->addLayout(log_hdr);

    log_edit_ = new QPlainTextEdit(log_page);
    log_edit_->setReadOnly(true);
    connect(clear_btn, &QPushButton::clicked, log_edit_, &QPlainTextEdit::clear);
    log_lay->addWidget(log_edit_, 1);
    pages_->addWidget(log_page);

    setCentralWidget(central);
}

void MainWindow::onSwitchPage(int index) {
    pages_->setCurrentIndex(index);
    auto set_active = [](QPushButton* b, bool on) {
        if (!b) return;
        b->setProperty("active", on);
        b->style()->unpolish(b);
        b->style()->polish(b);
    };
    set_active(nav_all_devices_btn_, false);
    set_active(nav_assist_btn_, index == 1);
    set_active(nav_favorites_btn_, index == 2);
    set_active(nav_settings_btn_, index == 3);
    set_active(nav_logs_btn_, index == 4);

    // Refresh sidebar device highlights
    if (sidebar_devices_layout_) {
        for (int i = 0; i < sidebar_devices_layout_->count(); ++i) {
            if (auto* b = qobject_cast<QPushButton*>(sidebar_devices_layout_->itemAt(i)->widget())) {
                bool on = (index == 0 && b->property("dev_id").toString() == selected_device_id_);
                set_active(b, on);
            }
        }
    }
}

void MainWindow::onSelectSidebarDevice(const QString& dev_id) {
    selected_device_id_ = dev_id;
    RefreshSelectedDeviceHero();
    onSwitchPage(0);
}

void MainWindow::RefreshSelectedDeviceHero() {
    bool is_self = (selected_device_id_ == kSelfDeviceKey);
    self_cred_panel_->setVisible(is_self);
    hero_star_btn_->setVisible(!is_self);
    hero_rename_btn_->setVisible(!is_self);

    if (is_self) {
        QString host_name = QSysInfo::machineHostName();
        hero_device_name_->setText(QStringLiteral("%1 (本机)").arg(host_name));
        hero_status_pill_->setText(signal_client_.IsConnected() ? QStringLiteral("● 在线") : QStringLiteral("○ 离线"));

        if (remote_host_.IsRunning()) {
            auto st = remote_host_.GetStats();
            hero_banner_lbl_->setText(QStringLiteral("📺  被控中   设备 %1 正在控制此电脑 (%2×%3 · %4 FPS)")
                .arg(active_host_peer_id_).arg(st.width).arg(st.height).arg(st.encode_fps, 0, 'f', 0));
            hero_banner_disc_btn_->setVisible(true);
            hero_center_status_lbl_->setText(QStringLiteral("正在被远程控制（隐私屏: %1）")
                .arg(st.privacy_enabled ? QStringLiteral("已开启") : QStringLiteral("未开启")));
            hero_primary_btn_->setText(QStringLiteral("断开被控"));
        } else {
            hero_banner_lbl_->setText(QStringLiteral("📡  待命中   允许远程控制已开启 · 可分享本机 ID 与密码给主控端"));
            hero_banner_disc_btn_->setVisible(false);
            hero_center_status_lbl_->setText(QStringLiteral("本机已准备就绪，也可点击下方发起远控"));
            hero_primary_btn_->setText(QStringLiteral("控制其他设备"));
        }
        return;
    }

    SavedDevice cur{};
    for (const auto& d : saved_devices_) {
        if (d.device_id == selected_device_id_) { cur = d; break; }
    }
    QString title = cur.alias.isEmpty() ? QStringLiteral("设备 %1").arg(cur.device_id) : cur.alias;
    hero_device_name_->setText(title);
    hero_status_pill_->setText(QStringLiteral("● 在线"));
    hero_star_btn_->setText(cur.favorite ? QStringLiteral("★") : QStringLiteral("☆"));
    hero_star_btn_->setProperty("starred", cur.favorite);
    hero_star_btn_->style()->unpolish(hero_star_btn_);
    hero_star_btn_->style()->polish(hero_star_btn_);

    bool viewing_this = (video_window_ && video_window_->TargetId() == cur.device_id);
    if (viewing_this) {
        hero_banner_lbl_->setText(QStringLiteral("📺  控制中   本机正在控制此电脑 (设备 %1)").arg(cur.device_id));
        hero_banner_disc_btn_->setVisible(true);
        hero_center_status_lbl_->setText(QStringLiteral("已建立远程连接"));
        hero_primary_btn_->setText(QStringLiteral("显示远控窗口"));
    } else {
        hero_banner_lbl_->setText(QStringLiteral("🖥  设备 ID: %1   ·   最近连接: %2")
            .arg(cur.device_id, cur.last_connected.isEmpty() ? QStringLiteral("从未") : cur.last_connected));
        hero_banner_disc_btn_->setVisible(false);
        hero_center_status_lbl_->setText(QStringLiteral("点击下方按钮一键建立超低延迟 P2P 远程连接"));
        hero_primary_btn_->setText(QStringLiteral("进入桌面"));
    }
}

void MainWindow::LoadSettings() {
    QSettings s("OpenRemote", QString("Client_%1").arg(profile_name_));
    device_id_ = s.value("device_id").toString();
    if (device_id_.isEmpty()) {
        device_id_ = GenerateDeviceId();
        s.setValue("device_id", device_id_);
    }
    QString formatted = device_id_;
    if (formatted.size() == 9) {
        formatted = formatted.mid(0, 3) + " " + formatted.mid(3, 3) + " " + formatted.mid(6, 3);
    }
    device_id_lbl_->setText(formatted);

    QString pwd = s.value("password").toString();
    if (pwd.isEmpty()) pwd = GeneratePassword();
    password_edit_->setText(pwd);

    server_host_edit_->setText(s.value("server_host", "39.106.176.56").toString());
    signal_port_spin_->setValue(s.value("signal_port", kDefaultSignalPort).toInt());
    stun1_port_spin_->setValue(s.value("stun1_port", kDefaultStunPort1).toInt());
    stun2_port_spin_->setValue(s.value("stun2_port", kDefaultStunPort2).toInt());
    relay_port_spin_->setValue(s.value("relay_port", kDefaultRelayPort).toInt());
    fec_chk_->setChecked(s.value("fec_enabled", true).toBool());
    auto_clip_chk_->setChecked(s.value("auto_clipboard", true).toBool());
    default_privacy_chk_->setChecked(s.value("default_privacy", false).toBool());

    saved_devices_.clear();
    QByteArray json_bytes = s.value("saved_devices_json").toByteArray();
    if (!json_bytes.isEmpty()) {
        QJsonDocument doc = QJsonDocument::fromJson(json_bytes);
        if (doc.isArray()) {
            for (const auto& v : doc.array()) {
                QJsonObject o = v.toObject();
                SavedDevice d;
                d.device_id = o.value("id").toString();
                d.alias = o.value("alias").toString();
                d.password = o.value("pwd").toString();
                d.favorite = o.value("fav").toBool();
                d.last_connected = o.value("last").toString();
                d.connect_count = o.value("cnt").toInt(1);
                if (!d.device_id.isEmpty()) saved_devices_.push_back(d);
            }
        }
    }
}

void MainWindow::SaveSettings() {
    QSettings s("OpenRemote", QString("Client_%1").arg(profile_name_));
    s.setValue("device_id", device_id_);
    s.setValue("password", password_edit_->text());
    s.setValue("server_host", server_host_edit_->text().trimmed());
    s.setValue("signal_port", signal_port_spin_->value());
    s.setValue("stun1_port", stun1_port_spin_->value());
    s.setValue("stun2_port", stun2_port_spin_->value());
    s.setValue("relay_port", relay_port_spin_->value());
    s.setValue("fec_enabled", fec_chk_->isChecked());
    s.setValue("auto_clipboard", auto_clip_chk_->isChecked());
    s.setValue("default_privacy", default_privacy_chk_->isChecked());
    SaveDevicesStore();
}

void MainWindow::SaveDevicesStore() {
    QJsonArray arr;
    for (const auto& d : saved_devices_) {
        QJsonObject o;
        o["id"] = d.device_id;
        o["alias"] = d.alias;
        o["pwd"] = d.password;
        o["fav"] = d.favorite;
        o["last"] = d.last_connected;
        o["cnt"] = d.connect_count;
        arr.append(o);
    }
    QSettings s("OpenRemote", QString("Client_%1").arg(profile_name_));
    s.setValue("saved_devices_json", QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

QString MainWindow::LookupAlias(const QString& dev_id) const {
    for (const auto& d : saved_devices_) {
        if (d.device_id == dev_id) return d.alias;
    }
    return {};
}

void MainWindow::UpsertDeviceRecord(const QString& dev_id, const QString& pwd, const QString& alias, bool mark_favorite_if_new) {
    QString now_str = QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm");
    for (int i = 0; i < saved_devices_.size(); ++i) {
        if (saved_devices_[i].device_id == dev_id) {
            SavedDevice d = saved_devices_[i];
            if (!pwd.isEmpty()) d.password = pwd;
            if (!alias.isEmpty()) d.alias = alias;
            if (mark_favorite_if_new) d.favorite = true;
            d.last_connected = now_str;
            d.connect_count++;
            saved_devices_.removeAt(i);
            saved_devices_.prepend(d);
            SaveDevicesStore();
            RebuildDeviceViews();
            return;
        }
    }
    SavedDevice d;
    d.device_id = dev_id;
    d.alias = alias;
    d.password = pwd;
    d.favorite = mark_favorite_if_new;
    d.last_connected = now_str;
    d.connect_count = 1;
    saved_devices_.prepend(d);
    while (saved_devices_.size() > 30) saved_devices_.removeLast();
    SaveDevicesStore();
    RebuildDeviceViews();
}

void MainWindow::ToggleFavoriteDevice(const QString& dev_id) {
    for (auto& d : saved_devices_) {
        if (d.device_id == dev_id) {
            d.favorite = !d.favorite;
            break;
        }
    }
    SaveDevicesStore();
    RebuildDeviceViews();
}

void MainWindow::RenameDevice(const QString& dev_id) {
    QString cur = LookupAlias(dev_id);
    bool ok = false;
    QString name = QInputDialog::getText(this, QStringLiteral("设置设备备注"),
                                         QStringLiteral("为设备 %1 设置备注名:").arg(dev_id),
                                         QLineEdit::Normal, cur, &ok);
    if (!ok) return;
    for (auto& d : saved_devices_) {
        if (d.device_id == dev_id) {
            d.alias = name.trimmed();
            break;
        }
    }
    SaveDevicesStore();
    RebuildDeviceViews();
}

void MainWindow::DeleteDevice(const QString& dev_id) {
    for (int i = 0; i < saved_devices_.size(); ++i) {
        if (saved_devices_[i].device_id == dev_id) {
            saved_devices_.removeAt(i);
            break;
        }
    }
    if (selected_device_id_ == dev_id) selected_device_id_ = kSelfDeviceKey;
    SaveDevicesStore();
    RebuildDeviceViews();
    RefreshSelectedDeviceHero();
}

void MainWindow::RebuildDeviceViews() {
    auto clear_layout = [](QVBoxLayout* lay) {
        if (!lay) return;
        while (QLayoutItem* item = lay->takeAt(0)) {
            if (QWidget* w = item->widget()) w->deleteLater();
            delete item;
        }
    };
    clear_layout(sidebar_devices_layout_);
    clear_layout(fav_cards_layout_);
    clear_layout(history_cards_layout_);

    // 1. Rebuild Sidebar "我的设备" list (Self + Saved Devices)
    auto add_sidebar_item = [this](const QString& id, const QString& label, bool online_dot) {
        auto* btn = new QPushButton((online_dot ? QStringLiteral("●  ") : QStringLiteral("○  ")) + label,
                                    sidebar_devices_layout_->parentWidget());
        btn->setProperty("class", "NavBtn");
        btn->setProperty("dev_id", id);
        bool act = (pages_->currentIndex() == 0 && selected_device_id_ == id);
        btn->setProperty("active", act);
        connect(btn, &QPushButton::clicked, this, [this, id]() { onSelectSidebarDevice(id); });
        sidebar_devices_layout_->addWidget(btn);
    };

    add_sidebar_item(kSelfDeviceKey, QSysInfo::machineHostName() + QStringLiteral(" (本机)"), true);
    for (const auto& d : saved_devices_) {
        QString label = d.alias.isEmpty() ? d.device_id : d.alias;
        if (d.favorite) label = QStringLiteral("★ ") + label;
        add_sidebar_item(d.device_id, label, true);
    }
    sidebar_devices_layout_->addStretch(1);

    // 2. Rebuild History & Favorites Cards
    auto make_card = [this](const SavedDevice& d, QWidget* parent) -> QFrame* {
        auto* card = new QFrame(parent);
        card->setProperty("class", "SubCard");
        auto* row = new QHBoxLayout(card);
        row->setContentsMargins(14, 10, 14, 10);
        row->setSpacing(10);

        auto* icon = new QLabel(QStringLiteral("🖥"), card);
        icon->setStyleSheet("font-size:20px; background:transparent;");
        row->addWidget(icon);

        auto* info = new QVBoxLayout();
        info->setSpacing(2);
        QString title = d.alias.isEmpty()
            ? QStringLiteral("设备 %1").arg(d.device_id)
            : QStringLiteral("%1   (%2)").arg(d.alias, d.device_id);
        auto* t_lbl = new QLabel(title, card);
        t_lbl->setStyleSheet("color:#181D26; font-size:14px; font-weight:700; background:transparent;");
        info->addWidget(t_lbl);

        auto* sub_lbl = new QLabel(QStringLiteral("最近连接: %1   ·   已连 %2 次").arg(d.last_connected).arg(d.connect_count), card);
        sub_lbl->setProperty("class", "Muted");
        info->addWidget(sub_lbl);
        row->addLayout(info, 1);

        auto* star_btn = new QPushButton(d.favorite ? QStringLiteral("★") : QStringLiteral("☆"), card);
        star_btn->setProperty("class", "StarBtn");
        star_btn->setProperty("starred", d.favorite);
        connect(star_btn, &QPushButton::clicked, this, [this, id = d.device_id]() { ToggleFavoriteDevice(id); });
        row->addWidget(star_btn);

        auto* edit_btn = new QPushButton(QStringLiteral("备注"), card);
        edit_btn->setProperty("class", "SecondaryBtn");
        connect(edit_btn, &QPushButton::clicked, this, [this, id = d.device_id]() { RenameDevice(id); });
        row->addWidget(edit_btn);

        auto* del_btn = new QPushButton(QStringLiteral("删除"), card);
        del_btn->setProperty("class", "DangerBtn");
        connect(del_btn, &QPushButton::clicked, this, [this, id = d.device_id]() { DeleteDevice(id); });
        row->addWidget(del_btn);

        auto* go_btn = new QPushButton(QStringLiteral("进入桌面"), card);
        go_btn->setProperty("class", "PrimaryBtn");
        connect(go_btn, &QPushButton::clicked, this, [this, id = d.device_id, pwd = d.password, al = d.alias]() {
            onQuickConnectDevice(id, pwd, al, false);
        });
        row->addWidget(go_btn);

        return card;
    };

    int fav_count = 0;
    for (const auto& d : saved_devices_) {
        if (d.favorite) {
            fav_cards_layout_->addWidget(make_card(d, fav_cards_layout_->parentWidget()));
            fav_count++;
        }
        history_cards_layout_->addWidget(make_card(d, history_cards_layout_->parentWidget()));
    }

    if (fav_count == 0) {
        auto* empty = new QLabel(QStringLiteral("暂无收藏设备。在「开始协助」连接设备后点击 ★ 即可加入收藏。"));
        empty->setAlignment(Qt::AlignCenter);
        empty->setStyleSheet("padding:28px; color:#8C95A4; background:transparent;");
        fav_cards_layout_->addWidget(empty);
    }
    fav_cards_layout_->addStretch(1);

    if (saved_devices_.isEmpty()) {
        auto* empty = new QLabel(QStringLiteral("暂无连接历史，输入目标设备 ID 发起首次 P2P 连接吧。"));
        empty->setAlignment(Qt::AlignCenter);
        empty->setStyleSheet("padding:28px; color:#8C95A4; background:transparent;");
        history_cards_layout_->addWidget(empty);
    }
    history_cards_layout_->addStretch(1);
}

void MainWindow::onProbeAndRegister() {
    QString host = server_host_edit_->text().trimmed();
    uint16_t sig_port = static_cast<uint16_t>(signal_port_spin_->value());
    uint16_t stun1 = static_cast<uint16_t>(stun1_port_spin_->value());
    uint16_t stun2 = static_cast<uint16_t>(stun2_port_spin_->value());

    onAppendLog(QStringLiteral("[STUN] 正在向 %1:%2 / %3 探测公网映射与 NAT 类型...").arg(host).arg(stun1).arg(stun2));
    nat_info_ = host_transport_.ProbeNat(host.toStdString(), stun1, stun2, 900);

    QString nat_text = QString::fromStdString(nat_info_.nat_type);
    if (nat_info_.ok) {
        nat_badge_lbl_->setText(QStringLiteral("NAT: %1").arg(nat_text));
        nat_badge_lbl_->setStyleSheet(
            nat_info_.nat_type == "cone"
                ? "background-color:#DCFCE7; color:#15803D; border-radius:7px; padding:5px 9px; font-weight:700; font-size:11px;"
                : "background-color:#FEF3C7; color:#B45309; border-radius:7px; padding:5px 9px; font-weight:700; font-size:11px;");
        onAppendLog(QStringLiteral("[STUN] 成功! 公网映射=%1:%2 (端口2=%3) NAT=%4")
            .arg(QString::fromStdString(nat_info_.public_ip))
            .arg(nat_info_.public_port1).arg(nat_info_.public_port2).arg(nat_text));
    } else {
        nat_badge_lbl_->setText(QStringLiteral("NAT: 未响应"));
        onAppendLog(QStringLiteral("[STUN] 未收到回复（请检查服务端 UDP %1/%2）").arg(stun1).arg(stun2));
    }

    endpoint_detail_lbl_->setText(
        QStringLiteral("本机 Host UDP 端口: %1\n本机 Viewer UDP 端口: %2\n公网映射 (STUN): %3:%4 (Port2: %5)\nNAT 类型: %6\n局域网候选 IP: %7")
            .arg(host_transport_.LocalPort())
            .arg(viewer_transport_.LocalPort())
            .arg(QString::fromStdString(nat_info_.public_ip))
            .arg(nat_info_.public_port1)
            .arg(nat_info_.public_port2)
            .arg(nat_text)
            .arg(lan_ips_.join(", ")));

    signal_client_.ConnectToServer(
        host, sig_port, device_id_, password_edit_->text(),
        lan_ips_, host_transport_.LocalPort(),
        QString::fromStdString(nat_info_.public_ip), nat_info_.public_port1, nat_text);
}

void MainWindow::onSignalStateChanged(bool connected) {
    if (connected) {
        signal_status_lbl_->setText(QStringLiteral("● 信令在线"));
        signal_status_lbl_->setStyleSheet("color:#16A34A; font-weight:700; font-size:11px; padding:2px 6px 6px 6px; background:transparent;");
    } else {
        signal_status_lbl_->setText(QStringLiteral("○ 信令离线"));
        signal_status_lbl_->setStyleSheet("color:#E11D48; font-size:11px; padding:2px 6px 6px 6px; background:transparent;");
    }
    RefreshSelectedDeviceHero();
}

void MainWindow::onRegistered(bool ok, const QString& obs_ip, quint16 relay_port, const QString& error) {
    if (ok) {
        onAppendLog(QStringLiteral("[信令] 注册成功! 观测IP=%1, Relay端口=%2").arg(obs_ip).arg(relay_port));
    } else {
        onAppendLog(QStringLiteral("[信令] 注册失败: %1").arg(error));
    }
}

void MainWindow::onQuickConnectDevice(const QString& dev_id, const QString& pwd, const QString& alias, bool view_only) {
    target_id_edit_->setText(dev_id);
    target_pwd_edit_->setText(pwd);
    pending_viewer_alias_ = alias;
    pending_viewer_view_only_ = view_only;
    onConnectClicked();
}

void MainWindow::onConnectClicked() {
    QString tid = target_id_edit_->text().remove(' ').trimmed();
    QString tpwd = target_pwd_edit_->text().trimmed();
    if (tid.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("提示"), QStringLiteral("请输入目标设备 ID"));
        return;
    }
    if (!signal_client_.IsConnected()) {
        QMessageBox::warning(this, QStringLiteral("提示"), QStringLiteral("信令服务器未连接，请先检查「设置」"));
        return;
    }

    QString host = server_host_edit_->text().trimmed();
    auto vnat = viewer_transport_.ProbeNat(host.toStdString(),
                                           static_cast<uint16_t>(stun1_port_spin_->value()),
                                           static_cast<uint16_t>(stun2_port_spin_->value()), 700);
    pending_viewer_session_id_ = QUuid::createUuid().toString(QUuid::WithoutBraces).left(12);
    pending_viewer_fps_ = init_fps_combo_->currentData().toInt();
    pending_viewer_bitrate_ = init_quality_combo_->currentData().toInt();
    if (pending_viewer_alias_.isEmpty()) {
        pending_viewer_alias_ = LookupAlias(tid);
    }

    UpsertDeviceRecord(tid, tpwd, pending_viewer_alias_, fav_after_connect_chk_->isChecked());
    onAppendLog(QStringLiteral("[主控] 发起连接 target=%1 session=%2 viewer_pub=%3:%4 (%5)")
        .arg(tid, pending_viewer_session_id_, QString::fromStdString(vnat.public_ip))
        .arg(vnat.public_port1).arg(QString::fromStdString(vnat.nat_type)));

    signal_client_.RequestConnect(
        pending_viewer_session_id_, tid, tpwd,
        lan_ips_, viewer_transport_.LocalPort(),
        QString::fromStdString(vnat.public_ip), vnat.public_port1,
        QString::fromStdString(vnat.nat_type), pending_viewer_fps_, pending_viewer_bitrate_);
}

void MainWindow::onConnectAck(const ConnectAckInfo& info) {
    if (!info.ok) {
        pending_viewer_alias_.clear();
        pending_viewer_view_only_ = false;
        onAppendLog(QStringLiteral("[主控] 连接被拒绝: %1").arg(info.error));
        QMessageBox::warning(this, QStringLiteral("连接失败"), info.error);
        return;
    }

    onAppendLog(QStringLiteral("[主控] 撮合成功! peer=%1 pub=%2:%3 nat=%4 relay_token=%5")
        .arg(info.peer_id, QString::fromStdString(info.candidates.pub_ip))
        .arg(info.candidates.pub_port)
        .arg(QString::fromStdString(info.candidates.nat_type))
        .arg(info.candidates.relay_token));

    if (video_window_) {
        video_window_->close();
        video_window_ = nullptr;
    }

    QString alias = pending_viewer_alias_.isEmpty() ? LookupAlias(info.peer_id) : pending_viewer_alias_;
    bool view_only = pending_viewer_view_only_;
    pending_viewer_alias_.clear();
    pending_viewer_view_only_ = false;

    video_window_ = new VideoWindow(
        info.session_id, info.peer_id, alias,
        QString::fromStdString(nat_info_.public_ip),
        &viewer_transport_, info.candidates,
        pending_viewer_bitrate_, pending_viewer_fps_,
        auto_clip_chk_->isChecked(), view_only);
    video_window_->setAttribute(Qt::WA_DeleteOnClose);
    connect(video_window_, &VideoWindow::sessionClosed, this, [this](const QString& sid, const QString& tid) {
        signal_client_.SendDisconnect(sid, tid);
        video_window_ = nullptr;
        RefreshSelectedDeviceHero();
        onAppendLog(QStringLiteral("[主控] 会话已关闭: %1").arg(sid));
    });
    video_window_->show();
    selected_device_id_ = info.peer_id;
    RefreshSelectedDeviceHero();
    onSwitchPage(0);
}

void MainWindow::onLocalClipboardChanged() {
    if (!remote_host_.IsRunning() || !auto_clip_chk_->isChecked()) return;
    if (ignore_next_host_clip_) {
        ignore_next_host_clip_ = false;
        return;
    }
    QString txt = QApplication::clipboard()->text();
    if (txt.isEmpty() || txt == last_host_clip_) return;
    last_host_clip_ = txt;
    remote_host_.SendClipboard(txt.toUtf8().toStdString());
}

void MainWindow::onIncomingCall(const IncomingCallInfo& info) {
    if (!allow_control_chk_->isChecked()) {
        onAppendLog(QStringLiteral("[被控] 已拒绝来自 %1 的远控请求").arg(info.peer_id));
        return;
    }

    onAppendLog(QStringLiteral("[被控] 收到远控呼叫 from=%1 pub=%2:%3 nat=%4 relay_token=%5")
        .arg(info.peer_id, QString::fromStdString(info.candidates.pub_ip))
        .arg(info.candidates.pub_port)
        .arg(QString::fromStdString(info.candidates.nat_type))
        .arg(info.candidates.relay_token));

    HostSessionConfig cfg;
    cfg.target_fps = static_cast<uint32_t>(info.fps);
    cfg.target_bitrate_kbps = static_cast<uint32_t>(info.bitrate_kbps);
    cfg.fec_enabled = fec_chk_->isChecked();
    cfg.allow_input = allow_input_chk_->isChecked();
    cfg.initial_privacy_screen = default_privacy_chk_->isChecked();
    int max_h = max_res_combo_->currentData().toInt();
    if (max_h == 1080) { cfg.max_width = 1920; cfg.max_height = 1080; }
    else if (max_h == 1440) { cfg.max_width = 2560; cfg.max_height = 1440; }
    else { cfg.max_width = 0; cfg.max_height = 0; }

    active_host_session_id_ = info.session_id;
    active_host_peer_id_ = info.peer_id;

    bool ok = remote_host_.Start(&host_transport_, info.candidates, cfg,
        [this](const std::string& utf8_text) {
            QString qtext = QString::fromUtf8(utf8_text.data(), static_cast<qsizetype>(utf8_text.size()));
            QMetaObject::invokeMethod(this, [this, qtext]() {
                if (!auto_clip_chk_->isChecked() || qtext.isEmpty() || qtext == last_host_clip_) return;
                last_host_clip_ = qtext;
                ignore_next_host_clip_ = true;
                QApplication::clipboard()->setText(qtext);
            }, Qt::QueuedConnection);
        });

    if (ok) {
        selected_device_id_ = kSelfDeviceKey;
        RefreshSelectedDeviceHero();
        onAppendLog(QStringLiteral("[被控] 推流引擎已启动（硬件光标同步 + 多屏 + 隐私屏 + 自动剪贴板）"));
    } else {
        onAppendLog(QStringLiteral("[被控] 推流引擎启动失败！"));
    }
}

void MainWindow::onPeerDisconnected(const QString& session_id) {
    if (session_id == active_host_session_id_ && remote_host_.IsRunning()) {
        remote_host_.Stop();
        active_host_session_id_.clear();
        active_host_peer_id_.clear();
        RefreshSelectedDeviceHero();
        onAppendLog(QStringLiteral("[被控] 主控端已断开 session=%1").arg(session_id));
    }
    if (video_window_ && video_window_->SessionId() == session_id) {
        video_window_->close();
    }
}

void MainWindow::onKickHostSession() {
    if (remote_host_.IsRunning()) {
        signal_client_.SendDisconnect(active_host_session_id_, active_host_peer_id_);
        remote_host_.Stop();
        active_host_session_id_.clear();
        active_host_peer_id_.clear();
        RefreshSelectedDeviceHero();
        onAppendLog(QStringLiteral("[被控] 已主动断开当前远程控制会话"));
    }
}

void MainWindow::onHostStatsTick() {
    if (remote_host_.IsRunning() && selected_device_id_ == kSelfDeviceKey) {
        RefreshSelectedDeviceHero();
    }
}

void MainWindow::onAppendLog(const QString& msg) {
    QString ts = QDateTime::currentDateTime().toString("HH:mm:ss.zzz");
    log_edit_->appendPlainText(QStringLiteral("[%1] %2").arg(ts, msg));
}

} // namespace uuremote
