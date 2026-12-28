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
#include <QUuid>
#include <QVBoxLayout>

namespace uuremote {

MainWindow::MainWindow(const QString& profile_name, QWidget* parent)
    : QMainWindow(parent), profile_name_(profile_name)
{
    setWindowTitle(profile_name_ == "default"
        ? QStringLiteral("UU Remote 远程控制")
        : QStringLiteral("UU Remote 远程控制 [%1]").arg(profile_name_));
    resize(1040, 690);
    setMinimumSize(900, 600);

    host_transport_.BindLocal(0);
    viewer_transport_.BindLocal(0);

    for (const auto& ip : UdpP2PTransport::EnumerateLanIPv4s()) {
        lan_ips_.append(QString::fromStdString(ip));
    }

    BuildUi();
    LoadSettings();
    RebuildDeviceViews();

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

    // ================= Left Sidebar (UU Remote Style) =================
    auto* sidebar = new QWidget(central);
    sidebar->setObjectName("Sidebar");
    sidebar->setFixedWidth(216);
    auto* sb_lay = new QVBoxLayout(sidebar);
    sb_lay->setContentsMargins(16, 22, 16, 18);
    sb_lay->setSpacing(6);

    auto* brand = new QLabel(QStringLiteral("UU Remote"), sidebar);
    brand->setObjectName("BrandTitle");
    sb_lay->addWidget(brand);

    auto* sub = new QLabel(QStringLiteral("超低延迟 P2P 远程桌面"), sidebar);
    sub->setObjectName("BrandSub");
    sb_lay->addWidget(sub);
    sb_lay->addSpacing(18);

    nav_devices_btn_ = new QPushButton(QStringLiteral("  💻  我的设备 & 收藏"), sidebar);
    nav_devices_btn_->setProperty("class", "NavBtn");
    nav_devices_btn_->setProperty("active", true);
    connect(nav_devices_btn_, &QPushButton::clicked, this, [this]() { onSwitchPage(0); });
    sb_lay->addWidget(nav_devices_btn_);

    nav_assist_btn_ = new QPushButton(QStringLiteral("  🔗  远程连接 & 历史"), sidebar);
    nav_assist_btn_->setProperty("class", "NavBtn");
    connect(nav_assist_btn_, &QPushButton::clicked, this, [this]() { onSwitchPage(1); });
    sb_lay->addWidget(nav_assist_btn_);

    nav_settings_btn_ = new QPushButton(QStringLiteral("  ⚙  服务器与网络"), sidebar);
    nav_settings_btn_->setProperty("class", "NavBtn");
    connect(nav_settings_btn_, &QPushButton::clicked, this, [this]() { onSwitchPage(2); });
    sb_lay->addWidget(nav_settings_btn_);

    nav_logs_btn_ = new QPushButton(QStringLiteral("  📄  链路日志"), sidebar);
    nav_logs_btn_->setProperty("class", "NavBtn");
    connect(nav_logs_btn_, &QPushButton::clicked, this, [this]() { onSwitchPage(3); });
    sb_lay->addWidget(nav_logs_btn_);

    sb_lay->addStretch(1);

    nat_badge_lbl_ = new QLabel(QStringLiteral("NAT: 探测中..."), sidebar);
    nat_badge_lbl_->setStyleSheet("background-color:#182233; color:#9FB0C7; border-radius:8px; padding:6px 10px; font-size:12px;");
    sb_lay->addWidget(nat_badge_lbl_);

    signal_status_lbl_ = new QLabel(QStringLiteral("○ 信令未连接"), sidebar);
    signal_status_lbl_->setStyleSheet("color:#8496B0; font-size:12px; padding:4px 6px;");
    sb_lay->addWidget(signal_status_lbl_);

    root->addWidget(sidebar);

    // ================= Stacked Main Pages =================
    pages_ = new QStackedWidget(central);
    root->addWidget(pages_, 1);

    // ---------- Page 0: My Devices (Local Host + Favorite Devices) ----------
    auto* dev_page = new QWidget(pages_);
    auto* dev_lay = new QVBoxLayout(dev_page);
    dev_lay->setContentsMargins(24, 22, 24, 22);
    dev_lay->setSpacing(16);

    // Local Device Card
    auto* host_card = new QFrame(dev_page);
    host_card->setProperty("class", "Card");
    auto* hc_lay = new QVBoxLayout(host_card);
    hc_lay->setContentsMargins(20, 18, 20, 18);
    hc_lay->setSpacing(12);

    auto* hc_top = new QHBoxLayout();
    auto* hc_title = new QLabel(QStringLiteral("本机设备（可被远程控制）"), host_card);
    hc_title->setProperty("class", "CardTitle");
    hc_top->addWidget(hc_title);
    hc_top->addStretch(1);

    auto* go_connect_btn = new QPushButton(QStringLiteral("+ 连接新设备"), host_card);
    go_connect_btn->setProperty("class", "PrimaryBtn");
    connect(go_connect_btn, &QPushButton::clicked, this, [this]() { onSwitchPage(1); });
    hc_top->addWidget(go_connect_btn);
    hc_lay->addLayout(hc_top);

    auto* cred_row = new QHBoxLayout();
    cred_row->setSpacing(20);

    // Left col: ID
    auto* id_col = new QVBoxLayout();
    auto* id_cap = new QLabel(QStringLiteral("本机 9 位设备 ID"), host_card);
    id_cap->setProperty("class", "Muted");
    id_col->addWidget(id_cap);

    auto* id_box = new QHBoxLayout();
    device_id_lbl_ = new QLabel(QStringLiteral("000 000 000"), host_card);
    device_id_lbl_->setObjectName("DeviceIdLabel");
    id_box->addWidget(device_id_lbl_);
    auto* copy_id_btn = new QPushButton(QStringLiteral("复制"), host_card);
    copy_id_btn->setProperty("class", "SecondaryBtn");
    connect(copy_id_btn, &QPushButton::clicked, this, [this]() {
        QApplication::clipboard()->setText(device_id_);
        onAppendLog(QStringLiteral("[UI] 已复制本机设备 ID: %1").arg(device_id_));
    });
    id_box->addWidget(copy_id_btn);
    id_col->addLayout(id_box);
    cred_row->addLayout(id_col, 1);

    // Right col: Password
    auto* pwd_col = new QVBoxLayout();
    auto* pwd_cap = new QLabel(QStringLiteral("临时访问密码"), host_card);
    pwd_cap->setProperty("class", "Muted");
    pwd_col->addWidget(pwd_cap);

    auto* pwd_box = new QHBoxLayout();
    password_edit_ = new QLineEdit(host_card);
    password_edit_->setFixedWidth(150);
    pwd_box->addWidget(password_edit_);
    auto* rand_pwd_btn = new QPushButton(QStringLiteral("刷新"), host_card);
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
    pwd_box->addWidget(rand_pwd_btn);
    pwd_box->addStretch(1);
    pwd_col->addLayout(pwd_box);
    cred_row->addLayout(pwd_col, 1);
    hc_lay->addLayout(cred_row);

    connect(password_edit_, &QLineEdit::editingFinished, this, [this]() {
        SaveSettings();
        signal_client_.UpdateEndpoint(lan_ips_, host_transport_.LocalPort(),
                                      QString::fromStdString(nat_info_.public_ip),
                                      nat_info_.public_port1,
                                      QString::fromStdString(nat_info_.nat_type),
                                      password_edit_->text());
    });

    // Toggles row
    auto* tog_row = new QHBoxLayout();
    tog_row->setSpacing(18);
    allow_control_chk_ = new QCheckBox(QStringLiteral("允许被远控"), host_card);
    allow_control_chk_->setChecked(true);
    allow_input_chk_ = new QCheckBox(QStringLiteral("允许键鼠操作"), host_card);
    allow_input_chk_->setChecked(true);
    connect(allow_input_chk_, &QCheckBox::toggled, this, [this](bool on) { remote_host_.SetAllowInput(on); });
    auto_clip_chk_ = new QCheckBox(QStringLiteral("自动双向同步剪贴板"), host_card);
    auto_clip_chk_->setChecked(true);
    default_privacy_chk_ = new QCheckBox(QStringLiteral("被控时默认开启隐私屏"), host_card);
    default_privacy_chk_->setChecked(false);

    tog_row->addWidget(allow_control_chk_);
    tog_row->addWidget(allow_input_chk_);
    tog_row->addWidget(auto_clip_chk_);
    tog_row->addWidget(default_privacy_chk_);
    tog_row->addStretch(1);
    hc_lay->addLayout(tog_row);

    // Active Host Session Status Banner
    auto* status_row = new QHBoxLayout();
    host_state_lbl_ = new QLabel(QStringLiteral("当前状态：空闲待命（支持多屏幕切换 · 隐私屏保护 · 自动剪贴板）"), host_card);
    host_state_lbl_->setWordWrap(true);
    host_state_lbl_->setStyleSheet("background-color:#0B1019; border:1px solid #1E2C42; border-radius:8px; padding:9px 12px; color:#9AB0C9;");
    status_row->addWidget(host_state_lbl_, 1);

    host_privacy_btn_ = new QPushButton(QStringLiteral("🛡 切换隐私屏"), host_card);
    host_privacy_btn_->setProperty("class", "SecondaryBtn");
    host_privacy_btn_->setVisible(false);
    connect(host_privacy_btn_, &QPushButton::clicked, this, [this]() {
        remote_host_.SetPrivacyScreen(!remote_host_.IsPrivacyScreenEnabled());
    });
    status_row->addWidget(host_privacy_btn_);

    kick_btn_ = new QPushButton(QStringLiteral("断开被控"), host_card);
    kick_btn_->setProperty("class", "DangerBtn");
    kick_btn_->setVisible(false);
    connect(kick_btn_, &QPushButton::clicked, this, &MainWindow::onKickHostSession);
    status_row->addWidget(kick_btn_);
    hc_lay->addLayout(status_row);

    dev_lay->addWidget(host_card);

    // Favorite Devices Section
    auto* fav_card = new QFrame(dev_page);
    fav_card->setProperty("class", "Card");
    auto* fc_lay = new QVBoxLayout(fav_card);
    fc_lay->setContentsMargins(20, 16, 20, 16);
    fc_lay->setSpacing(10);

    auto* fav_hdr = new QHBoxLayout();
    auto* fav_title = new QLabel(QStringLiteral("★ 收藏的常用设备"), fav_card);
    fav_title->setProperty("class", "CardTitle");
    fav_hdr->addWidget(fav_title);
    fav_hdr->addStretch(1);
    auto* fav_hint = new QLabel(QStringLiteral("一键直连 · 支持自定义备注名"), fav_card);
    fav_hint->setProperty("class", "Muted");
    fav_hdr->addWidget(fav_hint);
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

    dev_lay->addWidget(fav_card, 1);
    pages_->addWidget(dev_page);

    // ---------- Page 1: Remote Connect & Connection History ----------
    auto* assist_page = new QWidget(pages_);
    auto* assist_lay = new QVBoxLayout(assist_page);
    assist_lay->setContentsMargins(24, 22, 24, 22);
    assist_lay->setSpacing(16);

    // Quick Connect Card
    auto* conn_card = new QFrame(assist_page);
    conn_card->setProperty("class", "Card");
    auto* cc_lay = new QVBoxLayout(conn_card);
    cc_lay->setContentsMargins(20, 18, 20, 18);
    cc_lay->setSpacing(12);

    auto* cc_title = new QLabel(QStringLiteral("发起远程连接"), conn_card);
    cc_title->setProperty("class", "CardTitle");
    cc_lay->addWidget(cc_title);

    auto* inp_row = new QHBoxLayout();
    inp_row->setSpacing(10);
    target_id_edit_ = new QLineEdit(conn_card);
    target_id_edit_->setPlaceholderText(QStringLiteral("输入对方 9 位设备 ID"));
    inp_row->addWidget(target_id_edit_, 2);

    target_pwd_edit_ = new QLineEdit(conn_card);
    target_pwd_edit_->setPlaceholderText(QStringLiteral("输入对方临时访问密码"));
    target_pwd_edit_->setEchoMode(QLineEdit::Password);
    inp_row->addWidget(target_pwd_edit_, 1);

    auto* conn_btn = new QPushButton(QStringLiteral("立即远程控制"), conn_card);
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

    fav_after_connect_chk_ = new QCheckBox(QStringLiteral("连接时顺便收藏该设备"), conn_card);
    opt_row->addWidget(fav_after_connect_chk_);
    opt_row->addStretch(1);
    cc_lay->addLayout(opt_row);

    assist_lay->addWidget(conn_card);

    // Connection History Card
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
    auto* hist_hint = new QLabel(QStringLiteral("点 ★ 可将历史设备加入「我的设备」收藏夹"), hist_card);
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

    // ---------- Page 2: Server & Network Settings ----------
    auto* set_page = new QWidget(pages_);
    auto* set_lay = new QVBoxLayout(set_page);
    set_lay->setContentsMargins(24, 22, 24, 22);
    set_lay->setSpacing(16);

    auto* set_card = new QFrame(set_page);
    set_card->setProperty("class", "Card");
    auto* sc_lay = new QVBoxLayout(set_card);
    sc_lay->setContentsMargins(22, 20, 22, 20);
    sc_lay->setSpacing(14);

    auto* st_title = new QLabel(QStringLiteral("信令 / STUN / 中继服务器配置"), set_card);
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

    fec_chk_ = new QCheckBox(QStringLiteral("启用视频块级 FEC 前向纠错（弱网抗丢包）"), set_card);
    fec_chk_->setChecked(true);
    form->addRow(QStringLiteral("抗弱网策略:"), fec_chk_);

    sc_lay->addLayout(form);

    auto* apply_row = new QHBoxLayout();
    auto* apply_btn = new QPushButton(QStringLiteral("保存并重新探测 NAT / 重连服务器"), set_card);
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
    endpoint_detail_lbl_->setStyleSheet("background-color:#0B1019; border:1px solid #1E2C42; border-radius:8px; padding:12px; color:#9AB0C9; font-family:Consolas,'SF Mono',monospace;");
    sc_lay->addWidget(endpoint_detail_lbl_);

    set_lay->addWidget(set_card);
    set_lay->addStretch(1);
    pages_->addWidget(set_page);

    // ---------- Page 3: Logs ----------
    auto* log_page = new QWidget(pages_);
    auto* log_lay = new QVBoxLayout(log_page);
    log_lay->setContentsMargins(24, 22, 24, 22);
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
    QPushButton* btns[4] = {nav_devices_btn_, nav_assist_btn_, nav_settings_btn_, nav_logs_btn_};
    for (int i = 0; i < 4; ++i) {
        btns[i]->setProperty("active", i == index);
        btns[i]->style()->unpolish(btns[i]);
        btns[i]->style()->polish(btns[i]);
    }
}

void MainWindow::LoadSettings() {
    QSettings s("UURemote", QString("Client_%1").arg(profile_name_));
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
    QSettings s("UURemote", QString("Client_%1").arg(profile_name_));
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
    QSettings s("UURemote", QString("Client_%1").arg(profile_name_));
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
    SaveDevicesStore();
    RebuildDeviceViews();
}

void MainWindow::RebuildDeviceViews() {
    auto clear_layout = [](QVBoxLayout* lay) {
        if (!lay) return;
        while (QLayoutItem* item = lay->takeAt(0)) {
            if (QWidget* w = item->widget()) w->deleteLater();
            delete item;
        }
    };
    clear_layout(fav_cards_layout_);
    clear_layout(history_cards_layout_);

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
        t_lbl->setStyleSheet("color:#FFFFFF; font-size:14px; font-weight:700; background:transparent;");
        info->addWidget(t_lbl);

        auto* sub_lbl = new QLabel(QStringLiteral("最近连接: %1   ·   已连 %2 次").arg(d.last_connected).arg(d.connect_count), card);
        sub_lbl->setProperty("class", "Muted");
        sub_lbl->setStyleSheet("background:transparent;");
        info->addWidget(sub_lbl);
        row->addLayout(info, 1);

        auto* star_btn = new QPushButton(d.favorite ? QStringLiteral("★") : QStringLiteral("☆"), card);
        star_btn->setToolTip(d.favorite ? QStringLiteral("取消收藏") : QStringLiteral("加入收藏"));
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

        auto* go_btn = new QPushButton(QStringLiteral("远程控制"), card);
        go_btn->setProperty("class", "PrimaryBtn");
        connect(go_btn, &QPushButton::clicked, this, [this, id = d.device_id, pwd = d.password, al = d.alias]() {
            onQuickConnectDevice(id, pwd, al);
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
        auto* empty = new QLabel(QStringLiteral("暂无收藏设备。可在「远程连接 & 历史」中连接设备后点击 ★ 收藏，之后即可在此一键直连。"));
        empty->setProperty("class", "Muted");
        empty->setAlignment(Qt::AlignCenter);
        empty->setWordWrap(true);
        empty->setStyleSheet("padding:28px; color:#6D809B; background:transparent;");
        fav_cards_layout_->addWidget(empty);
    }
    fav_cards_layout_->addStretch(1);

    if (saved_devices_.isEmpty()) {
        auto* empty = new QLabel(QStringLiteral("暂无连接历史，输入上方目标设备 ID 开始首次 P2P 远程连接吧。"));
        empty->setProperty("class", "Muted");
        empty->setAlignment(Qt::AlignCenter);
        empty->setStyleSheet("padding:28px; color:#6D809B; background:transparent;");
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
                ? "background-color:rgba(0,223,162,0.16); color:#00DFA2; border-radius:8px; padding:6px 10px; font-weight:700;"
                : "background-color:rgba(245,158,11,0.18); color:#FBBF24; border-radius:8px; padding:6px 10px; font-weight:700;");
        onAppendLog(QStringLiteral("[STUN] 成功! 公网映射=%1:%2 (端口2=%3) NAT类型=%4")
            .arg(QString::fromStdString(nat_info_.public_ip))
            .arg(nat_info_.public_port1).arg(nat_info_.public_port2).arg(nat_text));
    } else {
        nat_badge_lbl_->setText(QStringLiteral("NAT: 未响应"));
        onAppendLog(QStringLiteral("[STUN] 未收到回复（请检查服务端 UDP %1/%2 是否运行并放行防火墙）").arg(stun1).arg(stun2));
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
        signal_status_lbl_->setStyleSheet("color:#00DFA2; font-weight:700; font-size:12px; padding:4px 6px;");
    } else {
        signal_status_lbl_->setText(QStringLiteral("○ 信令离线"));
        signal_status_lbl_->setStyleSheet("color:#FB7185; font-size:12px; padding:4px 6px;");
    }
}

void MainWindow::onRegistered(bool ok, const QString& obs_ip, quint16 relay_port, const QString& error) {
    if (ok) {
        onAppendLog(QStringLiteral("[信令] 注册成功! 服务端观测IP=%1, Relay端口=%2").arg(obs_ip).arg(relay_port));
    } else {
        onAppendLog(QStringLiteral("[信令] 注册失败: %1").arg(error));
    }
}

void MainWindow::onQuickConnectDevice(const QString& dev_id, const QString& pwd, const QString& alias) {
    target_id_edit_->setText(dev_id);
    target_pwd_edit_->setText(pwd);
    pending_viewer_alias_ = alias;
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
        QMessageBox::warning(this, QStringLiteral("提示"), QStringLiteral("信令服务器未连接，请先检查「服务器与网络」配置"));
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
        onAppendLog(QStringLiteral("[主控] 连接被拒绝: %1").arg(info.error));
        QMessageBox::warning(this, QStringLiteral("连接失败"), info.error);
        return;
    }

