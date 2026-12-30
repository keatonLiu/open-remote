#include "video_window.h"
#include "remote_tools.h"
#include "logger.h"
#include "theme.h"
#include "ui_effects.h"
#include "version.h"

#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QFormLayout>
#include <QGraphicsDropShadowEffect>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QResizeEvent>
#include <QScreen>
#include <QSettings>
#include <QSizeGrip>
#include <QSysInfo>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace openremote {

// Draggable Chrome-style frameless window top bar for VideoWindow (no OS titlebar/statusbar!)
class VideoChromeTopBar : public QFrame {
public:
    explicit VideoChromeTopBar(QWidget* parent = nullptr) : QFrame(parent) {
        setObjectName("VideoChromeBar");
        setFixedHeight(38);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), QColor(0xE5, 0xE9, 0xF0));
        // Subtle 1px bottom hairline; active white ScreenTab paints flush over it seamlessly!
        p.setPen(QColor(0xD2, 0xD8, 0xE2));
        p.drawLine(0, height() - 1, width(), height() - 1);
    }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && window()) {
            dragging_ = true;
            drag_offset_ = e->globalPosition().toPoint() - window()->frameGeometry().topLeft();
            e->accept();
            return;
        }
        QFrame::mousePressEvent(e);
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (dragging_ && (e->buttons() & Qt::LeftButton) && window()) {
            if (window()->isMaximized() || window()->isFullScreen()) {
                window()->showNormal();
                drag_offset_ = QPoint(window()->width() / 2, 18);
            }
            window()->move(e->globalPosition().toPoint() - drag_offset_);
            e->accept();
            return;
        }
        QFrame::mouseMoveEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        dragging_ = false;
        QFrame::mouseReleaseEvent(e);
    }
    void mouseDoubleClickEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && window()) {
            if (window()->isMaximized()) window()->showNormal();
            else window()->showMaximized();
            e->accept();
            return;
        }
        QFrame::mouseDoubleClickEvent(e);
    }

private:
    bool dragging_ = false;
    QPoint drag_offset_;
};

namespace {

// Small grip at the middle of the upper edge in full screen. In the middle, because the corners of the remote
// screen have menus and window buttons there.
class BarHandle : public QPushButton {
public:
    explicit BarHandle(QWidget* parent) : QPushButton(parent) {
        setFixedSize(72, 14);
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::ArrowCursor);
        rest_.setSingleShot(true);
        rest_.setInterval(120);
        connect(&rest_, &QTimer::timeout, this, &QPushButton::click);
    }

protected:
    void enterEvent(QEnterEvent*) override { rest_.start(); update(); }
    void leaveEvent(QEvent*) override { rest_.stop(); update(); }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, underMouse() ? 170 : 90));
        p.drawRoundedRect(QRectF(0, -8, width(), height() + 8), 7, 7);
        p.setPen(QPen(QColor(255, 255, 255, 230), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const double x = width() / 2.0;
        p.drawPolyline(QPolygonF() << QPointF(x - 5, 4.5) << QPointF(x, 8.5) << QPointF(x + 5, 4.5));
    }

private:
    QTimer rest_;
};

#ifdef _WIN32
// Low-level Windows keyboard hook:
// Intercepts Win/Win+*, Ctrl/Ctrl+* (bypassing Windows IME & Qt focus/Tab stealing!),
// Tab/Shift+Tab, and fullscreen Alt+Tab while VideoWindow is active so macOS/Windows hosts
// receive exact hardware virtual keys (Win -> macOS Command, Ctrl -> macOS Control)!
HHOOK g_win_kb_hook = nullptr;
VideoWindow* g_active_video_win = nullptr;
VideoCanvasWidget* g_active_canvas = nullptr;
bool g_win_left_held = false;
bool g_win_right_held = false;
bool g_ctrl_left_held = false;
bool g_ctrl_right_held = false;
bool g_alt_left_held = false;
bool g_alt_right_held = false;
bool g_shift_left_held = false;
bool g_shift_right_held = false;

uint32_t MapWinKeyIfSwapped(uint32_t vk, bool swap_ctrl_win) {
    if (!swap_ctrl_win) return vk;
    if (vk == VK_LCONTROL || vk == VK_CONTROL) return VK_LWIN;
    if (vk == VK_RCONTROL) return VK_RWIN;
    if (vk == VK_LWIN) return VK_LCONTROL;
    if (vk == VK_RWIN) return VK_RCONTROL;
    return vk;
}

LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && g_active_video_win && g_active_canvas &&
        g_active_canvas->IsInputEnabled() && g_active_video_win->isActiveWindow()) {
        const auto* kbd = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        if (kbd && (kbd->flags & LLKHF_INJECTED) == 0) {
            bool is_down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
            bool is_up = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
            if (is_down || is_up) {
                uint32_t vk = kbd->vkCode;
                bool ext = (kbd->flags & LLKHF_EXTENDED) != 0;
                bool alt_down = (kbd->flags & LLKHF_ALTDOWN) != 0 || g_alt_left_held || g_alt_right_held;

                // Track passive Shift/Alt state accurately
                if (vk == VK_LSHIFT) g_shift_left_held = is_down;
                else if (vk == VK_RSHIFT) g_shift_right_held = is_down;
                else if (vk == VK_LMENU) g_alt_left_held = is_down;
                else if (vk == VK_RMENU) g_alt_right_held = is_down;

                if (vk == VK_LWIN) {
                    g_win_left_held = is_down;
                    g_active_canvas->SendHookedKey(vk, kbd->scanCode, ext, is_down);
                    return 1; // Swallow from local Windows Shell!
                }
                if (vk == VK_RWIN) {
                    g_win_right_held = is_down;
                    g_active_canvas->SendHookedKey(vk, kbd->scanCode, ext, is_down);
                    return 1;
                }
                if (vk == VK_LCONTROL) {
                    g_ctrl_left_held = is_down;
                    g_active_canvas->SendHookedKey(vk, kbd->scanCode, ext, is_down);
                    return 1; // Bypass Windows IME & Qt focus!
                }
                if (vk == VK_RCONTROL) {
                    g_ctrl_right_held = is_down;
                    g_active_canvas->SendHookedKey(vk, kbd->scanCode, ext, is_down);
                    return 1;
                }
                // Intercept ANY key pressed/released while Win is held (except Win+L kernel lock)
                if ((g_win_left_held || g_win_right_held) && vk != 'L') {
                    g_active_canvas->SendHookedKey(vk, kbd->scanCode, ext, is_down);
                    return 1;
                }
                // Intercept ANY key pressed/released while Ctrl is held (except Ctrl+Alt+Delete)
                if ((g_ctrl_left_held || g_ctrl_right_held) && !(alt_down && vk == VK_DELETE)) {
                    g_active_canvas->SendHookedKey(vk, kbd->scanCode, ext, is_down);
                    return 1;
                }
                // Prevent Qt from stealing bare Tab / Shift+Tab for widget focus navigation
                if (vk == VK_TAB && !alt_down) {
                    g_active_canvas->SendHookedKey(vk, kbd->scanCode, ext, is_down);
                    return 1;
                }
                // In fullscreen mode, also capture Alt+Tab / Alt+Esc / Alt+Space for the remote desktop
                if (g_active_video_win->isFullScreen() && alt_down &&
                    (vk == VK_TAB || vk == VK_ESCAPE || vk == VK_SPACE)) {
                    g_active_canvas->SendHookedKey(vk, kbd->scanCode, ext, is_down);
                    return 1;
                }
            }
        }
    }
    return CallNextHookEx(g_win_kb_hook, nCode, wParam, lParam);
}

void InstallWinKeyboardHook(VideoWindow* win, VideoCanvasWidget* canvas) {
    g_active_video_win = win;
    g_active_canvas = canvas;
    g_win_left_held = g_win_right_held = false;
    g_ctrl_left_held = g_ctrl_right_held = false;
    g_alt_left_held = g_alt_right_held = false;
    g_shift_left_held = g_shift_right_held = false;
    if (!g_win_kb_hook) {
        g_win_kb_hook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, GetModuleHandleW(nullptr), 0);
    }
}

void UninstallWinKeyboardHook(VideoWindow* win) {
    if (g_active_video_win == win) {
        g_active_video_win = nullptr;
        g_active_canvas = nullptr;
        g_win_left_held = g_win_right_held = false;
        g_ctrl_left_held = g_ctrl_right_held = false;
        g_alt_left_held = g_alt_right_held = false;
        g_shift_left_held = g_shift_right_held = false;
    }
    if (!g_active_video_win && g_win_kb_hook) {
        UnhookWindowsHookEx(g_win_kb_hook);
        g_win_kb_hook = nullptr;
    }
}
#endif

uint32_t QtKeyToWinVk(const QKeyEvent* event, bool mac_key_map) {
#ifdef _WIN32
    uint32_t vk = event->nativeVirtualKey();
    if (vk != 0) return MapWinKeyIfSwapped(vk, mac_key_map);
#endif
    int k = event->key();
#ifdef __APPLE__
    // On macOS Qt maps physical Command -> Qt::Key_Control, physical Control -> Qt::Key_Meta.
    // When mac_key_map is ON (default): Command acts as Windows Ctrl (so Cmd+C/V works seamlessly!).
    // When mac_key_map is OFF: Command acts as Windows Win key, Control acts as Windows Ctrl.
    if (!mac_key_map) {
        if (k == Qt::Key_Control) return 0x5B; // VK_LWIN
        if (k == Qt::Key_Meta)    return 0x11; // VK_CONTROL
    }
#else
    (void)mac_key_map;
#endif
    const bool is_keypad = (event->modifiers() & Qt::KeypadModifier) != 0;
    if (is_keypad) {
        if (k >= Qt::Key_0 && k <= Qt::Key_9) return static_cast<uint32_t>(0x60 + (k - Qt::Key_0));
        switch (k) {
        case Qt::Key_Asterisk: return 0x6A;
        case Qt::Key_Plus:     return 0x6B;
        case Qt::Key_Minus:    return 0x6D;
        case Qt::Key_Period:   return 0x6E;
        case Qt::Key_Slash:    return 0x6F;
        default: break;
        }
    }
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

Qt::CursorShape MapStdCursor(uint8_t code) {
    switch (code) {
    case CURSOR_IBEAM:      return Qt::IBeamCursor;
    case CURSOR_HAND:       return Qt::PointingHandCursor;
    case CURSOR_WAIT:       return Qt::WaitCursor;
    case CURSOR_BUSY:       return Qt::BusyCursor;
    case CURSOR_CROSS:      return Qt::CrossCursor;
    case CURSOR_SIZE_HOR:   return Qt::SizeHorCursor;
    case CURSOR_SIZE_VER:   return Qt::SizeVerCursor;
    case CURSOR_SIZE_FDIAG: return Qt::SizeFDiagCursor;
    case CURSOR_SIZE_BDIAG: return Qt::SizeBDiagCursor;
    case CURSOR_SIZE_ALL:   return Qt::SizeAllCursor;
    case CURSOR_FORBIDDEN:  return Qt::ForbiddenCursor;
    default:                return Qt::ArrowCursor;
    }
}

QFrame* MakeDivider(QWidget* parent) {
    auto* line = new QFrame(parent);
    line->setFrameShape(QFrame::HLine);
    line->setFixedHeight(1);
    line->setStyleSheet("background-color:#EBEFF5; border:none;");
    return line;
}

void ApplyPopoverShadow(QWidget* w) {
    ApplySoftShadow(w, 34, 9, QColor(15, 23, 42, 46));
}

enum class TopIconKind {
    ControlSliders,
    Fullscreen,
    WinMin,
    WinMax,
    WinRestore,
    WinClose,
};

QIcon MakeTopBarIcon(TopIconKind kind, const QColor& color, int sz = 16) {
    const int dpr = 2;
    QPixmap pm(sz * dpr, sz * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    QPen pen(color, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    switch (kind) {
    case TopIconKind::ControlSliders: {
        // Crisp 2-capsule toggle console icon matching top toolbar "控制"
        p.drawRoundedRect(QRectF(1.5, 2.0, 13.0, 5.2), 2.6, 2.6);
        p.setBrush(color);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(5.0, 4.6), 1.5, 1.5);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(1.5, 9.0, 13.0, 5.2), 2.6, 2.6);
        p.setBrush(color);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(11.0, 11.6), 1.5, 1.5);
        break;
    }
    case TopIconKind::Fullscreen: {
        const qreal m = 2.5, e = sz - 2.5, l = 3.8;
        p.drawLine(QPointF(m, m + l), QPointF(m, m)); p.drawLine(QPointF(m, m), QPointF(m + l, m));
        p.drawLine(QPointF(e - l, m), QPointF(e, m)); p.drawLine(QPointF(e, m), QPointF(e, m + l));
        p.drawLine(QPointF(m, e - l), QPointF(m, e)); p.drawLine(QPointF(m, e), QPointF(m + l, e));
        p.drawLine(QPointF(e - l, e), QPointF(e, e)); p.drawLine(QPointF(e, e), QPointF(e, e - l));
        break;
    }
    case TopIconKind::WinMin: {
        const qreal y = sz * 0.52;
        p.drawLine(QPointF(3.0, y), QPointF(sz - 3.0, y));
        break;
    }
    case TopIconKind::WinMax: {
        p.drawRoundedRect(QRectF(3.0, 3.0, sz - 6.0, sz - 6.0), 1.5, 1.5);
        break;
    }
    case TopIconKind::WinRestore: {
        p.drawRoundedRect(QRectF(2.5, 4.5, sz - 7.5, sz - 7.5), 1.3, 1.3);
        QPainterPath back;
        back.moveTo(4.8, 4.5);
        back.lineTo(4.8, 2.5);
        back.lineTo(sz - 2.5, 2.5);
        back.lineTo(sz - 2.5, sz - 5.2);
        back.lineTo(sz - 5.0, sz - 5.2);
        p.drawPath(back);
        break;
    }
    case TopIconKind::WinClose: {
        const qreal m = 3.2;
        p.drawLine(QPointF(m, m), QPointF(sz - m, sz - m));
        p.drawLine(QPointF(sz - m, m), QPointF(m, sz - m));
        break;
    }
    }
    return QIcon(pm);
}

