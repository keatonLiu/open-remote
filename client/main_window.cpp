#include "main_window.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QRandomGenerator>
#include <QSettings>
#include <QUuid>
#include <QVBoxLayout>

namespace uuremote {

MainWindow::MainWindow(const QString& profile_name, QWidget* parent)
    : QMainWindow(parent), profile_name_(profile_name)
{
    setWindowTitle(profile_name_ == "default"
        ? QStringLiteral("UURemote 远程控制 (Qt6 P2P版)")
        : QStringLiteral("UURemote 远程控制 [%1]").arg(profile_name_));
    resize(980, 640);
    setMinimumSize(860, 560);

    host_transport_.BindLocal(0);
    viewer_transport_.BindLocal(0);

    for (const auto& ip : UdpP2PTransport::EnumerateLanIPv4s()) {
        lan_ips_.append(QString::fromStdString(ip));
    }

    BuildUi();
    LoadSettings();

    connect(&signal_client_, &SignalClient::connectionStateChanged, this, &MainWindow::onSignalStateChanged);
    connect(&signal_client_, &SignalClient::registered, this, &MainWindow::onRegistered);
    connect(&signal_client_, &SignalClient::incomingCall, this, &MainWindow::onIncomingCall);
    connect(&signal_client_, &SignalClient::connectAck, this, &MainWindow::onConnectAck);
    connect(&signal_client_, &SignalClient::peerDisconnected, this, &MainWindow::onPeerDisconnected);
    connect(&signal_client_, &SignalClient::logMessage, this, &MainWindow::onAppendLog);

    host_stats_timer_.setInterval(800);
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

    // ================= Left Sidebar =================
    auto* sidebar = new QWidget(central);
    sidebar->setObjectName("Sidebar");
    sidebar->setFixedWidth(210);
    auto* sb_lay = new QVBoxLayout(sidebar);
    sb_lay->setContentsMargins(16, 22, 16, 18);
    sb_lay->setSpacing(8);

    auto* brand = new QLabel(QStringLiteral("UU Remote"), sidebar);
    brand->setObjectName("BrandTitle");
    sb_lay->addWidget(brand);

    auto* sub = new QLabel(QStringLiteral("超低延迟 P2P 远控引擎"), sidebar);
    sub->setObjectName("BrandSub");
    sb_lay->addWidget(sub);
    sb_lay->addSpacing(18);

    nav_home_btn_ = new QPushButton(QStringLiteral("  远程桌面"), sidebar);
    nav_home_btn_->setProperty("class", "NavBtn");
    nav_home_btn_->setProperty("active", true);
    connect(nav_home_btn_, &QPushButton::clicked, this, [this]() { onSwitchPage(0); });
    sb_lay->addWidget(nav_home_btn_);

    nav_settings_btn_ = new QPushButton(QStringLiteral("  服务器与网络"), sidebar);
    nav_settings_btn_->setProperty("class", "NavBtn");
    connect(nav_settings_btn_, &QPushButton::clicked, this, [this]() { onSwitchPage(1); });
    sb_lay->addWidget(nav_settings_btn_);

    nav_logs_btn_ = new QPushButton(QStringLiteral("  链路日志"), sidebar);
    nav_logs_btn_->setProperty("class", "NavBtn");
    connect(nav_logs_btn_, &QPushButton::clicked, this, [this]() { onSwitchPage(2); });
    sb_lay->addWidget(nav_logs_btn_);

    sb_lay->addStretch(1);

    nat_badge_lbl_ = new QLabel(QStringLiteral("NAT: 探测中..."), sidebar);
    nat_badge_lbl_->setStyleSheet("background-color:#1B2536; color:#9FB0C7; border-radius:8px; padding:6px 10px; font-size:12px;");
    sb_lay->addWidget(nat_badge_lbl_);

    signal_status_lbl_ = new QLabel(QStringLiteral("○ 信令未连接"), sidebar);
    signal_status_lbl_->setStyleSheet("color:#8496B0; font-size:12px; padding:4px 6px;");
    sb_lay->addWidget(signal_status_lbl_);

    root->addWidget(sidebar);

    // ================= Stacked Main Pages =================
    pages_ = new QStackedWidget(central);
    root->addWidget(pages_, 1);

    // ---------- Page 0: Home (Host Card + Viewer Card) ----------
    auto* home_page = new QWidget(pages_);
    auto* home_lay = new QVBoxLayout(home_page);
    home_lay->setContentsMargins(24, 24, 24, 24);
    home_lay->setSpacing(18);

    auto* cards_row = new QHBoxLayout();
    cards_row->setSpacing(18);

    // Left Card: Local Device (Controlled Host)
    auto* host_card = new QFrame(home_page);
    host_card->setProperty("class", "Card");
    auto* hc_lay = new QVBoxLayout(host_card);
    hc_lay->setContentsMargins(20, 20, 20, 20);
    hc_lay->setSpacing(12);

    auto* hc_title = new QLabel(QStringLiteral("本机设备（允许被远控）"), host_card);
    hc_title->setProperty("class", "CardTitle");
    hc_lay->addWidget(hc_title);

    auto* id_cap = new QLabel(QStringLiteral("本机设备 ID"), host_card);
    id_cap->setProperty("class", "Muted");
    hc_lay->addWidget(id_cap);

    auto* id_row = new QHBoxLayout();
    device_id_lbl_ = new QLabel(QStringLiteral("000 000 000"), host_card);
    device_id_lbl_->setObjectName("DeviceIdLabel");
    id_row->addWidget(device_id_lbl_);
    id_row->addStretch(1);

    auto* copy_id_btn = new QPushButton(QStringLiteral("复制"), host_card);
    copy_id_btn->setProperty("class", "SecondaryBtn");
    connect(copy_id_btn, &QPushButton::clicked, this, [this]() {
        QApplication::clipboard()->setText(device_id_);
        onAppendLog(QStringLiteral("[UI] 已复制本机设备 ID: %1").arg(device_id_));
    });
    id_row->addWidget(copy_id_btn);
    hc_lay->addLayout(id_row);

    auto* pwd_cap = new QLabel(QStringLiteral("临时访问密码"), host_card);
    pwd_cap->setProperty("class", "Muted");
    hc_lay->addWidget(pwd_cap);

    auto* pwd_row = new QHBoxLayout();
    password_edit_ = new QLineEdit(host_card);
    password_edit_->setPlaceholderText(QStringLiteral("访问密码"));
    pwd_row->addWidget(password_edit_, 1);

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
    pwd_row->addWidget(rand_pwd_btn);
    hc_lay->addLayout(pwd_row);

    connect(password_edit_, &QLineEdit::editingFinished, this, [this]() {
        SaveSettings();
        signal_client_.UpdateEndpoint(lan_ips_, host_transport_.LocalPort(),
                                      QString::fromStdString(nat_info_.public_ip),
                                      nat_info_.public_port1,
                                      QString::fromStdString(nat_info_.nat_type),
                                      password_edit_->text());
    });

    allow_control_chk_ = new QCheckBox(QStringLiteral("允许其他设备远程连接本机"), host_card);
    allow_control_chk_->setChecked(true);
    hc_lay->addWidget(allow_control_chk_);

    allow_input_chk_ = new QCheckBox(QStringLiteral("允许远端键鼠控制本机"), host_card);
    allow_input_chk_->setChecked(true);
    connect(allow_input_chk_, &QCheckBox::toggled, this, [this](bool on) {
        remote_host_.SetAllowInput(on);
    });
    hc_lay->addWidget(allow_input_chk_);

    hc_lay->addStretch(1);

    host_state_lbl_ = new QLabel(QStringLiteral("当前状态：空闲待命（等待远程连接）"), host_card);
    host_state_lbl_->setWordWrap(true);
    host_state_lbl_->setStyleSheet("background-color:#0D131E; border:1px solid #223047; border-radius:8px; padding:10px; color:#9FB0C7;");
    hc_lay->addWidget(host_state_lbl_);

    kick_btn_ = new QPushButton(QStringLiteral("断开当前远控"), host_card);
    kick_btn_->setProperty("class", "DangerBtn");
    kick_btn_->setVisible(false);
    connect(kick_btn_, &QPushButton::clicked, this, &MainWindow::onKickHostSession);
    hc_lay->addWidget(kick_btn_);

    cards_row->addWidget(host_card, 1);

    // Right Card: Connect Remote (Controller Viewer)
    auto* viewer_card = new QFrame(home_page);
    viewer_card->setProperty("class", "Card");
    auto* vc_lay = new QVBoxLayout(viewer_card);
    vc_lay->setContentsMargins(20, 20, 20, 20);
    vc_lay->setSpacing(12);

    auto* vc_title = new QLabel(QStringLiteral("控制远程设备"), viewer_card);
    vc_title->setProperty("class", "CardTitle");
    vc_lay->addWidget(vc_title);

    target_id_edit_ = new QLineEdit(viewer_card);
    target_id_edit_->setPlaceholderText(QStringLiteral("输入对方 9 位设备 ID"));
    vc_lay->addWidget(target_id_edit_);

    target_pwd_edit_ = new QLineEdit(viewer_card);
    target_pwd_edit_->setPlaceholderText(QStringLiteral("输入对方访问密码"));
    target_pwd_edit_->setEchoMode(QLineEdit::Password);
    vc_lay->addWidget(target_pwd_edit_);

    auto* qrow = new QHBoxLayout();
    init_quality_combo_ = new QComboBox(viewer_card);
    init_quality_combo_->addItem(QStringLiteral("流畅 4Mbps"), 4000);
    init_quality_combo_->addItem(QStringLiteral("高清 8Mbps"), 8000);
    init_quality_combo_->addItem(QStringLiteral("超清 16Mbps"), 16000);
    init_quality_combo_->addItem(QStringLiteral("蓝光 30Mbps"), 30000);
    init_quality_combo_->setCurrentIndex(1);
    qrow->addWidget(init_quality_combo_, 1);

    init_fps_combo_ = new QComboBox(viewer_card);
    init_fps_combo_->addItem(QStringLiteral("30 FPS"), 30);
    init_fps_combo_->addItem(QStringLiteral("60 FPS"), 60);
    init_fps_combo_->addItem(QStringLiteral("90 FPS"), 90);
    init_fps_combo_->setCurrentIndex(1);
    qrow->addWidget(init_fps_combo_, 1);
    vc_lay->addLayout(qrow);

    connect_btn_ = new QPushButton(QStringLiteral("立即远程连接 (P2P 优先)"), viewer_card);
    connect_btn_->setProperty("class", "PrimaryBtn");
    connect(connect_btn_, &QPushButton::clicked, this, &MainWindow::onConnectClicked);
    vc_lay->addWidget(connect_btn_);

    auto* rec_lbl = new QLabel(QStringLiteral("最近连接的设备（双击填充）"), viewer_card);
    rec_lbl->setProperty("class", "Muted");
    vc_lay->addWidget(rec_lbl);

    recent_list_ = new QListWidget(viewer_card);
    connect(recent_list_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) {
        target_id_edit_->setText(it->data(Qt::UserRole).toString());
        target_pwd_edit_->setText(it->data(Qt::UserRole + 1).toString());
    });
    vc_lay->addWidget(recent_list_, 1);

