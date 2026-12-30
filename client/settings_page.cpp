#include "main_window.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QScrollArea>
#include <QStackedWidget>
#include <QUrl>

#include "settings_widgets.h"
#include "version.h"

namespace openremote {

// Sections as in UU Remote: general, security, keyboard, network
QWidget* MainWindow::BuildSettingsPage() {
    auto* page = new QWidget(pages_);
    page->setProperty("page", true);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);

    auto* title = new QLabel(QStringLiteral("设置"), page);
    title->setProperty("class", "PageTitle");
    auto* head = new QHBoxLayout(); // a style sheet replaces a label's own margins
    head->setContentsMargins(40, 22, 0, 8);
    head->addWidget(title);
    lay->addLayout(head);

    auto* tabs = new QHBoxLayout();
    tabs->setContentsMargins(24, 0, 0, 0); // the tabs have 16 px of their own
    tabs->setSpacing(0);
    lay->addLayout(tabs);
    auto* rule = new QFrame(page);
    rule->setProperty("class", "PageRule");
    rule->setFixedHeight(1);
    lay->addWidget(rule);
    auto* sections = new QStackedWidget(page);
    sections->setProperty("page", true);
    lay->addWidget(sections, 1);

    auto section = [&](const QString& name) {
        auto* scroll = new QScrollArea(sections);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->viewport()->setAutoFillBackground(false);
        auto* body = new QWidget(scroll);
        body->setProperty("page", true);
        body->setFocusPolicy(Qt::ClickFocus); // a click beside a field finishes editing it
        auto* rows = new QVBoxLayout(body);
        rows->setContentsMargins(40, 14, 32, 24);
        rows->setSpacing(4);
        scroll->setWidget(body);
        const int index = sections->addWidget(scroll);
        auto* tab = new SettingTab(name, page);
        tab->setChecked(index == 0);
        connect(tab, &QPushButton::clicked, sections, [sections, index]() { sections->setCurrentIndex(index); });
        tabs->addWidget(tab);
        return rows;
    };
    auto row = [](QVBoxLayout* to, const char* icon, const QString& name, const QString& text) {
        auto* r = new SettingRow(QString::fromLatin1(icon), name, text, to->parentWidget());
        to->addWidget(r);
        return r;
    };
    auto save = [this]() { SaveSettings(); };
    auto button = [](SettingRow* r, const QString& text) {
        auto* b = new QPushButton(text, r);
        b->setProperty("class", "SecondaryBtn");
        b->setMinimumWidth(84);
        r->Add(b);
        return b;
    };

    // ---- General
    auto* general = section(QStringLiteral("常规"));
    auto_start_chk_ = row(general, "power", QStringLiteral("开机自动启动"),
                          QStringLiteral("登录系统后在后台运行，方便随时连接本机"))->AddSwitch(true);
    connect(auto_start_chk_, &QCheckBox::toggled, this, [this](bool on) {
        ApplyAutoStart(on);
        UpdateTrayStatus();
        SaveSettings();
    });
    prevent_sleep_chk_ = row(general, "awake", QStringLiteral("防止电脑休眠"),
                             QStringLiteral("休眠后无法远程连接本机，建议开启。显示器仍会正常息屏"))->AddSwitch(true);
    connect(prevent_sleep_chk_, &QCheckBox::toggled, this, [this](bool) {
        UpdatePowerAssertion();
        SaveSettings();
    });
    auto_update_chk_ = row(general, "update", QStringLiteral("自动检查更新"),
                           QStringLiteral("启动时检查新版本，安装前会先询问"))->AddSwitch(true);
    connect(auto_update_chk_, &QCheckBox::toggled, this, save);
    row(general, "clipboard", QStringLiteral("剪贴板同步"),
        QStringLiteral("远程连接期间，在一端复制的文字可以在另一端粘贴"))->AddSwitch(auto_clip_chk_);
    connect(auto_clip_chk_, &QCheckBox::toggled, this, save);

    auto* res = row(general, "display", QStringLiteral("被控画面最大分辨率"),
                    QStringLiteral("别人连接本机时生效。分辨率越高越清晰，占用带宽也越多"));
    max_res_combo_ = new QComboBox(res);
    max_res_combo_->addItem(QStringLiteral("原始分辨率"), 0);
    max_res_combo_->addItem(QStringLiteral("2560 x 1440"), 1440);
    max_res_combo_->addItem(QStringLiteral("1920 x 1080"), 1080);
    max_res_combo_->setFixedWidth(136);
    connect(max_res_combo_, &QComboBox::currentIndexChanged, this, save);
    res->Add(max_res_combo_);