// Window close button whose vector X turns crisp white when hovered over #E81123 red
class HoverIconCloseBtn : public QPushButton {
public:
    explicit HoverIconCloseBtn(QWidget* parent = nullptr)
        : QPushButton(parent),
          normal_icon_(MakeTopBarIcon(TopIconKind::WinClose, QColor(0x3A, 0x43, 0x52), 14)),
          hover_icon_(MakeTopBarIcon(TopIconKind::WinClose, QColor(0xFF, 0xFF, 0xFF), 14)) {
        setProperty("class", "VideoWinCloseBtn");
        setFocusPolicy(Qt::NoFocus);
        setFixedSize(44, 38);
        setIcon(normal_icon_);
        setIconSize(QSize(14, 14));
    }

protected:
    void enterEvent(QEnterEvent* e) override {
        setIcon(hover_icon_);
        QPushButton::enterEvent(e);
    }
    void leaveEvent(QEvent* e) override {
        setIcon(normal_icon_);
        QPushButton::leaveEvent(e);
    }

private:
    QIcon normal_icon_;
    QIcon hover_icon_;
};

QString FormatParenthesisModel(const ScreenTabBarWidget::TabItem& t) {
    QString m = t.model_name.trimmed();
    if (!m.isEmpty()) return m;
    if (t.is_primary) return QStringLiteral("主屏");
    if (t.width > 0 && t.height > 0) return QStringLiteral("%1×%2").arg(t.width).arg(t.height);
    return QString();
}

} // namespace

// ======================= ScreenTabBarWidget =======================

ScreenTabBarWidget::ScreenTabBarWidget(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
    setFixedHeight(38);
    setStyleSheet("background:transparent;");

    TabItem def{};
    def.index = 0;
    def.is_primary = true;
    def.model_name = QStringLiteral("主屏");
    tabs_.append(def);

    hover_anim_ = new QVariantAnimation(this);
    hover_anim_->setDuration(135);
    hover_anim_->setEasingCurve(QEasingCurve::OutCubic);
    connect(hover_anim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        hover_alpha_ = v.toDouble();
        update();
    });
    RecomputeLayout();
}

void ScreenTabBarWidget::SetDisplays(const QList<TabItem>& tabs, int active_index, bool show_plus, bool virtual_active) {
    tabs_ = tabs;
    if (tabs_.isEmpty()) {
        TabItem def{};
        def.index = 0;
        def.is_primary = true;
        def.model_name = QStringLiteral("主屏");
        tabs_.append(def);
    }
    active_index_ = std::clamp(active_index, 0, static_cast<int>(tabs_.size()) - 1);
    show_plus_ = show_plus;
    virtual_active_ = virtual_active;
    RecomputeLayout();
    updateGeometry();
    update();
}

void ScreenTabBarWidget::SetActiveIndex(int active_index) {
    if (tabs_.isEmpty()) return;
    active_index_ = std::clamp(active_index, 0, static_cast<int>(tabs_.size()) - 1);
    update();
}

void ScreenTabBarWidget::SetMaxAvailableWidth(int max_w) {
    int clamped = std::max(140, max_w);
    if (clamped == max_avail_width_) return;
    max_avail_width_ = clamped;
    RecomputeLayout();
    updateGeometry();
    update();
}

void ScreenTabBarWidget::RecomputeLayout() {
    tab_widths_.clear();
    QFont titleFont = font();
    titleFont.setPixelSize(12);
    titleFont.setWeight(QFont::DemiBold);
    QFontMetrics titleFm(titleFont);

    QFont modelFont = font();
    modelFont.setPixelSize(11);
    modelFont.setWeight(QFont::Normal);
    QFontMetrics modelFm(modelFont);

    int total_desired = 0;
    for (int i = 0; i < tabs_.size(); ++i) {
        const auto& t = tabs_[i];
        QString titlePart = QStringLiteral("显示屏%1").arg(i + 1);
        QString modelRaw = FormatParenthesisModel(t);
        int text_w = titleFm.horizontalAdvance(titlePart);
        if (!modelRaw.isEmpty()) {
            text_w += std::min(110, modelFm.horizontalAdvance(QStringLiteral(" (%1)").arg(modelRaw)));
        }
        // Left pad(14) + icon(16) + gap(7) + text + right pad(14)
        int w = std::clamp(14 + 16 + 7 + text_w + 14, 108, 214);
        tab_widths_.append(w);
        total_desired += w;
    }

    int chrome_extra = 14 + (show_plus_ ? 34 : 0);
    int budget = std::max(120, max_avail_width_ - chrome_extra);
    if (total_desired > budget && !tab_widths_.isEmpty()) {
        double scale = static_cast<double>(budget) / static_cast<double>(total_desired);
        for (int i = 0; i < tab_widths_.size(); ++i) {
            tab_widths_[i] = std::max(54, static_cast<int>(std::floor(tab_widths_[i] * scale)));
        }
    }
    setFixedWidth(sizeHint().width());
}

QSize ScreenTabBarWidget::sizeHint() const {
    int total = 14; // left + right concave flare margin
    for (int w : tab_widths_) total += w;
    if (show_plus_) total += 34;
    return QSize(std::max(84, total), 38);
}

QRect ScreenTabBarWidget::TabRectAt(int idx) const {
    int x = 7;
    for (int i = 0; i < idx && i < tab_widths_.size(); ++i) {
        x += tab_widths_[i];
    }
    int w = (idx >= 0 && idx < tab_widths_.size()) ? tab_widths_[idx] : 0;
    return QRect(x, 0, w, height());
}

QRect ScreenTabBarWidget::PlusRect() const {
    if (!show_plus_) return QRect();
    int x = 7;
    for (int w : tab_widths_) x += w;
    return QRect(x + 4, 6, 28, height() - 12);
}

int ScreenTabBarWidget::HitTest(const QPoint& pos) const {
    for (int i = 0; i < tabs_.size(); ++i) {
        if (TabRectAt(i).contains(pos)) return i;
    }
    if (show_plus_ && PlusRect().contains(pos)) return -2;
    return -1;
}

void ScreenTabBarWidget::mouseMoveEvent(QMouseEvent* event) {
    int hit = HitTest(event->pos());
    if (hit != hover_hit_) {
        prev_hover_hit_ = hover_hit_;
        hover_hit_ = hit;
        if (hover_anim_) {
            hover_anim_->stop();
            hover_anim_->setStartValue(hit == -1 ? hover_alpha_ : 0.0);
            hover_anim_->setEndValue(hit == -1 ? 0.0 : 1.0);
            hover_anim_->start();
        }
        if (hit >= 0 && hit < tabs_.size()) {
            const auto& t = tabs_[hit];
            QString name = FormatParenthesisModel(t);
            if (name.isEmpty()) name = QStringLiteral("显示器");
            QString tip = (t.width > 0 && t.height > 0)
                ? QStringLiteral("显示屏 %1 (%2)%3 · %4×%5 @ (%6, %7)")
                      .arg(hit + 1).arg(name)
                      .arg(t.is_primary ? QStringLiteral(" · 主屏") : QString())
                      .arg(t.width).arg(t.height).arg(t.left).arg(t.top)
                : QStringLiteral("显示屏 %1 (%2)").arg(hit + 1).arg(name);
            setToolTip(tip);
        } else if (hit == -2) {
            setToolTip(virtual_active_
                ? QStringLiteral("点击关闭 macOS 虚拟扩展屏")
                : QStringLiteral("在 macOS 被控端新增一块 1920×1080 虚拟扩展屏"));
        } else {
            setToolTip(QString());
        }
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void ScreenTabBarWidget::leaveEvent(QEvent* event) {
    if (hover_hit_ != -1) {
        prev_hover_hit_ = hover_hit_;
        hover_hit_ = -1;
        if (hover_anim_) {
            hover_anim_->stop();
            hover_anim_->setStartValue(hover_alpha_);
            hover_anim_->setEndValue(0.0);
            hover_anim_->start();
        }
        update();
    }
    QWidget::leaveEvent(event);
}

void ScreenTabBarWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        int hit = HitTest(event->pos());
        if (hit >= 0 && hit < tabs_.size()) {
            active_index_ = hit;
            update();
            emit tabSelected(tabs_[hit].index, tabs_[hit].display_id);
        } else if (hit == -2) {
            emit virtualDisplayToggled(!virtual_active_);
        }
        if (hit != -1) {
            // An unhandled press would reach the title bar underneath and start dragging the whole window
            event->accept();
            return;
        }
    }
    QWidget::mousePressEvent(event);
}

void ScreenTabBarWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const int h = height();
    const qreal topY = 5.0;
    const qreal botY = static_cast<qreal>(h);
    const qreal topR = 9.0;
    const qreal flareR = 9.0;

    // 1. Hairline vertical dividers between inactive adjacent tabs (Chrome / screenshot style)
    p.setPen(QPen(QColor(0xC5, 0xCD, 0xD9), 1.0));
    for (int i = 0; i < tabs_.size() - 1; ++i) {
        if (i == active_index_ || (i + 1) == active_index_) continue;
        if (i == hover_hit_ || (i + 1) == hover_hit_) continue;
        QRect r = TabRectAt(i);
        p.drawLine(r.right(), 12, r.right(), h - 12);
    }
    if (show_plus_ && !tabs_.isEmpty() && active_index_ != tabs_.size() - 1 && hover_hit_ != tabs_.size() - 1) {
        QRect lastR = TabRectAt(tabs_.size() - 1);
        p.drawLine(lastR.right() + 1, 12, lastR.right() + 1, h - 12);
    }

    // 2. Draw each screen tab
    QFont titleFont = font();
    titleFont.setPixelSize(12);
    QFont modelFont = font();
    modelFont.setPixelSize(11);
    modelFont.setWeight(QFont::Normal);

    for (int i = 0; i < tabs_.size(); ++i) {
        const auto& t = tabs_[i];
        QRect r = TabRectAt(i);
        bool active = (i == active_index_);
        bool hovered = (i == hover_hit_);

        if (active) {
            // Pure white Chrome-style active tab with rounded top corners & smooth concave bottom flares
            // reaching all the way to y = height() so it seamlessly merges over the bar hairline!
            qreal x1 = r.left() + 1.0;
            qreal x2 = r.right() - 1.0;

            QPainterPath path;
            path.moveTo(x1 - flareR, botY);
            path.quadTo(x1, botY, x1, botY - flareR);
            path.lineTo(x1, topY + topR);
            path.quadTo(x1, topY, x1 + topR, topY);
            path.lineTo(x2 - topR, topY);
            path.quadTo(x2, topY, x2, topY + topR);
            path.lineTo(x2, botY - flareR);
            path.quadTo(x2, botY, x2 + flareR, botY);
            path.closeSubpath();

            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 255, 255));
            p.drawPath(path);

            // Crisp ultra-subtle top/side outline on the white tab
            QPainterPath edge;
            edge.moveTo(x1 - flareR + 0.5, botY - 0.5);
            edge.quadTo(x1, botY - 0.5, x1, botY - flareR);
            edge.lineTo(x1, topY + topR);
            edge.quadTo(x1, topY + 0.5, x1 + topR, topY + 0.5);
            edge.lineTo(x2 - topR, topY + 0.5);
            edge.quadTo(x2, topY + 0.5, x2, topY + topR);
            edge.lineTo(x2, botY - flareR);
            edge.quadTo(x2, botY - 0.5, x2 + flareR - 0.5, botY - 0.5);
            p.setPen(QPen(QColor(208, 215, 226, 175), 0.9));
            p.setBrush(Qt::NoBrush);
            p.drawPath(edge);
        } else if (hovered || (hover_hit_ == -1 && prev_hover_hit_ == i && hover_alpha_ > 0.02)) {
            int alpha = static_cast<int>(150.0 * hover_alpha_);
            if (alpha > 2) {
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(255, 255, 255, alpha));
                p.drawRoundedRect(r.adjusted(4, 6, -4, -6), 7.0, 7.0);
            }
        }

        // Content center Y (visually centered inside active tab y=5..38 -> center ~21.5)
        const qreal cy = active ? (topY + (botY - topY) * 0.5) : (h * 0.5);
        const QColor fg = active ? QColor(0x1D, 0x23, 0x2E) : QColor(0x45, 0x4F, 0x5E);
        const QColor muted = active ? QColor(0x6B, 0x74, 0x85) : QColor(0x78, 0x82, 0x94);

        // Crisp monitor outline icon with integrated bottom bezel bar (matches reference screenshot!)
        const bool portrait = (t.height > t.width && t.width > 0);
        const qreal iconW = portrait ? 11.0 : 16.0;
        const qreal iconH = portrait ? 15.0 : 12.0;
        const bool compactIconOnly = (r.width() < 70);
        const qreal ix = compactIconOnly
            ? (r.left() + (r.width() - iconW) * 0.5)
            : (r.left() + 13.0 + (16.0 - iconW) * 0.5);
        const qreal iy = cy - iconH * 0.5;

        p.setPen(QPen(fg, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(ix, iy, iconW, iconH), 2.1, 2.1);
        // Integrated thick bottom bezel strip inside the monitor frame
        p.setPen(Qt::NoPen);
        p.setBrush(fg);
        p.drawRoundedRect(QRectF(ix + 1.0, iy + iconH - 2.4, iconW - 2.0, 2.0), 0.7, 0.7);

        if (compactIconOnly) continue;

        // Two-tone label: "显示屏1" (primary dark) + " (Built-in Retina)" (softer muted gray in parentheses!)
        const int textLeft = r.left() + 35;
        const int textAvail = r.right() - 12 - textLeft;
        if (textAvail <= 12) continue;

        titleFont.setWeight(active ? QFont::DemiBold : QFont::Medium);
        QFontMetrics titleFm(titleFont);
        QFontMetrics modelFm(modelFont);

        QString titlePart = (textAvail < 50)
            ? QString::number(i + 1)
            : QStringLiteral("显示屏%1").arg(i + 1);
        int titleW = titleFm.horizontalAdvance(titlePart);
        const int textTop = static_cast<int>(std::round(cy - 11.0));
        const int textH = 22;

        p.setFont(titleFont);
        p.setPen(fg);
        if (titleW >= textAvail) {
            QString elidedTitle = titleFm.elidedText(titlePart, Qt::ElideRight, textAvail);
            p.drawText(QRect(textLeft, textTop, textAvail, textH), Qt::AlignVCenter | Qt::AlignLeft, elidedTitle);
            continue;
        }
        p.drawText(QRect(textLeft, textTop, titleW + 2, textH), Qt::AlignVCenter | Qt::AlignLeft, titlePart);

        QString modelRaw = FormatParenthesisModel(t);
        int remW = textAvail - titleW;
        if (!modelRaw.isEmpty() && remW >= 26) {
            // Preserve closing parenthesis cleanly when eliding long model names: " (Built-in R…)"
            int parensOverhead = modelFm.horizontalAdvance(QStringLiteral(" ()"));
            int innerBudget = remW - parensOverhead;
            if (innerBudget >= 10) {
                QString elidedInner = modelFm.elidedText(modelRaw, Qt::ElideRight, innerBudget);
                QString parenText = QStringLiteral(" (%1)").arg(elidedInner);
                p.setFont(modelFont);
                p.setPen(muted);
                p.drawText(QRect(textLeft + titleW, textTop, remW, textH),
                           Qt::AlignVCenter | Qt::AlignLeft, parenText);
            }
        }
    }

    // 3. Draw "+" (or "−") virtual screen button
    if (show_plus_) {
        QRect pr = PlusRect();
        if (hover_hit_ == -2) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(215, 222, 234, 210));
            p.drawRoundedRect(pr, 6.0, 6.0);
        }
        QColor pc = (hover_hit_ == -2) ? QColor(0x1D, 0x63, 0xDB) : QColor(0x3D, 0x46, 0x55);
        p.setPen(QPen(pc, 1.65, Qt::SolidLine, Qt::RoundCap));
        QPointF c = pr.center();
        p.drawLine(QPointF(c.x() - 4.8, c.y()), QPointF(c.x() + 4.8, c.y()));
        if (!virtual_active_) {
            p.drawLine(QPointF(c.x(), c.y() - 4.8), QPointF(c.x(), c.y() + 4.8));
        }
    }
}