    cards_row->addWidget(viewer_card, 1);
    home_lay->addLayout(cards_row, 1);

    pages_->addWidget(home_page);

    // ---------- Page 1: Server & Network Settings ----------
    auto* set_page = new QWidget(pages_);
    auto* set_lay = new QVBoxLayout(set_page);
    set_lay->setContentsMargins(24, 24, 24, 24);
    set_lay->setSpacing(16);

    auto* set_card = new QFrame(set_page);
    set_card->setProperty("class", "Card");
    auto* sc_lay = new QVBoxLayout(set_card);
    sc_lay->setContentsMargins(22, 22, 22, 22);
    sc_lay->setSpacing(14);

    auto* st_title = new QLabel(QStringLiteral("信令 / STUN / 中继服务器配置（支持部署到北京阿里云）"), set_card);
    st_title->setProperty("class", "CardTitle");
    sc_lay->addWidget(st_title);

    auto* form = new QFormLayout();
    form->setSpacing(12);

    server_host_edit_ = new QLineEdit(set_card);
    server_host_edit_->setPlaceholderText(QStringLiteral("例如 127.0.0.1 或你的阿里云公网 IP"));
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
    endpoint_detail_lbl_->setStyleSheet("background-color:#0D131E; border:1px solid #223047; border-radius:8px; padding:12px; color:#9AB0C9; font-family:Consolas,monospace;");
    sc_lay->addWidget(endpoint_detail_lbl_);