    auto* closing = row(general, "window", QStringLiteral("关闭窗口时"), QString());
    close_action_combo_ = new QComboBox(closing);
#ifdef __APPLE__
    close_action_combo_->addItem(QStringLiteral("隐藏到菜单栏"), true);
#else
    close_action_combo_->addItem(QStringLiteral("隐藏到托盘"), true);
#endif
    close_action_combo_->addItem(QStringLiteral("退出程序"), false);
    close_action_combo_->setFixedWidth(136);
    connect(close_action_combo_, &QComboBox::currentIndexChanged, this, save);
    closing->Add(close_action_combo_);

    auto* version = row(general, "info", QStringLiteral("当前版本"),
                        QStringLiteral("v%1 (%2)").arg(QString::fromLatin1(kOpenRemoteVersion), QString::fromLatin1(kOpenRemoteGitCommit)));
    connect(button(version, QStringLiteral("更新日志")), &QPushButton::clicked, this,
            []() { QDesktopServices::openUrl(QUrl(QString::fromLatin1(kOpenRemoteReleasesPageUrl))); });
    check_update_btn_ = button(version, QStringLiteral("检查更新"));
    connect(check_update_btn_, &QPushButton::clicked, this, [this]() { CheckForUpdates(false); });
    general->addStretch(1);

    // ---- Security
    auto* security = section(QStringLiteral("安全"));
    row(security, "shield", QStringLiteral("允许远程控制本机"),
        QStringLiteral("关闭后，其他设备无法连接本机"))->AddSwitch(allow_control_chk_);
    connect(allow_control_chk_, &QCheckBox::toggled, this, save);
    row(security, "mouse", QStringLiteral("允许控制端使用键盘和鼠标"),
        QStringLiteral("关闭后，控制端只能观看画面"))->AddSwitch(allow_input_chk_);
    connect(allow_input_chk_, &QCheckBox::toggled, this, save);
    row(security, "privacy", QStringLiteral("隐私屏"),
        QStringLiteral("被远程控制时，本机显示器自动变黑，防止旁人观看"))->AddSwitch(default_privacy_chk_);
    connect(default_privacy_chk_, &QCheckBox::toggled, this, save);
#ifdef __APPLE__
    const QString lock_text = QStringLiteral("远程连接结束或中断后自动锁定本机。锁屏后可能需要在本机解锁才能再次操作");
#else
    const QString lock_text = QStringLiteral("远程连接结束或中断后自动锁定本机");
#endif
    lock_on_end_chk_ = row(security, "lock", QStringLiteral("断开后自动锁屏"), lock_text)->AddSwitch(false);
    connect(lock_on_end_chk_, &QCheckBox::toggled, this, save);
#ifdef _WIN32
    auto* secure = row(security, "lockscreen", QStringLiteral("锁屏远控"), QString());
    secure_service_chk_ = secure->AddSwitch(false);
    secure_service_hint_ = secure->Text();
    connect(secure_service_chk_, &QCheckBox::clicked, this, &MainWindow::ChangeSecureService);
    RefreshSecureService();
    secure_service_hint_->show();
#endif
    security->addStretch(1);

    // ---- Keyboard
    auto* keyboard = section(QStringLiteral("键盘"));
#ifdef __APPLE__
    key_map_chk_ = row(keyboard, "keyboard", QStringLiteral("Command 键当作 Ctrl 使用"),
                       QStringLiteral("控制 Windows 时，可以用 Command+C / V 复制粘贴。关闭后 Command 对应 Win 键"))->AddSwitch(true);
#else
    key_map_chk_ = row(keyboard, "keyboard", QStringLiteral("互换 Ctrl 和 Win 键"),
                       QStringLiteral("控制 Mac 时，Win 键对应 Command。开启后改为 Ctrl 键对应 Command"))->AddSwitch(false);
#endif
    connect(key_map_chk_, &QCheckBox::toggled, this, [this](bool on) {
        if (video_window_) video_window_->SetKeyMap(on);
        SaveSettings();
    });
    row(keyboard, "attention", QStringLiteral("发送 Ctrl+Alt+Del"),
        QStringLiteral("这组按键会被本机系统拦截，请在远控窗口的“控制中心”里点击发送"));
    keyboard->addStretch(1);

    // ---- Network
    auto* network = section(QStringLiteral("网络"));
    fec_chk_ = row(network, "loss", QStringLiteral("弱网抗丢包"),
                   QStringLiteral("多发送少量校验数据，网络不稳定时画面更流畅"))->AddSwitch(true);
    connect(fec_chk_, &QCheckBox::toggled, this, save);

    auto* status = row(network, "network", QStringLiteral("网络状态"), QStringLiteral("正在检测…"));
    endpoint_detail_lbl_ = status->Text();
    endpoint_detail_lbl_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    connect(button(status, QStringLiteral("查看日志")), &QPushButton::clicked, this, [this]() { onSwitchPage(4); });
    network->addStretch(1);

    tabs->addStretch(1);
    return page;
}

} // namespace openremote