// ======================= SignalBarsWidget =======================

SignalBarsWidget::SignalBarsWidget(QWidget* parent) : QWidget(parent) {
    setFixedSize(18, 16);
    setStyleSheet("background:transparent;");
    setCursor(Qt::PointingHandCursor);
}

void SignalBarsWidget::mousePressEvent(QMouseEvent* event) {
    emit clicked();
    QWidget::mousePressEvent(event);
}

void SignalBarsWidget::SetRttMs(double rtt_ms, bool connected) {
    if (!connected) {
        bars_ = 0;
        active_color_ = QColor(156, 163, 175);
    } else if (rtt_ms < 30.0) {
        bars_ = 4;
        active_color_ = QColor(0, 181, 120); // Crisp emerald green matching toolbar badge
    } else if (rtt_ms < 70.0) {
        bars_ = 3;
        active_color_ = QColor(34, 197, 94);
    } else if (rtt_ms < 140.0) {
        bars_ = 2;
        active_color_ = QColor(245, 158, 11); // Amber
    } else {
        bars_ = 1;
        active_color_ = QColor(239, 68, 68);  // Red
    }
    update();
}

void SignalBarsWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const int heights[4] = {4, 7, 10, 13};
    const int w = 3;
    const int gap = 2;
    for (int i = 0; i < 4; ++i) {
        int x = i * (w + gap);
        int h = heights[i];
        int y = height() - h - 1;
        p.setPen(Qt::NoPen);
        p.setBrush(i < bars_ ? active_color_ : QColor(209, 213, 219));
        p.drawRoundedRect(x, y, w, h, 1.0, 1.0);
    }
}

// ======================= VideoCanvasWidget =======================

VideoCanvasWidget::VideoCanvasWidget(RemoteViewer* viewer, QWidget* parent)
    : QWidget(parent), viewer_(viewer)
{
    move_timer_.setSingleShot(true);
    move_timer_.setTimerType(Qt::PreciseTimer);
    connect(&move_timer_, &QTimer::timeout, this, &VideoCanvasWidget::FlushMouseMove);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setCursor(Qt::ArrowCursor); // Default: 0ms native OS hardware cursor
}

void VideoCanvasWidget::SetLocalCursorEnabled(bool enabled) {
    local_cursor_enabled_ = enabled;
    setCursor(enabled ? Qt::ArrowCursor : Qt::BlankCursor);
}

void VideoCanvasWidget::ApplyRemoteCursorShape(const CursorShapePayload& cp) {
    if (!local_cursor_enabled_) {
        setCursor(Qt::BlankCursor);
        return;
    }
    if (cp.visible == 0) {
        setCursor(Qt::BlankCursor);
    } else {
        setCursor(MapStdCursor(cp.std_shape));
    }
}

void VideoCanvasWidget::UpdateFrame(const QImage& img) {
    {
        QMutexLocker lk(&frame_mtx_);
        frame_ = img;
    }
    update();
}

void VideoCanvasWidget::SetStatusText(const QString& text) {
    {
        QMutexLocker lk(&frame_mtx_);
        if (status_text_ == text) return;
        status_text_ = text;
    }
    update();
}

void VideoCanvasWidget::SetNotice(const QString& text) {
    if (notice_ == text) return; // GUI thread only
    notice_ = text;
    update();
}

void VideoCanvasWidget::ClearNotice(const QString& text) {
    if (notice_ == text) SetNotice(QString()); // unless another one has taken its place
}

void VideoCanvasWidget::UpdateFrameFromRaw(const uint8_t* bgra, uint32_t width, uint32_t height) {
    if (!bgra || width == 0 || height == 0) return;
    // Fill a spare buffer nobody is painting from, then swap it in: only the swap needs the lock
    QImage& next = back_[0].isDetached() || back_[0].isNull() ? back_[0] : back_[1];
    if (next.width() != static_cast<int>(width) || next.height() != static_cast<int>(height) ||
        next.format() != QImage::Format_RGB32) {
        next = QImage(static_cast<int>(width), static_cast<int>(height), QImage::Format_RGB32);
    }
    std::memcpy(next.bits(), bgra, static_cast<size_t>(width) * height * 4);
    {
        QMutexLocker lk(&frame_mtx_);
        frame_.swap(next);
    }
    // Coalesce UI repaints: never pile up stale frames in Qt's event queue!
    if (!paint_pending_.exchange(true)) {
        QMetaObject::invokeMethod(this, [this]() {
            paint_pending_.store(false);
            update();
        }, Qt::QueuedConnection);
    }
}

QImage VideoCanvasWidget::SnapshotFrame() const {
    QMutexLocker lk(&frame_mtx_);
    return frame_.isNull() ? QImage() : frame_.copy();
}

// The pixels of the window that lie completely inside the canvas. At 125 % it can start and end in the middle of one:
// a picture made half a pixel too large would have to be scaled again, which blurs all of it.
QRect VideoCanvasWidget::WholePixels() const {
    const double dpr = devicePixelRatioF();
    const QPointF o = QPointF(mapTo(window(), QPoint(0, 0))) * dpr;
    const int x = static_cast<int>(std::ceil(o.x() - 0.01)), y = static_cast<int>(std::ceil(o.y() - 0.01));
    return QRect(x, y, static_cast<int>(std::floor(o.x() + width() * dpr + 0.01)) - x, static_cast<int>(std::floor(o.y() + height() * dpr + 0.01)) - y);
}

QRectF VideoCanvasWidget::ComputeDrawRect() const {
    if (frame_.isNull() || frame_.width() == 0 || frame_.height() == 0) {
        return rect();
    }
    const double aspect = static_cast<double>(frame_.width()) / frame_.height();
    double draw_w = width();
    double draw_h = draw_w / aspect;
    if (draw_h > height()) {
        draw_h = height();
        draw_w = draw_h * aspect;
    }
    // Made for this area, give or take the few pixels encoders round to: pixel for pixel it is sharpest
    const double dpr = devicePixelRatioF();
    const QRect px = WholePixels();
    const bool exact = std::abs(draw_w * dpr - frame_.width()) <= 17 && std::abs(draw_h * dpr - frame_.height()) <= 17 &&
                       frame_.width() <= px.width() && frame_.height() <= px.height();
    if (!exact) return QRectF((width() - draw_w) * 0.5, (height() - draw_h) * 0.5, draw_w, draw_h);
    const QPointF origin = mapTo(window(), QPoint(0, 0));
    return QRectF((px.left() + (px.width() - frame_.width()) / 2) / dpr - origin.x(),
                  (px.top() + (px.height() - frame_.height()) / 2) / dpr - origin.y(), frame_.width() / dpr, frame_.height() / dpr);
}

void VideoCanvasWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), Qt::black);
    if (viewer_) {
        const QSize px = WholePixels().size();
        viewer_->SetViewSize(static_cast<uint32_t>(px.width()), static_cast<uint32_t>(px.height()));
    }

    QImage local;
    {
        QMutexLocker lk(&frame_mtx_);
        local = frame_;
    }

    if (local.isNull()) {
        p.setPen(QColor(156, 168, 186));
        QFont f = p.font();
        f.setPointSize(13);
        p.setFont(f);
        QString msg;
        {
            QMutexLocker lk(&frame_mtx_);
            msg = status_text_;
        }
        p.drawText(rect().adjusted(40, 20, -40, -20), Qt::AlignCenter | Qt::TextWordWrap, msg);
        return;
    }

    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    QRectF target = ComputeDrawRect();
    p.drawImage(target, local);

    if (!notice_.isEmpty()) {
        QFont f = p.font();
        f.setPixelSize(14);
        p.setFont(f);
        const int w = std::min(width() - 40, p.fontMetrics().horizontalAdvance(notice_) + 40);
        QRectF pill((width() - w) / 2.0, 24, w, 36);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 185));
        p.drawRoundedRect(pill, 8, 8);
        p.setPen(Qt::white);
        p.drawText(pill, Qt::AlignCenter, notice_);
    }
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
    pending_move_ = ev;
    move_pending_ = true;
    constexpr qint64 kIntervalMs = 7;
    const qint64 since = move_clock_.isValid() ? move_clock_.elapsed() : kIntervalMs;
    if (since >= kIntervalMs) FlushMouseMove();
    else if (!move_timer_.isActive()) move_timer_.start(static_cast<int>(kIntervalMs - since));
}

void VideoCanvasWidget::FlushMouseMove() {
    move_timer_.stop();
    if (!move_pending_ || !viewer_) return;
    move_pending_ = false;
    move_clock_.start();
    viewer_->SendInputEvent(pending_move_, false);
}

void VideoCanvasWidget::mousePressEvent(QMouseEvent* event) {
    emit canvasClicked();
    setFocus();
    if (!input_enabled_ || !viewer_) return;
    FlushMouseMove(); // keeps the order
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
    FlushMouseMove(); // keeps the order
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
    FlushMouseMove(); // keeps the order
    InputEventPayload ev{};
    ev.event_type = INPUT_MOUSE_WHEEL;
    ev.wheel_delta = static_cast<int16_t>(event->angleDelta().y());
    viewer_->SendInputEvent(ev, false);
}

void VideoCanvasWidget::SendHookedKey(uint32_t vk, uint32_t scan_code, bool extended, bool down) {
    if (!input_enabled_ || !viewer_ || vk == 0) return;
#ifdef _WIN32
    vk = MapWinKeyIfSwapped(vk, mac_key_map_);
#endif
    InputEventPayload ev{};
    ev.event_type = down ? INPUT_KEY_DOWN : INPUT_KEY_UP;
    ev.vk_code = vk;
    ev.scan_code = scan_code;
    ev.flags = extended ? 0x01u : 0u;
    viewer_->SendInputEvent(ev, true);
}

void VideoCanvasWidget::ReleaseGrabbedModifiers() {
#ifdef _WIN32
    if (g_win_left_held) {
        g_win_left_held = false;
        SendHookedKey(VK_LWIN, 0, true, false);
    }
    if (g_win_right_held) {
        g_win_right_held = false;
        SendHookedKey(VK_RWIN, 0, true, false);
    }
    if (g_ctrl_left_held) {
        g_ctrl_left_held = false;
        SendHookedKey(VK_LCONTROL, 0, false, false);
    }
    if (g_ctrl_right_held) {
        g_ctrl_right_held = false;
        SendHookedKey(VK_RCONTROL, 0, true, false);
    }
    if (g_alt_left_held) {
        g_alt_left_held = false;
        SendHookedKey(VK_LMENU, 0, false, false);
    }
    if (g_alt_right_held) {
        g_alt_right_held = false;
        SendHookedKey(VK_RMENU, 0, true, false);
    }
    if (g_shift_left_held) {
        g_shift_left_held = false;
        SendHookedKey(VK_LSHIFT, 0, false, false);
    }
    if (g_shift_right_held) {
        g_shift_right_held = false;
        SendHookedKey(VK_RSHIFT, 0, false, false);
    }
#endif
}

void VideoCanvasWidget::keyPressEvent(QKeyEvent* event) {
    if (!input_enabled_ || !viewer_) return;
    InputEventPayload ev{};
    ev.event_type = INPUT_KEY_DOWN;
    ev.vk_code = QtKeyToWinVk(event, mac_key_map_);
#ifdef _WIN32
    if (ev.vk_code == 0xE5) return; // Ignore Windows IME VK_PROCESSKEY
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
    ev.vk_code = QtKeyToWinVk(event, mac_key_map_);
#ifdef _WIN32
    if (ev.vk_code == 0xE5) return;
    ev.scan_code = event->nativeScanCode();
#endif
    if (ev.vk_code != 0) {
        viewer_->SendInputEvent(ev, true);
    }
}