    onAppendLog(QStringLiteral("[主控] 撮合成功! peer=%1 pub=%2:%3 nat=%4 relay_token=%5 -> 启动 P2P 与右上角控制中心")
        .arg(info.peer_id, QString::fromStdString(info.candidates.pub_ip))
        .arg(info.candidates.pub_port)
        .arg(QString::fromStdString(info.candidates.nat_type))
        .arg(info.candidates.relay_token));

    if (video_window_) {
        video_window_->close();
        video_window_ = nullptr;
    }

    QString alias = pending_viewer_alias_.isEmpty() ? LookupAlias(info.peer_id) : pending_viewer_alias_;
    pending_viewer_alias_.clear();

    video_window_ = new VideoWindow(
        info.session_id, info.peer_id, alias,
        &viewer_transport_, info.candidates,
        pending_viewer_bitrate_, pending_viewer_fps_,
        auto_clip_chk_->isChecked());
    video_window_->setAttribute(Qt::WA_DeleteOnClose);
    connect(video_window_, &VideoWindow::sessionClosed, this, [this](const QString& sid, const QString& tid) {
        signal_client_.SendDisconnect(sid, tid);
        video_window_ = nullptr;
        onAppendLog(QStringLiteral("[主控] 会话已关闭: %1").arg(sid));
    });
    video_window_->show();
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
        onAppendLog(QStringLiteral("[被控] 已拒绝来自 %1 的远控请求（未开启允许被控）").arg(info.peer_id));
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
        kick_btn_->setVisible(true);
        host_privacy_btn_->setVisible(true);
        onAppendLog(QStringLiteral("[被控] 推流引擎已启动（多屏 + 隐私屏 + 自动剪贴板 + P2P/Relay）"));
    } else {
        onAppendLog(QStringLiteral("[被控] 推流引擎启动失败！"));
    }
}