    set_lay->addWidget(set_card);
    set_lay->addStretch(1);
    pages_->addWidget(set_page);

    // ---------- Page 2: Logs ----------
    auto* log_page = new QWidget(pages_);
    auto* log_lay = new QVBoxLayout(log_page);
    log_lay->setContentsMargins(24, 24, 24, 24);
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
    QPushButton* btns[3] = {nav_home_btn_, nav_settings_btn_, nav_logs_btn_};
    for (int i = 0; i < 3; ++i) {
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

    int rec_count = s.beginReadArray("recent");
    for (int i = 0; i < rec_count; ++i) {
        s.setArrayIndex(i);
        QString rid = s.value("id").toString();
        QString rpwd = s.value("pwd").toString();
        if (!rid.isEmpty()) {
            auto* it = new QListWidgetItem(QStringLiteral("设备 %1").arg(rid));
            it->setData(Qt::UserRole, rid);
            it->setData(Qt::UserRole + 1, rpwd);
            recent_list_->addItem(it);
        }
    }
    s.endArray();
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
}

void MainWindow::SaveRecentDevice(const QString& dev_id, const QString& pwd) {
    for (int i = 0; i < recent_list_->count(); ++i) {
        if (recent_list_->item(i)->data(Qt::UserRole).toString() == dev_id) {
            delete recent_list_->takeItem(i);
            break;
        }
    }
    auto* it = new QListWidgetItem(QStringLiteral("设备 %1").arg(dev_id));
    it->setData(Qt::UserRole, dev_id);
    it->setData(Qt::UserRole + 1, pwd);
    recent_list_->insertItem(0, it);
    while (recent_list_->count() > 10) delete recent_list_->takeItem(10);

    QSettings s("UURemote", QString("Client_%1").arg(profile_name_));
    s.beginWriteArray("recent", recent_list_->count());
    for (int i = 0; i < recent_list_->count(); ++i) {
        s.setArrayIndex(i);
        s.setValue("id", recent_list_->item(i)->data(Qt::UserRole).toString());
        s.setValue("pwd", recent_list_->item(i)->data(Qt::UserRole + 1).toString());
    }
    s.endArray();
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
        onAppendLog(QStringLiteral("[STUN] 未收到回复（请检查服务端 UDP %1/%2 是否启动并放行防火墙）").arg(stun1).arg(stun2));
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

void MainWindow::onConnectClicked() {
    QString tid = target_id_edit_->text().remove(' ').trimmed();
    QString tpwd = target_pwd_edit_->text().trimmed();
    if (tid.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("提示"), QStringLiteral("请输入目标设备 ID"));
        return;
    }
    if (!signal_client_.IsConnected()) {
        QMessageBox::warning(this, QStringLiteral("提示"), QStringLiteral("信令服务器未连接，请先在「服务器与网络」页检查配置"));
        return;
    }

    // Probe NAT fresh for viewer socket right before connecting so mapped port is hot!
    QString host = server_host_edit_->text().trimmed();
    auto vnat = viewer_transport_.ProbeNat(host.toStdString(),
                                           static_cast<uint16_t>(stun1_port_spin_->value()),
                                           static_cast<uint16_t>(stun2_port_spin_->value()), 700);
    pending_viewer_session_id_ = QUuid::createUuid().toString(QUuid::WithoutBraces).left(12);
    int fps = init_fps_combo_->currentData().toInt();
    int br = init_quality_combo_->currentData().toInt();

    SaveRecentDevice(tid, tpwd);
    onAppendLog(QStringLiteral("[主控] 发起连接 target=%1 session=%2 viewer_pub=%3:%4 (%5)")
        .arg(tid, pending_viewer_session_id_, QString::fromStdString(vnat.public_ip))
        .arg(vnat.public_port1).arg(QString::fromStdString(vnat.nat_type)));

    signal_client_.RequestConnect(
        pending_viewer_session_id_, tid, tpwd,
        lan_ips_, viewer_transport_.LocalPort(),
        QString::fromStdString(vnat.public_ip), vnat.public_port1,
        QString::fromStdString(vnat.nat_type), fps, br);
}

void MainWindow::onConnectAck(const ConnectAckInfo& info) {
    if (!info.ok) {
        onAppendLog(QStringLiteral("[主控] 连接被拒绝: %1").arg(info.error));
        QMessageBox::warning(this, QStringLiteral("连接失败"), info.error);
        return;
    }

    onAppendLog(QStringLiteral("[主控] 撮合成功! peer=%1 pub=%2:%3 nat=%4 relay_token=%5 -> 启动 P2P 打洞与渲染窗口")
        .arg(info.peer_id, QString::fromStdString(info.candidates.pub_ip))
        .arg(info.candidates.pub_port)
        .arg(QString::fromStdString(info.candidates.nat_type))
        .arg(info.candidates.relay_token));

    if (video_window_) {
        video_window_->close();
        video_window_ = nullptr;
    }

    video_window_ = new VideoWindow(info.session_id, info.peer_id, &viewer_transport_, info.candidates);
    video_window_->setAttribute(Qt::WA_DeleteOnClose);
    connect(video_window_, &VideoWindow::sessionClosed, this, [this](const QString& sid, const QString& tid) {
        signal_client_.SendDisconnect(sid, tid);
        video_window_ = nullptr;
        onAppendLog(QStringLiteral("[主控] 会话已关闭: %1").arg(sid));
    });
    video_window_->show();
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
    int max_h = max_res_combo_->currentData().toInt();
    if (max_h == 1080) { cfg.max_width = 1920; cfg.max_height = 1080; }
    else if (max_h == 1440) { cfg.max_width = 2560; cfg.max_height = 1440; }
    else { cfg.max_width = 0; cfg.max_height = 0; }

    active_host_session_id_ = info.session_id;
    active_host_peer_id_ = info.peer_id;

    bool ok = remote_host_.Start(&host_transport_, info.candidates, cfg,
        [this](const std::string& utf8_text) {
            QString qtext = QString::fromUtf8(utf8_text.data(), static_cast<qsizetype>(utf8_text.size()));
            QMetaObject::invokeMethod(this, [qtext]() {
                QApplication::clipboard()->setText(qtext);
            }, Qt::QueuedConnection);
        });

    if (ok) {
        kick_btn_->setVisible(true);
        onAppendLog(QStringLiteral("[被控] 推流引擎已启动 (DXGI + Media Foundation H.264 + P2P/Relay)"));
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
        host_state_lbl_->setText(QStringLiteral("当前状态：空闲待命（对方已断开连接）"));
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
        host_state_lbl_->setText(QStringLiteral("当前状态：空闲待命（已主动断开）"));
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

    host_state_lbl_->setText(
        QStringLiteral("● 正在被设备 %1 远程控制\n链路: %2 (%3) | RTT %4 ms\n画面: %5x%6 @ %7 FPS | %8 Mbps | 编码 %9 ms\n编码器: %10 | NACK重传: %11")
            .arg(active_host_peer_id_, mode_str, QString::fromStdString(st.transport.active_remote_addr))
            .arg(st.transport.rtt_ms, 0, 'f', 1)
            .arg(st.width).arg(st.height)
            .arg(st.encode_fps, 0, 'f', 0)
            .arg(st.bitrate_mbps, 0, 'f', 1)
            .arg(st.avg_encode_ms, 0, 'f', 1)
            .arg(QString::fromStdString(st.encoder_name))
            .arg(st.nack_rtx_sent));
}

void MainWindow::onAppendLog(const QString& msg) {
    QString ts = QDateTime::currentDateTime().toString("HH:mm:ss.zzz");
    log_edit_->appendPlainText(QStringLiteral("[%1] %2").arg(ts, msg));
}

} // namespace uuremote