// ======================= HostUpdateOverlay =======================

class HostUpdateOverlay : public QWidget {
public:
    HostUpdateOverlay(bool updating, QWidget* parent) : QWidget(parent), updating_(updating) {
        setObjectName("HostUpdateOverlay");
        setCursor(Qt::ArrowCursor);
        auto button = [this](const QString& text, const char* style) {
            auto* b = new QPushButton(text, this);
            b->setCursor(Qt::PointingHandCursor);
            b->setFocusPolicy(Qt::NoFocus);
            b->setFixedSize(120, 36);
            b->setStyleSheet(QString::fromLatin1(style));
            return b;
        };
        retry = button(QStringLiteral("重试"),
            "QPushButton{background:#2F6BFF;color:#FFFFFF;border:none;border-radius:8px;font-size:14px;padding:0;}"
            "QPushButton:hover{background:#4A7FFF;}");
        leave = button(QStringLiteral("断开连接"),
            "QPushButton{background:rgba(255,255,255,30);color:#FFFFFF;border:none;border-radius:8px;font-size:14px;padding:0;}"
            "QPushButton:hover{background:rgba(255,255,255,55);}");
        QObject::connect(&spin_, &QTimer::timeout, this, [this]() { update(); });
        spin_.setInterval(33);
        Wait();
    }

    void Wait() {
        failed_ = false;
        clock_.start();
        spin_.start();
        retry->hide();
        Place();
        update();
    }

    void Fail(const QString& why) {
        failed_ = true;
        why_ = why;
        spin_.stop();
        retry->show();
        Place();
        update();
    }

    QPushButton* retry = nullptr;
    QPushButton* leave = nullptr;

protected:
    void resizeEvent(QResizeEvent*) override { Place(); }

    // Nothing may reach the canvas below
    void mousePressEvent(QMouseEvent* e) override { e->accept(); }
    void mouseReleaseEvent(QMouseEvent* e) override { e->accept(); }
    void mouseMoveEvent(QMouseEvent* e) override { e->accept(); }
    void wheelEvent(QWheelEvent* e) override { e->accept(); }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), QColor(14, 18, 27, 225));
        const QPointF c(width() / 2.0, height() / 2.0 - 70);
        const QRectF ring(c.x() - 24, c.y() - 24, 48, 48);
        p.setPen(QPen(QColor(255, 255, 255, 40), 4));
        p.drawEllipse(ring);
        if (failed_) {
            p.setPen(QPen(QColor(0xF5, 0xA5, 0x24), 4, Qt::SolidLine, Qt::RoundCap));
            p.drawEllipse(ring);
            p.drawLine(QPointF(c.x(), c.y() - 11), QPointF(c.x(), c.y() + 3));
            p.drawPoint(QPointF(c.x(), c.y() + 12));
        } else {
            p.setPen(QPen(QColor(0x5B, 0x8D, 0xFF), 4, Qt::SolidLine, Qt::RoundCap));
            p.drawArc(ring, static_cast<int>(-(clock_.elapsed() % 1000) * 360 * 16 / 1000), 100 * 16);
        }
        QFont f = p.font();
        f.setPixelSize(20);
        f.setBold(true);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(20, c.y() + 44, width() - 40, 30), Qt::AlignCenter,
                   failed_ ? QStringLiteral("未能自动重新连接")
                           : updating_ ? QStringLiteral("远端正在更新") : QStringLiteral("远端已离线"));
        f.setPixelSize(14);
        f.setBold(false);
        p.setFont(f);
        p.setPen(QColor(190, 199, 214));
        p.drawText(QRectF(20, c.y() + 80, width() - 40, 24), Qt::AlignCenter,
                   failed_ ? why_
                           : (updating_ ? QStringLiteral("更新完成后会自动重新连接，已等待 %1 秒")
                                        : QStringLiteral("可能正在更新或重启，上线后会自动重新连接，已等待 %1 秒"))
                                 .arg(clock_.elapsed() / 1000));
    }

private:
    void Place() {
        const int y = height() / 2 + 58;
        const bool both = !retry->isHidden();
        const int w = both ? 120 * 2 + 12 : 120;
        int x = (width() - w) / 2;
        if (both) {
            retry->move(x, y);
            x += 132;
        }
        leave->move(x, y);
    }

    QTimer spin_;
    QElapsedTimer clock_;
    QString why_;
    bool updating_ = true;
    bool failed_ = false;
};

// ======================= VideoWindow =======================

VideoWindow::VideoWindow(const QString& session_id, const QString& target_id,
                         const QString& target_alias,
                         const QString& local_pub_ip,
                         UdpP2PTransport* transport, const PeerCandidates& peer,
                         int init_bitrate_kbps, int init_fps, bool auto_clipboard,
                         bool view_only,
                         QWidget* parent)
    : QMainWindow(parent),
      session_id_(session_id),
      target_id_(target_id),
      target_alias_(target_alias),
      local_pub_ip_(local_pub_ip),
      remote_pub_ip_(QString::fromStdString(peer.pub_ip)),
      cur_bitrate_kbps_(init_bitrate_kbps),
      cur_fps_(init_fps),
      cur_codec_(CODEC_H264),
      auto_clipboard_(auto_clipboard),
      view_only_(view_only)
{
    {
        QSettings st("OpenRemote", "OpenRemote");
        int def_codec = RemoteViewer::IsHevcSupported() ? static_cast<int>(CODEC_H265) : static_cast<int>(CODEC_H264);
        int pref = st.value("prefer_codec", def_codec).toInt();
        if (pref == static_cast<int>(CODEC_H265) && RemoteViewer::IsHevcSupported()) {
            cur_codec_ = CODEC_H265;
        } else {
            cur_codec_ = CODEC_H264;
        }
        picture_aspect_ = st.value("picture_aspect/" + target_id_, 0.0).toDouble();
        audio_on_ = st.value("audio_play", true).toBool();
        audio_volume_ = std::clamp(st.value("audio_volume", 100).toInt(), 0, 100);
        audio_mute_host_ = st.value("audio_mute_host", false).toBool();
    }
    QString title = target_alias_.isEmpty()
        ? QStringLiteral("OpenRemote - 设备 %1").arg(target_id_)
        : QStringLiteral("OpenRemote - %1 (%2)").arg(target_alias_, target_id_);
    if (view_only_) title += QStringLiteral(" [观看模式]");
    setWindowTitle(title);
    setWindowIcon(CreateAppIcon());
    // Frameless Chrome-tab window: no OS titlebar or statusbar!
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowMinMaxButtonsHint | Qt::WindowSystemMenuHint);
    resize(1360, 840);
    session_clock_.start();

    // IMPORTANT: Use scoped objectName #VideoShell (NEVER selector-less setStyleSheet!)
    // so the dark canvas backdrop NEVER cascades into the light top bar or white popovers!
    auto* shell = new QWidget(this);
    shell->setObjectName("VideoShell");
    auto* shell_lay = new QVBoxLayout(shell);
    shell_lay->setContentsMargins(0, 0, 0, 0);
    shell_lay->setSpacing(0);

    canvas_ = new VideoCanvasWidget(&viewer_, shell);
    canvas_->SetInputEnabled(!view_only_);

    BuildFloatingTopBar();
    shell_lay->addWidget(hub_bar_);
    shell_lay->addWidget(canvas_, 1);
    setCentralWidget(shell);

    size_grip_ = new QSizeGrip(canvas_);
    size_grip_->setFixedSize(16, 16);
    size_grip_->setStyleSheet("background:transparent;");

    bar_handle_ = new BarHandle(canvas_);
    bar_handle_->hide();
    connect(bar_handle_, &QPushButton::clicked, this, [this]() { ShowFloatingBar(true); });
    bar_timer_.setInterval(150);
    connect(&bar_timer_, &QTimer::timeout, this, [this]() {
        const bool used = hub_bar_->rect().adjusted(0, 0, 0, 10).contains(hub_bar_->mapFromGlobal(QCursor::pos())) ||
                          (cc_panel_ && cc_panel_->isVisible()) || (latency_popover_ && latency_popover_->isVisible()) ||
                          (QGuiApplication::mouseButtons() & Qt::LeftButton);
        bar_away_ticks_ = used ? 0 : bar_away_ticks_ + 1;
        if (bar_away_ticks_ >= 4) ShowFloatingBar(false);
    });

    BuildLatencyPopover();
    BuildControlCenterPanel();
    shell_lay->activate();
    ShapeWindow();
    RepositionOverlays();
    ApplyNativeWindowChrome(this);
    AnimateWindowReveal(this);

    // Clicking canvas dismisses both popovers automatically
    connect(canvas_, &VideoCanvasWidget::canvasClicked, this, [this]() {
        if (latency_popover_ && latency_popover_->isVisible()) latency_popover_->hide();
        if (cc_panel_ && cc_panel_->isVisible()) cc_panel_->hide();
    });

#ifdef _WIN32
    InstallWinKeyboardHook(this, canvas_);
#endif

    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, &VideoWindow::onLocalClipboardChanged);

    viewer_.SetHostStatusCallback([this](const HostStatusPayload& hs) {
        QMetaObject::invokeMethod(this, [this, hs]() { ApplyHostStatus(hs); }, Qt::QueuedConnection);
    });
    viewer_.SetHostUpdateCallback([this](const HostUpdatePayload& hu) {
        QMetaObject::invokeMethod(this, [this, hu]() { ApplyHostUpdate(hu); }, Qt::QueuedConnection);
    });
    ApplyAudio(false);
    viewer_.Start(
        transport, peer,
        [this](const uint8_t* bgra, uint32_t w, uint32_t h) {
            if (canvas_) canvas_->UpdateFrameFromRaw(bgra, w, h);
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
                    tile_privacy_btn_->setText(enabled ? QStringLiteral("🛡 隐私屏 (开)") : QStringLiteral("🛡 隐私屏"));
                }
            }, Qt::QueuedConnection);
        },
        [this](const CursorShapePayload& cp) {
            QMetaObject::invokeMethod(this, [this, cp]() {
                if (canvas_) canvas_->ApplyRemoteCursorShape(cp);
            }, Qt::QueuedConnection);
        },
        [this](const StreamMetaPayload& sm) {
            QMetaObject::invokeMethod(this, [this, sm]() {
                stream_meta_ = sm;
                has_stream_meta_ = true;
                const QString theirs = QString::fromUtf8(sm.host_version, static_cast<qsizetype>(strnlen(sm.host_version, sizeof(sm.host_version))));
                const int build = theirs.section('.', 2, 2).toInt();
                if (!old_host_told_ && build > 0 && build < kOpenRemoteBuildNumber) {
                    ShowHint(QStringLiteral("远端的 OpenRemote 是旧版本 v%1，更新到 v%2 后画面更清晰流畅").arg(theirs, QString::fromLatin1(kOpenRemoteVersion)), 8000);
                }
                old_host_told_ = true;
            }, Qt::QueuedConnection);
        },
        [this](const std::vector<uint8_t>& jpeg_bytes) {
            QMetaObject::invokeMethod(this, [this, jpeg = QByteArray(reinterpret_cast<const char*>(jpeg_bytes.data()), static_cast<qsizetype>(jpeg_bytes.size()))]() {
                emit coverCaptured(target_id_, jpeg);
            }, Qt::QueuedConnection);
        });

    viewer_.SetServiceCallback(
        [this](uint8_t svc_id, uint8_t op, uint32_t stream_id, Bytes data) {
            QByteArray payload(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size()));
            QMetaObject::invokeMethod(this, [this, svc_id, op, stream_id, payload]() {
                if (svc_id == SVC_FS && fs_dialog_) {
                    fs_dialog_->HandleServiceMessage(op, stream_id, payload);
                } else if (svc_id == SVC_TERM && term_dialog_) {
                    term_dialog_->HandleServiceMessage(op, stream_id, payload);
                } else if (svc_id == SVC_TUNNEL && tunnel_dialog_) {
                    tunnel_dialog_->HandleServiceMessage(op, stream_id, payload);
                } else if (svc_id == SVC_LAUNCH && op == LAUNCH_ACK) {
                    bool ok = payload.startsWith("1");
                    int colon = payload.indexOf(':');
                    QString msg = (colon >= 0) ? QString::fromUtf8(payload.mid(colon + 1)) : QString::fromUtf8(payload);
                    emit launchResult(ok, msg);
                } else if (svc_id == SVC_CLIPBOARD && op == CLIP_TOO_LONG && auto_clipboard_) {
                    ShowHint(QStringLiteral("远端复制的文字太长（超过 4 MB），没有同步过来"), 5000);
                }
            }, Qt::QueuedConnection);
        });

    stats_timer_.setInterval(500);
    connect(&stats_timer_, &QTimer::timeout, this, &VideoWindow::onStatsTick);
    stats_timer_.start();
}

VideoWindow::~VideoWindow() {
#ifdef _WIN32
    UninstallWinKeyboardHook(this);
#endif
    stats_timer_.stop();
    viewer_.Stop();
}