void MainWindow::onPeerDisconnected(const QString& session_id) {
    if (session_id == active_host_session_id_ && remote_host_.IsRunning()) {
        remote_host_.Stop();
        active_host_session_id_.clear();
        active_host_peer_id_.clear();
        kick_btn_->setVisible(false);
        host_privacy_btn_->setVisible(false);
        host_state_lbl_->setText(QStringLiteral("当前状态：空闲待命（对方已断开连接，隐私屏已自动恢复）"));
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
        kick_btn_->setVisible(false);
        host_privacy_btn_->setVisible(false);
        host_state_lbl_->setText(QStringLiteral("当前状态：空闲待命（已主动断开，隐私屏已恢复）"));
        onAppendLog(QStringLiteral("[被控] 已主动断开当前远程控制会话"));
    }
}

void MainWindow::onHostStatsTick() {
    if (!remote_host_.IsRunning()) return;
    auto st = remote_host_.GetStats();
    QString mode_str = QStringLiteral("打洞中");
    if (st.transport.mode == LinkMode::P2P_LAN) mode_str = QStringLiteral("P2P 局域网直连");
    else if (st.transport.mode == LinkMode::P2P_WAN) mode_str = QStringLiteral("P2P 公网打洞直连");
    else if (st.transport.mode == LinkMode::RELAY) mode_str = QStringLiteral("服务器中继转发");

    host_privacy_btn_->setText(st.privacy_enabled ? QStringLiteral("🛡 关闭隐私屏") : QStringLiteral("🛡 开启隐私屏"));
    host_state_lbl_->setText(
        QStringLiteral("● 正在被设备 %1 远程控制  |  屏幕 %2/%3  |  隐私屏: %4\n链路: %5 (%6) | RTT %7 ms | %8×%9 @ %10 FPS | %11 Mbps")
            .arg(active_host_peer_id_)
            .arg(st.active_display + 1).arg(std::max(1, st.display_count))
            .arg(st.privacy_enabled ? QStringLiteral("已开启") : QStringLiteral("未开启"))
            .arg(mode_str, QString::fromStdString(st.transport.active_remote_addr))
            .arg(st.transport.rtt_ms, 0, 'f', 1)
            .arg(st.width).arg(st.height)
            .arg(st.encode_fps, 0, 'f', 0)
            .arg(st.bitrate_mbps, 0, 'f', 1));
}

void MainWindow::onAppendLog(const QString& msg) {
    QString ts = QDateTime::currentDateTime().toString("HH:mm:ss.zzz");
    log_edit_->appendPlainText(QStringLiteral("[%1] %2").arg(ts, msg));
}

} // namespace uuremote