void VideoWindow::BuildFloatingTopBar() {
    hub_bar_ = new VideoChromeTopBar(this);
    auto* hb = new QHBoxLayout(hub_bar_);
    // Flush top & bottom (0px) so active white Chrome tab merges cleanly into the bottom edge
    // and right-side window buttons fill the full 38px bar height!
    hb->setContentsMargins(6, 0, 0, 0);
    hb->setSpacing(0);

    // Chrome-style browser screen tab bar: monitor icon + "显示屏1 (型号)" + "+" button
    screen_tab_bar_ = new ScreenTabBarWidget(hub_bar_);
    connect(screen_tab_bar_, &ScreenTabBarWidget::tabSelected, this, [this](uint8_t idx, uint32_t did) {
        pending_switch_idx_ = static_cast<int>(idx);
        pending_switch_id_ = did;
        pending_switch_ms_ = session_clock_.elapsed();
        if (display_btn_layout_) {
            for (int j = 0; j < display_btn_layout_->count(); ++j) {
                if (auto* b = qobject_cast<QPushButton*>(display_btn_layout_->itemAt(j)->widget())) {
                    if (b->isCheckable()) b->setChecked(j == static_cast<int>(idx));
                }
            }
        }
        Logf("UI", "User clicked browser display tab %u (idx=%u id=%u)", idx + 1, idx, did);
        viewer_.SwitchDisplay(idx, did, !view_only_);
        if (canvas_) canvas_->setFocus();
    });
    connect(screen_tab_bar_, &ScreenTabBarWidget::virtualDisplayToggled, this, [this](bool want) {
        viewer_.SetVirtualDisplay(want, 1920, 1080);
        if (canvas_) canvas_->setFocus();
    });
    hb->addWidget(screen_tab_bar_, 0, Qt::AlignBottom);

    // Flexible empty Chrome-tab-strip drag area
    hb->addStretch(1);

    // Right-side controls wrapper (signal badge + timer + 控制 + fullscreen + crisp vector window controls)
    auto* right_wrap = new QWidget(hub_bar_);
    right_wrap->setStyleSheet("background:transparent;");
    right_wrap->setFixedHeight(38);
    auto* rb = new QHBoxLayout(right_wrap);
    rb->setContentsMargins(6, 0, 0, 0);
    rb->setSpacing(4);

    // Signal strength badge + live session duration (matches screenshot: rounded gray signal badge + 00:09:23)
    sig_pill_ = new QFrame(right_wrap);
    sig_pill_->setObjectName("SignalTimerPill");
    sig_pill_->setFixedHeight(28);
    auto* sig_lay = new QHBoxLayout(sig_pill_);
    sig_lay->setContentsMargins(3, 3, 8, 3);
    sig_lay->setSpacing(7);

    auto* sig_badge = new QFrame(sig_pill_);
    sig_badge->setObjectName("SignalBadge");
    sig_badge->setFixedSize(26, 22);
    auto* badge_lay = new QHBoxLayout(sig_badge);
    badge_lay->setContentsMargins(4, 3, 4, 3);
    top_signal_bars_ = new SignalBarsWidget(sig_badge);
    connect(top_signal_bars_, &SignalBarsWidget::clicked, this, &VideoWindow::onToggleLatencyPopover);
    badge_lay->addWidget(top_signal_bars_, 0, Qt::AlignCenter);
    sig_lay->addWidget(sig_badge);

    signal_capsule_btn_ = new QPushButton(QStringLiteral("00:00:00"), sig_pill_);
    signal_capsule_btn_->setFocusPolicy(Qt::NoFocus);
    signal_capsule_btn_->setStyleSheet(
        "QPushButton { background:transparent; color:#5B6472; border:none; padding:0px; "
        "font-family:'Segoe UI','Microsoft YaHei UI','PingFang SC',sans-serif; font-size:12px; font-weight:500; }");
    signal_capsule_btn_->setCursor(Qt::PointingHandCursor);
    signal_capsule_btn_->setToolTip(QStringLiteral("点击查看网络延时与编解码详情"));
    connect(signal_capsule_btn_, &QPushButton::clicked, this, &VideoWindow::onToggleLatencyPopover);
    sig_lay->addWidget(signal_capsule_btn_);
    rb->addWidget(sig_pill_, 0, Qt::AlignVCenter);

    // Control Center trigger button with crisp 2-capsule vector icon (matches screenshot "控制")
    hub_cc_btn_ = new QPushButton(QStringLiteral(" 控制"), right_wrap);
    hub_cc_btn_->setProperty("class", "HubBtn");
    hub_cc_btn_->setFocusPolicy(Qt::NoFocus);
    hub_cc_btn_->setCursor(Qt::PointingHandCursor);
    hub_cc_btn_->setFixedHeight(28);
    hub_cc_btn_->setIcon(MakeTopBarIcon(TopIconKind::ControlSliders, QColor(0x1F, 0x23, 0x29), 16));
    hub_cc_btn_->setIconSize(QSize(16, 16));
    connect(hub_cc_btn_, &QPushButton::clicked, this, &VideoWindow::onToggleControlCenter);
    rb->addWidget(hub_cc_btn_, 0, Qt::AlignVCenter);

    auto* quick_fs = new QPushButton(right_wrap);
    quick_fs->setToolTip(QStringLiteral("全屏切换"));
    quick_fs->setProperty("class", "HubIconBtn");
    quick_fs->setFocusPolicy(Qt::NoFocus);
    quick_fs->setCursor(Qt::PointingHandCursor);
    quick_fs->setFixedSize(30, 28);
    quick_fs->setIcon(MakeTopBarIcon(TopIconKind::Fullscreen, QColor(0x3A, 0x43, 0x52), 14));
    quick_fs->setIconSize(QSize(14, 14));
    connect(quick_fs, &QPushButton::clicked, this, &VideoWindow::onToggleFullscreen);
    rb->addWidget(quick_fs, 0, Qt::AlignVCenter);

    auto* sep = new QFrame(right_wrap);
    sep->setFixedSize(1, 15);
    sep->setStyleSheet("background-color:#C5CDD9; border:none;");
    rb->addWidget(sep, 0, Qt::AlignVCenter);
    rb->addSpacing(2);

    auto* win_min = new QPushButton(right_wrap);
    win_min->setProperty("class", "VideoWinBtn");
    win_min->setFocusPolicy(Qt::NoFocus);
    win_min->setFixedSize(40, 38);
    win_min->setIcon(MakeTopBarIcon(TopIconKind::WinMin, QColor(0x3A, 0x43, 0x52), 14));
    win_min->setIconSize(QSize(14, 14));
    win_min->setToolTip(QStringLiteral("最小化"));
    connect(win_min, &QPushButton::clicked, this, &QWidget::showMinimized);
    rb->addWidget(win_min);

    win_max_btn_ = new QPushButton(right_wrap);
    win_max_btn_->setProperty("class", "VideoWinBtn");
    win_max_btn_->setFocusPolicy(Qt::NoFocus);
    win_max_btn_->setFixedSize(40, 38);
    win_max_btn_->setIcon(MakeTopBarIcon(TopIconKind::WinMax, QColor(0x3A, 0x43, 0x52), 14));
    win_max_btn_->setIconSize(QSize(14, 14));
    win_max_btn_->setToolTip(QStringLiteral("最大化 / 还原"));
    connect(win_max_btn_, &QPushButton::clicked, this, [this]() {
        if (isFullScreen() || isMaximized()) {
            showNormal();
            win_max_btn_->setIcon(MakeTopBarIcon(TopIconKind::WinMax, QColor(0x3A, 0x43, 0x52), 14));
        } else {
            showMaximized();
            win_max_btn_->setIcon(MakeTopBarIcon(TopIconKind::WinRestore, QColor(0x3A, 0x43, 0x52), 14));
        }
    });
    rb->addWidget(win_max_btn_);

    auto* win_close = new HoverIconCloseBtn(right_wrap);
    win_close->setToolTip(QStringLiteral("断开连接"));
    connect(win_close, &QPushButton::clicked, this, &VideoWindow::close);
    rb->addWidget(win_close);

    hb->addWidget(right_wrap, 0, Qt::AlignVCenter);
}

void VideoWindow::BuildLatencyPopover() {
    // 1:1 Screenshot-matched Latency Detail Popover Card
    latency_popover_ = new QFrame(canvas_);
    latency_popover_->setObjectName("LatencyPopover");
    latency_popover_->setAutoFillBackground(false);
    latency_popover_->setFixedWidth(316);

    auto* root = new QVBoxLayout(latency_popover_);
    root->setContentsMargins(20, 16, 20, 18);
    root->setSpacing(10);

    // Header: [SignalBars] 网络延时: 1 ms
    auto* hdr = new QHBoxLayout();
    hdr->setSpacing(10);
    pop_signal_bars_ = new SignalBarsWidget(latency_popover_);
    hdr->addWidget(pop_signal_bars_);
    pop_net_delay_lbl_ = new QLabel(QStringLiteral("网络延时: -- ms"), latency_popover_);
    pop_net_delay_lbl_->setStyleSheet("color:#111827; font-size:16px; font-weight:700; background:transparent;");
    hdr->addWidget(pop_net_delay_lbl_);
    hdr->addStretch(1);
    root->addLayout(hdr);

    root->addWidget(MakeDivider(latency_popover_));

    auto add_kv_group = [&](const QList<QPair<QString, QLabel**>>& rows) {
        auto* grid = new QGridLayout();
        grid->setHorizontalSpacing(14);
        grid->setVerticalSpacing(7);
        grid->setColumnStretch(0, 0);
        grid->setColumnStretch(1, 1);
        for (int i = 0; i < rows.size(); ++i) {
            auto* k = new QLabel(rows[i].first, latency_popover_);
            k->setFixedWidth(92);
            k->setStyleSheet("color:#8C95A4; font-size:13px; background:transparent;");
            auto* v = new QLabel(QStringLiteral("--"), latency_popover_);
            v->setStyleSheet("color:#1F2329; font-size:13px; font-weight:500; background:transparent;");
            *(rows[i].second) = v;
            grid->addWidget(k, i, 0);
            grid->addWidget(v, i, 1);
        }
        root->addLayout(grid);
    };

    // Group 1: Realtime stream telemetry
    add_kv_group({
        {QStringLiteral("帧延时:"),   &pop_frame_delay_val_},
        {QStringLiteral("帧率:"),     &pop_fps_val_},
        {QStringLiteral("带宽占用:"), &pop_bandwidth_val_},
        {QStringLiteral("丢包率:"),   &pop_loss_val_},
    });

    root->addWidget(MakeDivider(latency_popover_));

    // Group 2: Channel & client info
    add_kv_group({
        {QStringLiteral("加密通道:"),   &pop_channel_val_},
        {QStringLiteral("被控端IP:"),   &pop_host_ip_val_},
        {QStringLiteral("控制端IP:"),   &pop_ctrl_ip_val_},
        {QStringLiteral("客户端版本:"), &pop_version_val_},
        {QStringLiteral("客户端系统:"), &pop_os_val_},
    });

    root->addWidget(MakeDivider(latency_popover_));

    // Group 3: Codec & Capture pipeline
    add_kv_group({
        {QStringLiteral("编解码器:"), &pop_codec_hw_val_},
        {QStringLiteral("编码模式:"), &pop_codec_mode_val_},
        {QStringLiteral("采集方式:"), &pop_capture_val_},
    });

    pop_version_val_->setText(QString::fromLatin1(kOpenRemoteVersion));
    pop_os_val_->setText(QSysInfo::prettyProductName());
    pop_ctrl_ip_val_->setText(local_pub_ip_.isEmpty() ? QStringLiteral("127.0.0.1") : local_pub_ip_);
    pop_host_ip_val_->setText(remote_pub_ip_.isEmpty() ? QStringLiteral("--") : remote_pub_ip_);
    pop_ctrl_ip_val_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    pop_host_ip_val_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    latency_popover_->adjustSize();
    ApplyPopoverShadow(latency_popover_);
    latency_popover_->hide();
}

void VideoWindow::ApplyAudio(bool save) {
    // Someone who only watches must not change anything over there
    viewer_.Audio().Configure(audio_on_, audio_volume_, audio_mute_host_ && !view_only_);
    if (audio_slider_) audio_slider_->setEnabled(audio_on_);
    if (audio_mute_btn_) audio_mute_btn_->setEnabled(!view_only_);
    UpdateAudioHint();
    if (!save) return;
    QSettings st("OpenRemote", "OpenRemote");
    st.setValue("audio_play", audio_on_);
    st.setValue("audio_volume", audio_volume_);
    st.setValue("audio_mute_host", audio_mute_host_);
}

void VideoWindow::UpdateAudioHint() {
    if (!audio_hint_) return;
    QString text;
    if (audio_on_ || audio_mute_host_) {
        switch (viewer_.Audio().HostState()) {
        case -1: if (has_stream_meta_) text = QStringLiteral("被控端版本较旧，请先更新"); break;
        case AUDIO_HOST_UNSUPPORTED: text = QStringLiteral("被控端系统版本较低，不支持声音"); break;
        case AUDIO_HOST_UNAVAILABLE: text = QStringLiteral("正在获取被控端声音..."); break;
        default: if (viewer_.Audio().HostMuted()) text = QStringLiteral("被控端已静音"); break;
        }
    }
    if (audio_hint_->text() != text) audio_hint_->setText(text);
}

void VideoWindow::BuildControlCenterPanel() {
    cc_panel_ = new QFrame(canvas_);
    cc_panel_->setObjectName("ControlCenterPanel");
    cc_panel_->setAutoFillBackground(false);
    cc_panel_->setFixedWidth(366);
    auto* lay = new QVBoxLayout(cc_panel_);
    lay->setContentsMargins(16, 14, 16, 16);
    lay->setSpacing(11);

    auto* hdr = new QHBoxLayout();
    QString head_title = target_alias_.isEmpty()
        ? QStringLiteral("控制中心 · 设备 %1").arg(target_id_)
        : QStringLiteral("控制中心 · %1").arg(target_alias_);
    auto* dev_lbl = new QLabel(head_title, cc_panel_);
    dev_lbl->setStyleSheet("color:#111827; font-size:14px; font-weight:700; background:transparent;");
    hdr->addWidget(dev_lbl);
    hdr->addStretch(1);
    lay->addLayout(hdr);

    lay->addWidget(MakeDivider(cc_panel_));

    // Multi-Screen Switcher
    auto* disp_lbl = new QLabel(QStringLiteral("多屏幕切换"), cc_panel_);
    disp_lbl->setProperty("class", "SectionTitle");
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

    // Bitrate selector
    auto* q_lbl = new QLabel(QStringLiteral("画质码率"), cc_panel_);
    q_lbl->setProperty("class", "SectionTitle");
    lay->addWidget(q_lbl);

    auto* br_row = new QHBoxLayout();
    br_row->setSpacing(6);
    bitrate_group_ = new QButtonGroup(cc_panel_);
    bitrate_group_->setExclusive(true);
    struct BrOpt { const char* name; int kbps; int max_w; int max_h; };
    BrOpt br_opts[] = {
        {"流畅 4M",  4000,  1280, 720},
        {"高清 8M",  8000,  1920, 1080},
        {"超清 16M", 16000, 2560, 1440},
        {"蓝光 30M", 30000, 3840, 2160},
    };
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

    // FPS selector
    auto* fps_lbl = new QLabel(QStringLiteral("帧率上限"), cc_panel_);
    fps_lbl->setProperty("class", "SectionTitle");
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

    // Codec selector (H.265 HEVC vs H.264)
    auto* codec_lbl = new QLabel(QStringLiteral("编码模式"), cc_panel_);
    codec_lbl->setProperty("class", "SectionTitle");
    lay->addWidget(codec_lbl);

    auto* codec_row = new QHBoxLayout();
    codec_row->setSpacing(6);
    codec_group_ = new QButtonGroup(cc_panel_);
    codec_group_->setExclusive(true);
    const bool hevc_ok = RemoteViewer::IsHevcSupported();
    struct CodecOpt { const char* name; uint8_t id; bool enabled; const char* tip; };
    CodecOpt codec_opts[] = {
        {"H.265 (推荐)", CODEC_H265, hevc_ok,
         hevc_ok ? "硬件 HEVC 编码，同码率下文字锐度提升约 30%" : "当前系统未安装 HEVC 视频扩展，自动使用 H.264"},
        {"H.264 (兼容)", CODEC_H264, true, "通用 H.264 High Profile 编码"},
    };
    for (const auto& c : codec_opts) {
        auto* b = new QPushButton(QString::fromUtf8(c.name), cc_panel_);
        b->setProperty("class", "SegBtn");
        b->setCheckable(true);
        b->setEnabled(c.enabled);
        b->setToolTip(QString::fromUtf8(c.tip));
        if (c.id == cur_codec_) b->setChecked(true);
        codec_group_->addButton(b, c.id);
        connect(b, &QPushButton::clicked, this, [this, cid = c.id]() {
            cur_codec_ = cid;
            QSettings st("OpenRemote", "OpenRemote");
            st.setValue("prefer_codec", static_cast<int>(cur_codec_));
            onApplyQuality(cur_bitrate_kbps_, cur_fps_);
        });
        codec_row->addWidget(b);
    }
    lay->addLayout(codec_row);

    // Remote sound: on/off, volume, and whether the remote speakers stay silent meanwhile
    auto* snd_head = new QHBoxLayout();
    auto* snd_lbl = new QLabel(QStringLiteral("声音"), cc_panel_);
    snd_lbl->setProperty("class", "SectionTitle");
    snd_head->addWidget(snd_lbl);
    snd_head->addStretch(1);
    audio_hint_ = new QLabel(cc_panel_);
    audio_hint_->setProperty("class", "Muted");
    snd_head->addWidget(audio_hint_);
    lay->addLayout(snd_head);

    auto* snd_row = new QHBoxLayout();
    snd_row->setSpacing(6);
    audio_btn_ = new QPushButton(QStringLiteral("播放被控端声音"), cc_panel_);
    audio_btn_->setProperty("class", "SegBtn");
    audio_btn_->setCheckable(true);
    audio_btn_->setChecked(audio_on_);
    connect(audio_btn_, &QPushButton::toggled, this, [this](bool on) {
        audio_on_ = on;
        ApplyAudio(true);
    });
    snd_row->addWidget(audio_btn_, 1);
    audio_mute_btn_ = new QPushButton(QStringLiteral("被控端静音运行"), cc_panel_);
    audio_mute_btn_->setProperty("class", "SegBtn");
    audio_mute_btn_->setToolTip(QStringLiteral("被控端的扬声器不出声，本机仍可收听；远程结束后自动恢复"));
    audio_mute_btn_->setCheckable(true);
    audio_mute_btn_->setChecked(audio_mute_host_);
    connect(audio_mute_btn_, &QPushButton::toggled, this, [this](bool on) {
        audio_mute_host_ = on;
        ApplyAudio(true);
    });
    snd_row->addWidget(audio_mute_btn_, 1);
    lay->addLayout(snd_row);

    auto* vol_row = new QHBoxLayout();
    vol_row->setSpacing(10);
    auto* vol_lbl = new QLabel(QStringLiteral("音量"), cc_panel_);
    vol_lbl->setProperty("class", "Muted");
    vol_row->addWidget(vol_lbl);
    audio_slider_ = new QSlider(Qt::Horizontal, cc_panel_);
    audio_slider_->setRange(0, 100);
    audio_slider_->setPageStep(10);
    audio_slider_->setValue(audio_volume_);
    vol_row->addWidget(audio_slider_, 1);
    auto* vol_val = new QLabel(QStringLiteral("%1%").arg(audio_volume_), cc_panel_);
    vol_val->setProperty("class", "Muted");
    vol_val->setFixedWidth(34);
    vol_val->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    vol_row->addWidget(vol_val);
    connect(audio_slider_, &QSlider::valueChanged, this, [this, vol_val](int v) {
        audio_volume_ = v;
        vol_val->setText(QStringLiteral("%1%").arg(v));
        ApplyAudio(true);
    });
    lay->addLayout(vol_row);

    // Quick Action & Peripheral Grid (4x2)
    auto* fn_lbl = new QLabel(QStringLiteral("外设与快捷控制"), cc_panel_);
    fn_lbl->setProperty("class", "SectionTitle");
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

    tile_cursor_btn_ = new QPushButton(QStringLiteral("🖱 主控端鼠标"), cc_panel_);
    tile_cursor_btn_->setToolTip(QStringLiteral("使用本地 0ms 硬件鼠标指针并同步远端光标形状"));
    tile_cursor_btn_->setProperty("class", "TileBtn");
    tile_cursor_btn_->setCheckable(true);
    tile_cursor_btn_->setChecked(true);
    connect(tile_cursor_btn_, &QPushButton::toggled, this, [this](bool on) {
        if (canvas_) canvas_->SetLocalCursorEnabled(on);
    });
    grid->addWidget(tile_cursor_btn_, 0, 2);

#ifdef _WIN32
    tile_keymap_btn_ = new QPushButton(QStringLiteral("⌨ Ctrl↔Win"), cc_panel_);
    tile_keymap_btn_->setToolTip(QStringLiteral("默认 Win 键直接映射为 Mac Command 键（已接管 Win+A/C/V 等组合键）；开启后互换 Ctrl 与 Win/Command"));
    tile_keymap_btn_->setProperty("class", "TileBtn");
    tile_keymap_btn_->setCheckable(true);
    tile_keymap_btn_->setChecked(false);
#else
    tile_keymap_btn_ = new QPushButton(QStringLiteral("⌨ Cmd↔Ctrl"), cc_panel_);
    tile_keymap_btn_->setToolTip(QStringLiteral("macOS 与 Windows 跨平台快捷键映射（Command 映射为 Ctrl）"));
    tile_keymap_btn_->setProperty("class", "TileBtn");
    tile_keymap_btn_->setCheckable(true);
    tile_keymap_btn_->setChecked(true);
#endif
    connect(tile_keymap_btn_, &QPushButton::toggled, this, [this](bool on) {
        if (canvas_) canvas_->SetMacKeyMapEnabled(on);
    });
    grid->addWidget(tile_keymap_btn_, 1, 0);

    auto* tile_cad = new QPushButton(QStringLiteral("⚡ 任务管理器"), cc_panel_);
    tile_cad->setProperty("class", "TileBtn");
    connect(tile_cad, &QPushButton::clicked, this, [this]() {
        InputEventPayload ev{};
        ev.event_type = INPUT_SPECIAL_CAD;
        viewer_.SendInputEvent(ev, true);
    });
    grid->addWidget(tile_cad, 1, 1);

    auto* tile_sas = new QPushButton(QStringLiteral("🔐 Ctrl+Alt+Del"), cc_panel_);
    tile_sas->setProperty("class", "TileBtn");
    tile_sas->setToolTip(QStringLiteral("用于 Windows 被控端的登录和锁屏界面。被控端需在设置中开启“锁屏远控”，否则会打开任务管理器"));
    connect(tile_sas, &QPushButton::clicked, this, [this]() {
        InputEventPayload ev{};
        ev.event_type = INPUT_SECURE_ATTENTION;
        viewer_.SendInputEvent(ev, true);
    });
    grid->addWidget(tile_sas, 4, 0);

    auto* tile_idr = new QPushButton(QStringLiteral("🔄 刷新画面"), cc_panel_);
    tile_idr->setProperty("class", "TileBtn");
    connect(tile_idr, &QPushButton::clicked, this, [this]() { viewer_.RequestKeyFrame(); });
    grid->addWidget(tile_idr, 1, 2);

    tile_fullscreen_btn_ = new QPushButton(QStringLiteral("⛶ 全屏显示"), cc_panel_);
    tile_fullscreen_btn_->setProperty("class", "TileBtn");
    connect(tile_fullscreen_btn_, &QPushButton::clicked, this, &VideoWindow::onToggleFullscreen);
    grid->addWidget(tile_fullscreen_btn_, 2, 0);

    auto* tile_viewonly = new QPushButton(view_only_ ? QStringLiteral("👁 观看中") : QStringLiteral("🖱 控制中"), cc_panel_);
    tile_viewonly->setProperty("class", "TileBtn");
    tile_viewonly->setCheckable(true);
    tile_viewonly->setChecked(!view_only_);
    connect(tile_viewonly, &QPushButton::toggled, this, [this, tile_viewonly](bool ctrl) {
        view_only_ = !ctrl;
        if (canvas_) canvas_->SetInputEnabled(ctrl);
        ApplyAudio(false);
        tile_viewonly->setText(ctrl ? QStringLiteral("🖱 控制中") : QStringLiteral("👁 观看中"));
    });
    grid->addWidget(tile_viewonly, 2, 1);

    auto* tile_disc = new QPushButton(QStringLiteral("🔌 断开连接"), cc_panel_);
    tile_disc->setProperty("class", "TileDangerBtn");
    connect(tile_disc, &QPushButton::clicked, this, &VideoWindow::close);
    grid->addWidget(tile_disc, 2, 2);

    auto* tile_fs = new QPushButton(QStringLiteral("📁 文件传输"), cc_panel_);
    tile_fs->setProperty("class", "TileBtn");
    connect(tile_fs, &QPushButton::clicked, this, [this]() {
        if (cc_panel_) cc_panel_->hide();
        OpenFileTransfer();
    });
    grid->addWidget(tile_fs, 3, 0);

    auto* tile_term = new QPushButton(QStringLiteral(">_ 远程终端"), cc_panel_);
    tile_term->setProperty("class", "TileBtn");
    connect(tile_term, &QPushButton::clicked, this, [this]() {
        if (cc_panel_) cc_panel_->hide();
        OpenTerminal();
    });
    grid->addWidget(tile_term, 3, 1);

    auto* tile_tun = new QPushButton(QStringLiteral("⇄ 端口映射"), cc_panel_);
    tile_tun->setProperty("class", "TileBtn");
    connect(tile_tun, &QPushButton::clicked, this, [this]() {
        if (cc_panel_) cc_panel_->hide();
        OpenPortMapping();
    });
    grid->addWidget(tile_tun, 3, 2);

    lay->addLayout(grid);

    cc_panel_->adjustSize();
    ApplyPopoverShadow(cc_panel_);
    cc_panel_->hide();
}

void VideoWindow::RepositionOverlays() {
    if (!canvas_) return;
    int margin_r = 14;
    int pop_y = bar_floating_ ? hub_bar_->height() + 8 : 8; // the bar lies on the canvas in full screen
    if (bar_floating_) {
        hub_bar_->setGeometry(0, 0, canvas_->width(), hub_bar_->height());
        bar_handle_->move((canvas_->width() - bar_handle_->width()) / 2, 0);
    }

    if (screen_tab_bar_ && hub_bar_) {
        // Reserve ~355px for right-side toolbar + drag space so screen tabs never crowd right controls
        int avail = std::max(160, hub_bar_->width() - 365);
        screen_tab_bar_->SetMaxAvailableWidth(avail);
    }

    if (update_overlay_) {
        update_overlay_->setGeometry(canvas_->rect());
        update_overlay_->raise();
    }
    if (size_grip_) {
        size_grip_->move(canvas_->width() - size_grip_->width(), canvas_->height() - size_grip_->height());
        size_grip_->raise();
    }

    if (latency_popover_) {
        latency_popover_->adjustSize();
        int anchor_x = canvas_->width() - latency_popover_->width() - margin_r;
        if (sig_pill_) {
            QPoint p = sig_pill_->mapTo(this, QPoint(0, 0));
            anchor_x = p.x() - (latency_popover_->width() - sig_pill_->width()) / 2;
        }
        int lx = std::max(8, std::min(anchor_x, canvas_->width() - latency_popover_->width() - margin_r));
        latency_popover_->move(lx, pop_y);
        latency_popover_->raise();
    }
    if (cc_panel_) {
        cc_panel_->adjustSize();
        int anchor_x = canvas_->width() - cc_panel_->width() - margin_r;
        if (hub_cc_btn_) {
            QPoint p = hub_cc_btn_->mapTo(this, QPoint(hub_cc_btn_->width(), 0));
            anchor_x = p.x() - cc_panel_->width();
        }
        int cx = std::max(8, std::min(anchor_x, canvas_->width() - cc_panel_->width() - margin_r));
        cc_panel_->move(cx, pop_y);
        cc_panel_->raise();
    }
}

void VideoWindow::RebuildDisplayButtons(const DisplayListPayload& list) {
    if (list.count == 0) return;

    // Resolve active index by exact hardware display_id first, falling back to active_index
    uint8_t resolved_active = list.active_index;
    if (list.active_display_id != 0) {
        for (uint8_t i = 0; i < list.count; ++i) {
            if (list.displays[i].display_id == list.active_display_id) {
                resolved_active = i;
                break;
            }
        }
    }

    // Ignore stale in-flight heartbeat PKT_DISPLAY_LIST for 700ms after a manual tab click
    bool pending_mismatch = false;
    if (pending_switch_id_ != 0) {
        pending_mismatch = (list.active_display_id != pending_switch_id_);
    } else if (pending_switch_idx_ >= 0) {
        pending_mismatch = (resolved_active != static_cast<uint8_t>(pending_switch_idx_));
    }
    if (pending_switch_idx_ >= 0 || pending_switch_id_ != 0) {
        if (pending_mismatch) {
            if (session_clock_.elapsed() - pending_switch_ms_ < 700) {
                return;
            }
            pending_switch_idx_ = -1;
            pending_switch_id_ = 0;
            has_display_list_ = false; // Force UI reconciliation with host truth on timeout
        } else {
            pending_switch_idx_ = -1;
            pending_switch_id_ = 0;
        }
    }

    // Avoid tearing down & flickering display tabs every 3s when nothing changed!
    if (has_display_list_ && std::memcmp(&last_display_list_, &list, sizeof(DisplayListPayload)) == 0) {
        return;
    }
    last_display_list_ = list;
    has_display_list_ = true;

    if (resolved_active < list.count && list.displays[resolved_active].height > 0) {
        const auto& d = list.displays[resolved_active];
        const double aspect = static_cast<double>(d.width) / d.height;
        if (std::abs(aspect - picture_aspect_) > 0.002) {
            picture_aspect_ = aspect;
            QSettings("OpenRemote", "OpenRemote").setValue("picture_aspect/" + target_id_, aspect); // next time from the start
            ShapeWindow();
        }
    }

    Logf("UI", "RebuildDisplayButtons count=%u active_idx=%u active_id=%u flags=0x%x",
         list.count, resolved_active, list.active_display_id, list.flags);
    QList<ScreenTabBarWidget::TabItem> tab_items;
    for (uint8_t i = 0; i < list.count; ++i) {
        const auto& d = list.displays[i];
        QString model = QString::fromUtf8(d.name, static_cast<qsizetype>(strnlen(d.name, sizeof(d.name)))).trimmed();
        Logf("UI", "  tab[%u] id=%u primary=%u name=\"%s\" rect=(%d,%d,%ux%u)",
             i + 1, d.display_id, d.is_primary, model.toUtf8().constData(), d.left, d.top, d.width, d.height);
        ScreenTabBarWidget::TabItem ti{};
        ti.index = i;
        ti.display_id = d.display_id;
        ti.is_primary = (d.is_primary != 0);
        ti.width = d.width;
        ti.height = d.height;
        ti.left = d.left;
        ti.top = d.top;
        ti.model_name = model;
        tab_items.append(ti);
    }

    const bool supports_vdisp = (list.flags & 0x01) != 0;
    const bool vdisp_active = (list.flags & 0x02) != 0;

    if (screen_tab_bar_) {
        screen_tab_bar_->SetDisplays(tab_items, static_cast<int>(resolved_active), supports_vdisp, vdisp_active);
    }

    // Also update Control Center multi-screen selector buttons with index + model name
    if (display_btn_layout_) {
        while (QLayoutItem* item = display_btn_layout_->takeAt(0)) {
            if (QWidget* w = item->widget()) w->deleteLater();
            delete item;
        }
        for (int i = 0; i < tab_items.size(); ++i) {
            const auto& d = tab_items[i];
            QString short_model = d.model_name.isEmpty() ? QStringLiteral("%1×%2").arg(d.width).arg(d.height) : d.model_name;
            QString cc_model = (short_model.size() > 12) ? (short_model.left(11) + QStringLiteral("…")) : short_model;
            QString label = d.is_primary
                ? QStringLiteral("%1(主) %2").arg(i + 1).arg(cc_model)
                : QStringLiteral("%1 %2").arg(i + 1).arg(cc_model);
            auto* btn = new QPushButton(label, display_btn_container_);
            btn->setToolTip(QStringLiteral("屏幕 %1%2 · %3 · %4×%5 @ (%6, %7)")
                .arg(i + 1).arg(d.is_primary ? QStringLiteral(" (主屏)") : QString())
                .arg(short_model).arg(d.width).arg(d.height).arg(d.left).arg(d.top));
            btn->setProperty("class", "SegBtn");
            btn->setCheckable(true);
            btn->setChecked(i == static_cast<int>(resolved_active));
            connect(btn, &QPushButton::clicked, this, [this, idx = static_cast<uint8_t>(i), did = d.display_id]() {
                pending_switch_idx_ = static_cast<int>(idx);
                pending_switch_id_ = did;
                pending_switch_ms_ = session_clock_.elapsed();
                if (screen_tab_bar_) screen_tab_bar_->SetActiveIndex(static_cast<int>(idx));
                if (display_btn_layout_) {
                    for (int j = 0; j < display_btn_layout_->count(); ++j) {
                        if (auto* b = qobject_cast<QPushButton*>(display_btn_layout_->itemAt(j)->widget())) {
                            if (b->isCheckable()) b->setChecked(j == static_cast<int>(idx));
                        }
                    }
                }
                Logf("UI", "User clicked CC display button %u (idx=%u id=%u)", idx + 1, idx, did);
                viewer_.SwitchDisplay(idx, did, !view_only_);
                if (canvas_) canvas_->setFocus();
            });
            display_btn_layout_->addWidget(btn);
        }
        if (supports_vdisp) {
            auto* vbtn = new QPushButton(vdisp_active ? QStringLiteral("移除虚拟屏") : QStringLiteral("+ 虚拟屏"), display_btn_container_);
            vbtn->setProperty("class", "SegBtn");
            vbtn->setCheckable(false);
            connect(vbtn, &QPushButton::clicked, this, [this, want = !vdisp_active]() {
                viewer_.SetVirtualDisplay(want, 1920, 1080);
            });
            display_btn_layout_->addWidget(vbtn);
        }
    }
    RepositionOverlays();
}

void VideoWindow::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    RepositionOverlays();
}

void VideoWindow::changeEvent(QEvent* event) {
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::ActivationChange && !isActiveWindow()) {
        if (canvas_) canvas_->ReleaseGrabbedModifiers();
    } else if (event->type() == QEvent::WindowStateChange && win_max_btn_) {
        UpdateFullscreenBar();
        QTimer::singleShot(0, this, &VideoWindow::ShapeWindow); // the remote screen may have changed meanwhile
        bool maxed = isMaximized() || isFullScreen();
        win_max_btn_->setIcon(MakeTopBarIcon(
            maxed ? TopIconKind::WinRestore : TopIconKind::WinMax,
            QColor(0x3A, 0x43, 0x52), 14));
    }
}

void VideoWindow::closeEvent(QCloseEvent* event) {
    if (fs_dialog_) fs_dialog_->close();
    if (term_dialog_) term_dialog_->close();
    if (tunnel_dialog_) tunnel_dialog_->close();
    if (canvas_) canvas_->ReleaseGrabbedModifiers();
#ifdef _WIN32
    UninstallWinKeyboardHook(this);
#endif
    stats_timer_.stop();
    viewer_.Stop();
    emit sessionClosed(session_id_, target_id_);
    QMainWindow::closeEvent(event);
}

void VideoWindow::SetPendingAction(PendingToolAction act,
                                   const QString& launch_target,
                                   const QString& launch_args) {
    pending_action_ = act;
    pending_launch_target_ = launch_target;
    pending_launch_args_ = launch_args;
    if (link_connected_ && pending_action_ != PendingToolAction::None) {
        auto run_act = pending_action_;
        QString lt = pending_launch_target_;
        QString la = pending_launch_args_;
        pending_action_ = PendingToolAction::None;
        pending_launch_target_.clear();
        pending_launch_args_.clear();
        if (run_act == PendingToolAction::FileTransfer) OpenFileTransfer();
        else if (run_act == PendingToolAction::Terminal) OpenTerminal();
        else if (run_act == PendingToolAction::PortMapping) OpenPortMapping();
        else if (run_act == PendingToolAction::LaunchApp) LaunchRemoteApp(lt, la);
    }
}

void VideoWindow::OpenFileTransfer() {
    QString dev = target_alias_.isEmpty() ? target_id_ : target_alias_;
    if (!fs_dialog_) {
        fs_dialog_ = new FileTransferDialog(&viewer_, dev, this);
        fs_dialog_->setAttribute(Qt::WA_DeleteOnClose);
    }
    fs_dialog_->show();
    fs_dialog_->raise();
    fs_dialog_->activateWindow();
}

void VideoWindow::OpenTerminal() {
    QString dev = target_alias_.isEmpty() ? target_id_ : target_alias_;
    if (!term_dialog_) {
        term_dialog_ = new RemoteTerminalDialog(&viewer_, dev, this);
        term_dialog_->setAttribute(Qt::WA_DeleteOnClose);
    }
    term_dialog_->show();
    term_dialog_->raise();
    term_dialog_->activateWindow();
}

void VideoWindow::OpenPortMapping() {
    QString dev = target_alias_.isEmpty() ? target_id_ : target_alias_;
    if (!tunnel_dialog_) {
        tunnel_dialog_ = new PortMappingDialog(&viewer_, target_id_, dev, this);
        tunnel_dialog_->setAttribute(Qt::WA_DeleteOnClose);
    }
    tunnel_dialog_->show();
    tunnel_dialog_->raise();
    tunnel_dialog_->activateWindow();
}

void VideoWindow::LaunchRemoteApp(const QString& target, const QString& args) {
    if (target.isEmpty() || !viewer_.IsRunning()) return;
    QString body = args.isEmpty() ? target : (target + QLatin1Char('\n') + args);
    viewer_.SendServiceString(SVC_LAUNCH, LAUNCH_RUN, next_launch_id_++, body.toUtf8().toStdString());
}

void VideoWindow::onToggleLatencyPopover() {
    if (!latency_popover_) return;
    bool show = !latency_popover_->isVisible();
    if (show && cc_panel_) cc_panel_->hide();
    if (show) {
        RepositionOverlays();
        AnimatePopoverSlideIn(latency_popover_, latency_popover_->pos());
    } else {
        latency_popover_->hide();
        if (canvas_) canvas_->setFocus();
    }
}

void VideoWindow::onToggleControlCenter() {
    if (!cc_panel_) return;
    bool show = !cc_panel_->isVisible();
    if (show && latency_popover_) latency_popover_->hide();
    if (show) {
        RepositionOverlays();
        AnimatePopoverSlideIn(cc_panel_, cc_panel_->pos());
    } else {
        cc_panel_->hide();
        if (canvas_) canvas_->setFocus();
    }
}

void VideoWindow::onTogglePrivacyScreen(bool checked) {
    viewer_.SetPrivacyScreen(checked);
    tile_privacy_btn_->setText(checked ? QStringLiteral("🛡 隐私屏 (开)") : QStringLiteral("🛡 隐私屏"));
}

void VideoWindow::onToggleAutoClipboard(bool checked) {
    auto_clipboard_ = checked;
    if (checked) onLocalClipboardChanged();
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
    if (!viewer_.SendClipboard(txt.toUtf8().toStdString())) ShowHint(QStringLiteral("复制的文字太长（超过 4 MB），没有同步到远端"), 5000);
}

QSize VideoWindow::ScreenPixels() const {
    const QScreen* s = screen();
    if (!s) return QSize();
    const QSizeF px = QSizeF(s->size()) * s->devicePixelRatio();
    // The host turns the size around for a portrait display
    const QSize out(qRound(std::max(px.width(), px.height())), qRound(std::min(px.width(), px.height())));
    return out.width() < 1280 || out.height() < 720 ? QSize() : out;
}

// The area the picture is shown in, in pixels. Tiny windows ask for a bit more, they are scaled anyway.
QSize VideoWindow::ViewPixels() const {
    return canvas_->WholePixels().size().expandedTo(QSize(1280, 720));
}

// The best preset gets every pixel of the host (up to what H.264 decoders take), others no more than the screen shows.
QSize VideoWindow::MaxPictureSize() const {
    if (cur_bitrate_kbps_ > 18000) return QSize(4096, 2304);
    QSize preset(2560, 1440);
    if (cur_bitrate_kbps_ <= 4500) preset = QSize(1280, 720);
    else if (cur_bitrate_kbps_ <= 9000) preset = QSize(1920, 1080);
    const QSize screen_px = ScreenPixels();
    return screen_px.isEmpty() ? preset : preset.boundedTo(screen_px);
}

void VideoWindow::onApplyQuality(int bitrate_kbps, int fps) {
    cur_bitrate_kbps_ = bitrate_kbps;
    cur_fps_ = fps;
    QosConfigPayload cfg{};
    cfg.target_bitrate_kbps = static_cast<uint32_t>(cur_bitrate_kbps_);
    cfg.target_fps = static_cast<uint16_t>(cur_fps_);
    sent_max_size_ = MaxPictureSize();
    cfg.max_width = static_cast<uint16_t>(sent_max_size_.width());
    cfg.max_height = static_cast<uint16_t>(sent_max_size_.height());
    sent_view_size_ = last_view_size_ = ViewPixels();
    cfg.view_width = static_cast<uint16_t>(sent_view_size_.width());
    cfg.view_height = static_cast<uint16_t>(sent_view_size_.height());
    cfg.fec_enabled = 1;
    cfg.codec_type = cur_codec_;
    viewer_.SendQosConfig(cfg);
    emit qualityChanged(cur_bitrate_kbps_, cur_fps_);
}

void VideoWindow::onToggleFullscreen() {
    if (isFullScreen()) showNormal();
    else showFullScreen();
}

int VideoWindow::MinimumShapeWidth() const {
    return std::max(860, minimumSizeHint().width()); // below that the bar gets crowded; narrow screens keep their bars
}

void VideoWindow::ShapeWindow() {
    if (picture_aspect_ <= 0 || isFullScreen() || isMaximized() || isMinimized() || bar_floating_) return;
    const QScreen* s = screen();
    if (!s) return;
    const QRect room = s->availableGeometry();
    const int bar = hub_bar_->height();
    int h = std::min(height() - bar, room.height() - bar);
    int w = std::max(MinimumShapeWidth(), qRound(h * picture_aspect_));
    if (w > room.width()) {
        w = room.width();
        h = std::min(h, qRound(w / picture_aspect_));
    }
    if (std::abs(w - width()) <= 1 && std::abs(h + bar - height()) <= 1) return;
    QRect r(geometry().center().x() - w / 2, geometry().top(), w, h + bar);
    if (isVisible()) { // where it opens is up to the system
        r.moveLeft(std::clamp(r.left(), room.left(), room.right() + 1 - r.width()));
        r.moveTop(std::clamp(r.top(), room.top(), room.bottom() + 1 - r.height()));
        setGeometry(r);
    } else {
        resize(r.size());
    }
}

#ifdef _WIN32
// Keeps the shape while an edge or a corner is dragged
bool VideoWindow::nativeEvent(const QByteArray& type, void* message, qintptr* result) {
    const auto* msg = static_cast<const MSG*>(message);
    if (msg->message == WM_SIZING && picture_aspect_ > 0 && !isFullScreen() && !isMaximized()) {
        auto* r = reinterpret_cast<RECT*>(msg->lParam);
        const double dpr = devicePixelRatioF(), bar = hub_bar_->height() * dpr;
        const auto edge = msg->wParam;
        const bool left = edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT;
        const bool top = edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT;
        double w = r->right - r->left, h = std::max(1.0, r->bottom - r->top - bar);
        const bool by_width = edge == WMSZ_LEFT || edge == WMSZ_RIGHT || (edge != WMSZ_TOP && edge != WMSZ_BOTTOM && w / h > picture_aspect_);
        const double min_w = MinimumShapeWidth() * dpr;
        if (by_width) h = std::max(w, min_w) / picture_aspect_;
        w = std::max(h * picture_aspect_, min_w);
        if (left) r->left = r->right - std::lround(w); else r->right = r->left + std::lround(w);
        if (top) r->top = r->bottom - std::lround(h + bar); else r->bottom = r->top + std::lround(h + bar);
        *result = TRUE;
        return true;
    }
    return QMainWindow::nativeEvent(type, message, result);
}
#endif

void VideoWindow::UpdateFullscreenBar() {
    const bool full = isFullScreen();
    if (tile_fullscreen_btn_) tile_fullscreen_btn_->setText(full ? QStringLiteral("⛶ 退出全屏") : QStringLiteral("⛶ 全屏显示"));
    if (full == bar_floating_ || isMinimized()) return;
    bar_floating_ = full;
    auto* lay = static_cast<QVBoxLayout*>(centralWidget()->layout());
    if (full) {
        lay->removeWidget(hub_bar_);
        ShowFloatingBar(false);
        ShowHint(QStringLiteral("鼠标移到屏幕顶部中间，可以显示工具栏"), 3500);
    } else {
        bar_timer_.stop();
        bar_handle_->hide();
        lay->insertWidget(0, hub_bar_);
        hub_bar_->show();
    }
    size_grip_->setVisible(!full);
    RepositionOverlays();
}

void VideoWindow::ShowFloatingBar(bool on) {
    if (!bar_floating_) return;
    bar_away_ticks_ = 0;
    hub_bar_->setVisible(on);
    bar_handle_->setVisible(!on);
    if (on) {
        RepositionOverlays();
        hub_bar_->raise();
        bar_timer_.start();
    } else {
        bar_timer_.stop();
    }
}

void VideoWindow::ShowHint(const QString& text, int ms) {
    if (!canvas_ || update_overlay_ || update_notice_clock_.isValid()) return;
    canvas_->SetNotice(text);
    QTimer::singleShot(ms, this, [this, text]() { canvas_->ClearNotice(text); });
}

void VideoWindow::ApplyHostUpdate(const HostUpdatePayload& update) {
    if (!canvas_ || update_overlay_) return;
    if (update.phase == HOST_UPDATE_RESTARTING) {
        EnterUpdateWait();
    } else if (update.phase == HOST_UPDATE_DOWNLOADING) {
        update_notice_clock_.start();
        canvas_->SetNotice(QStringLiteral("远端正在下载更新 %1%，安装后会自动重新连接").arg(std::min<int>(update.percent, 100)));
    } else if (update_notice_clock_.isValid()) {
        update_notice_clock_.invalidate();
        canvas_->SetNotice(QString());
    }
}

void VideoWindow::EnterUpdateWait(bool updating) {
    if (update_overlay_ || !canvas_) return;
    if (fs_dialog_) fs_dialog_->close();
    if (term_dialog_) term_dialog_->close();
    if (tunnel_dialog_) tunnel_dialog_->close();
    if (latency_popover_) latency_popover_->hide();
    if (cc_panel_) cc_panel_->hide();
    canvas_->ReleaseGrabbedModifiers();
    canvas_->SetInputEnabled(false);
    canvas_->SetNotice(QString());
    canvas_->SetStatusText(QString());
#ifdef _WIN32
    UninstallWinKeyboardHook(this);
#endif
    stats_timer_.stop();
    viewer_.Stop();
    link_connected_ = false;

    update_overlay_ = new HostUpdateOverlay(updating, canvas_);
    connect(update_overlay_->leave, &QPushButton::clicked, this, &QWidget::close);
    connect(update_overlay_->retry, &QPushButton::clicked, this, [this]() {
        update_overlay_->Wait();
        emit reconnectRequested();
    });
    RepositionOverlays();
    update_overlay_->show();
    emit hostRestarting();
}

void VideoWindow::ShowUpdateFailed(const QString& why) {
    if (!update_overlay_) return;
    update_overlay_->Fail(why.isEmpty() ? QStringLiteral("远端仍未上线，请确认它已开机联网并启动 OpenRemote") : why);
}

void VideoWindow::ApplyHostStatus(const HostStatusPayload& status) {
    if (!canvas_) return;
    if (status.capture_state == HOST_CAPTURE_READY) {
        host_status_clock_.invalidate();
        canvas_->SetNotice(QString());
        return;
    }
    host_status_clock_.start();
    QString headline, detail;
    switch (status.capture_state) {
    case HOST_CAPTURE_NO_PERMISSION:
        headline = QStringLiteral("对方 Mac 未授予「屏幕录制」权限");
        detail = QStringLiteral("请在对方的「系统设置 → 隐私与安全性 → 屏幕录制」中关闭再打开 OpenRemote，然后重启它");
        break;
    case HOST_CAPTURE_WAKING:
        headline = QStringLiteral("正在唤醒对方屏幕...");
        break;
    default:
        headline = QStringLiteral("已连接，正在启动对方的屏幕采集...");
        break;
    }
    if (status.down_seconds >= 3) headline += QStringLiteral("（%1 秒）").arg(status.down_seconds);
    canvas_->SetStatusText(detail.isEmpty() ? headline : headline + QStringLiteral("\n\n") + detail);
    // Brief restarts (display hot-plug, wake) are not worth a banner over the last picture
    canvas_->SetNotice(status.down_seconds >= 1 ? headline : QString());
}

void VideoWindow::onStatsTick() {
    UpdateAudioHint();
    auto st = viewer_.GetStats();
    bool connected = (st.transport.mode == LinkMode::P2P_LAN ||
                      st.transport.mode == LinkMode::P2P_WAN ||
                      st.transport.mode == LinkMode::RELAY);

    // Once connected, immediately sync preferred codec (H.265/H.264) & quality preset to host!
    link_connected_ = connected;
    if (connected && !initial_qos_sent_) {
        initial_qos_sent_ = true;
        onApplyQuality(cur_bitrate_kbps_, cur_fps_);
    } else if (connected && !isMinimized() && !(QGuiApplication::mouseButtons() & Qt::LeftButton)) {
        const QSize view = ViewPixels();
        const bool settled = view == last_view_size_;
        last_view_size_ = view;
        if (settled && (MaxPictureSize() != sent_max_size_ || view != sent_view_size_)) {
            onApplyQuality(cur_bitrate_kbps_, cur_fps_); // window resized, or moved to another screen
        }
    }
    if (connected && pending_action_ != PendingToolAction::None) {
        auto act = pending_action_;
        QString lt = pending_launch_target_;
        QString la = pending_launch_args_;
        pending_action_ = PendingToolAction::None;
        pending_launch_target_.clear();
        pending_launch_args_.clear();
        if (act == PendingToolAction::FileTransfer) OpenFileTransfer();
        else if (act == PendingToolAction::Terminal) OpenTerminal();
        else if (act == PendingToolAction::PortMapping) OpenPortMapping();
        else if (act == PendingToolAction::LaunchApp) LaunchRemoteApp(lt, la);
    }

    // Format HH:MM:SS session elapsed timer (matches screenshot 00:09:23)
    qint64 secs = session_clock_.elapsed() / 1000;
    if (host_status_clock_.isValid() && host_status_clock_.elapsed() > 8000) {
        // Reports stopped without a final "ready" packet (it can be lost)
        host_status_clock_.invalidate();
        if (canvas_) canvas_->SetNotice(QString());
    }
    // A living host answers pings several times a second, picture or not
    if (st.transport.peer_silent_ms < 5000) silent_ticks_ = 0;
    else if (silent_ticks_++ % 6 == 0) emit hostSilent();
    if (update_notice_clock_.isValid() && update_notice_clock_.elapsed() > 5000) {
        update_notice_clock_.invalidate(); // the end of the download was not reported (packet lost)
        if (canvas_) canvas_->SetNotice(QString());
    }
    if (canvas_ && secs >= 10 && !host_status_clock_.isValid() && st.width == 0 && st.transport.rtt_ms <= 0.01) {
        canvas_->SetStatusText(QStringLiteral(
            "等待被控端画面超时（%1s 无回包）\n\n"
            "请检查：\n"
            "1. 被控端是否保持在线且未处于深度断网休眠\n"
            "2. 若被控端为 macOS 且刚更新过版本，请重新勾选「屏幕录制」权限并重启应用\n"
            "3. 被控端是否已开启「允许被远控」").arg(secs));
    }
    int hh = static_cast<int>(secs / 3600);
    int mm = static_cast<int>((secs % 3600) / 60);
    int ss = static_cast<int>(secs % 60);
    signal_capsule_btn_->setText(QStringLiteral("%1:%2:%3")
        .arg(hh, 2, 10, QLatin1Char('0'))
        .arg(mm, 2, 10, QLatin1Char('0'))
        .arg(ss, 2, 10, QLatin1Char('0')));

    top_signal_bars_->SetRttMs(st.transport.rtt_ms, connected);
    pop_signal_bars_->SetRttMs(st.transport.rtt_ms, connected);

    int rtt_i = static_cast<int>(std::round(st.transport.rtt_ms));
    pop_net_delay_lbl_->setText(connected
        ? QStringLiteral("网络延时: %1 ms").arg(rtt_i)
        : QStringLiteral("网络延时: 连接中..."));

    pop_frame_delay_val_->setText(QStringLiteral("%1 ms").arg(static_cast<int>(std::round(st.frame_delay_ms))));
    pop_fps_val_->setText(QStringLiteral("%1 fps").arg(static_cast<int>(std::round(st.render_fps))));
    pop_bandwidth_val_->setText(QStringLiteral("%1 Mbps").arg(st.bitrate_mbps, 0, 'f', 1));
    pop_loss_val_->setText(QStringLiteral("%1%").arg(st.loss_rate_pct, 0, 'f', 1));

    QString chan = QStringLiteral("UDP 打洞中");
    if (st.transport.mode == LinkMode::P2P_LAN) chan = QStringLiteral("UDP P2P (局域网)");
    else if (st.transport.mode == LinkMode::P2P_WAN) chan = QStringLiteral("UDP P2P");
    else if (st.transport.mode == LinkMode::RELAY) chan = QStringLiteral("UDP 中继");
    pop_channel_val_->setText(chan);

    // Strip port from active_remote_addr for clean IP display
    QString active_ip = QString::fromStdString(st.transport.active_remote_addr);
    int colon = active_ip.indexOf(':');
    if (colon > 0) active_ip = active_ip.left(colon);
    if (!active_ip.isEmpty()) pop_host_ip_val_->setText(active_ip);
    else if (!remote_pub_ip_.isEmpty()) pop_host_ip_val_->setText(remote_pub_ip_);

    uint8_t disp_codec = (st.active_codec == CODEC_H265 || (has_stream_meta_ && stream_meta_.codec_type == CODEC_H265))
        ? CODEC_H265 : CODEC_H264;
    QString dec_str = st.is_hw_decoder ? QStringLiteral("硬解") : QStringLiteral("软解");
    if (has_stream_meta_) {
        QString enc_str = stream_meta_.is_hw_encoder ? QStringLiteral("硬编") : QStringLiteral("软编");
        pop_codec_hw_val_->setText(QStringLiteral("%1/%2").arg(enc_str, dec_str));
        pop_codec_mode_val_->setText(disp_codec == CODEC_H265 ? QStringLiteral("H265") : QStringLiteral("H264"));
        QString cap = QStringLiteral("DXGI");
        if (stream_meta_.capture_type == CAPTURE_GDI) cap = QStringLiteral("GDI");
        else if (stream_meta_.capture_type == CAPTURE_SCK) cap = QStringLiteral("SCK");
        pop_capture_val_->setText(cap);
    } else {
        pop_codec_hw_val_->setText(QStringLiteral("硬编/%1").arg(dec_str));
        pop_codec_mode_val_->setText(disp_codec == CODEC_H265 ? QStringLiteral("H265") : QStringLiteral("H264"));
        pop_capture_val_->setText(QStringLiteral("DXGI / SCK"));
    }

    RepositionOverlays();
}

} // namespace openremote
