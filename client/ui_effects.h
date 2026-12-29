#pragma once

#include <QAbstractButton>
#include <QEasingCurve>
#include <QEvent>
#include <QGraphicsDropShadowEffect>
#include <QGraphicsOpacityEffect>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QVariantAnimation>
#include <QWidget>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dwmapi.h>
#endif

namespace openremote {

// Apply native OS rounded window corners & GPU-composited drop shadow + open/minimize spring transitions
// (Windows 11 DWMWA_WINDOW_CORNER_PREFERENCE + DwmExtendFrameIntoClientArea; macOS native NSWindow shadow).
inline void ApplyNativeWindowChrome(QWidget* win) {
    if (!win) return;
#ifdef _WIN32
    HWND hwnd = reinterpret_cast<HWND>(win->winId());
    if (!hwnd) return;
    // Windows 11 crisp 8px hardware rounded corners (DWMWCP_ROUND = 2, DWMWA_WINDOW_CORNER_PREFERENCE = 33)
    const DWORD corner_pref = 2;
    DwmSetWindowAttribute(hwnd, 33, &corner_pref, sizeof(corner_pref));
    // Subtle 1px DWM glass frame extension enables native Windows layered drop shadow + open/min/max spring animation
    const MARGINS margins = {0, 0, 0, 1};
    DwmExtendFrameIntoClientArea(hwnd, &margins);
#elif defined(__APPLE__)
    win->setAttribute(Qt::WA_MacShowFocusRect, false);
#endif
}

// Soft airy drop shadow matching modern light-mode floating cards & popovers
inline QGraphicsDropShadowEffect* ApplySoftShadow(
    QWidget* w, int blur = 22, int dy = 5, const QColor& color = QColor(15, 23, 42, 26))
{
    if (!w) return nullptr;
    auto* eff = new QGraphicsDropShadowEffect(w);
    eff->setBlurRadius(blur);
    eff->setOffset(0, dy);
    eff->setColor(color);
    w->setGraphicsEffect(eff);
    return eff;
}

// Smooth hover/press shadow elevation for cards and buttons (150ms OutCubic)
class HoverShadowFilter : public QObject {
public:
    HoverShadowFilter(QWidget* target,
                      int idle_blur, int hover_blur,
                      int idle_dy, int hover_dy,
                      const QColor& base_color,
                      int idle_alpha, int hover_alpha,
                      bool press_compress = false)
        : QObject(target),
          target_(target),
          idle_blur_(idle_blur),
          hover_blur_(hover_blur),
          idle_dy_(idle_dy),
          hover_dy_(hover_dy),
          base_color_(base_color),
          idle_alpha_(idle_alpha),
          hover_alpha_(hover_alpha),
          press_compress_(press_compress)
    {
        shadow_ = new QGraphicsDropShadowEffect(target);
        ApplyT(0.0);
        target->setGraphicsEffect(shadow_);

        anim_ = new QVariantAnimation(this);
        anim_->setDuration(155);
        anim_->setEasingCurve(QEasingCurve::OutCubic);
        connect(anim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            cur_t_ = v.toDouble();
            ApplyT(cur_t_);
        });
        target->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject* obj, QEvent* ev) override {
        if (obj == target_ && target_ && target_->isEnabled()) {
            if (ev->type() == QEvent::Enter) {
                hovered_ = true;
                AnimateTo(1.0);
            } else if (ev->type() == QEvent::Leave) {
                hovered_ = false;
                pressed_ = false;
                AnimateTo(0.0);
            } else if (press_compress_ && ev->type() == QEvent::MouseButtonPress) {
                pressed_ = true;
                AnimateTo(0.25, 80);
            } else if (press_compress_ && ev->type() == QEvent::MouseButtonRelease) {
                pressed_ = false;
                AnimateTo(hovered_ ? 1.0 : 0.0, 120);
            }
        }
        return QObject::eventFilter(obj, ev);
    }

private:
    void AnimateTo(double end_val, int dur_ms = 155) {
        if (!anim_) return;
        anim_->stop();
        anim_->setDuration(dur_ms);
        anim_->setStartValue(cur_t_);
        anim_->setEndValue(end_val);
        anim_->start();
    }

    void ApplyT(double t) {
        if (!shadow_) return;
        double blur = idle_blur_ + (hover_blur_ - idle_blur_) * t;
        double dy = idle_dy_ + (hover_dy_ - idle_dy_) * t;
        int alpha = static_cast<int>(idle_alpha_ + (hover_alpha_ - idle_alpha_) * t);
        shadow_->setBlurRadius(blur);
        shadow_->setOffset(0.0, dy);
        QColor c = base_color_;
        c.setAlpha(std::clamp(alpha, 0, 255));
        shadow_->setColor(c);
    }

    QPointer<QWidget> target_;
    QPointer<QGraphicsDropShadowEffect> shadow_;
    QVariantAnimation* anim_ = nullptr;
    int idle_blur_ = 16;
    int hover_blur_ = 28;
    int idle_dy_ = 3;
    int hover_dy_ = 7;
    QColor base_color_{15, 23, 42};
    int idle_alpha_ = 16;
    int hover_alpha_ = 36;
    bool press_compress_ = false;
    bool hovered_ = false;
    bool pressed_ = false;
    double cur_t_ = 0.0;
};

inline void InstallCardHoverElevation(QWidget* card) {
    if (!card || card->property("_or_card_elev").toBool()) return;
    card->setProperty("_or_card_elev", true);
    new HoverShadowFilter(card, 18, 30, 4, 8, QColor(15, 23, 42), 18, 38, false);
}

inline void InstallPrimaryButtonGlow(QWidget* btn) {
    if (!btn || btn->property("_or_btn_elev").toBool()) return;
    btn->setProperty("_or_btn_elev", true);
    new HoverShadowFilter(btn, 10, 20, 2, 5, QColor(37, 99, 235), 48, 96, true);
}

// Smooth window opacity reveal (150ms OutCubic) when opening or restoring from tray
inline void AnimateWindowReveal(QWidget* win) {
    if (!win) return;
    win->setWindowOpacity(0.0);
    auto* anim = new QPropertyAnimation(win, "windowOpacity", win);
    anim->setDuration(150);
    anim->setEasingCurve(QEasingCurve::OutCubic);
    anim->setStartValue(0.0);
    anim->setEndValue(1.0);
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

// Smooth slide-in animation for floating popovers (preserves QGraphicsDropShadowEffect cleanly!)
inline void AnimatePopoverSlideIn(QWidget* pop, const QPoint& target_pos) {
    if (!pop) return;
    pop->move(target_pos.x(), target_pos.y() - 9);
    pop->show();
    pop->raise();
    auto* anim = new QPropertyAnimation(pop, "pos", pop);
    anim->setDuration(175);
    anim->setEasingCurve(QEasingCurve::OutCubic);
    anim->setStartValue(QPoint(target_pos.x(), target_pos.y() - 9));
    anim->setEndValue(target_pos);
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

// Smooth stacked-page cross-fade (cleans up QGraphicsOpacityEffect on finish so nested card shadows stay crisp)
inline void AnimatePageFadeIn(QWidget* page) {
    if (!page) return;
    auto* eff = new QGraphicsOpacityEffect(page);
    eff->setOpacity(0.0);
    page->setGraphicsEffect(eff);
    auto* anim = new QPropertyAnimation(eff, "opacity", eff);
    anim->setDuration(145);
    anim->setEasingCurve(QEasingCurve::OutCubic);
    anim->setStartValue(0.0);
    anim->setEndValue(1.0);
    QPointer<QWidget> safe_page(page);
    QObject::connect(anim, &QPropertyAnimation::finished, page, [safe_page]() {
        if (safe_page) safe_page->setGraphicsEffect(nullptr);
    });
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

// Crisp 2x HiDPI vector window control icons (shared across MainWindow & VideoWindow)
enum class ChromeIconKind {
    MenuLines,
    WinMin,
    WinMax,
    WinRestore,
    WinClose,
};

inline QIcon MakeChromeVectorIcon(ChromeIconKind kind, const QColor& color, int sz = 14) {
    const int dpr = 2;
    QPixmap pm(sz * dpr, sz * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    QPen pen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    switch (kind) {
    case ChromeIconKind::MenuLines: {
        qreal m = 2.0, e = sz - 2.0;
        p.drawLine(QPointF(m, sz * 0.25), QPointF(e, sz * 0.25));
        p.drawLine(QPointF(m, sz * 0.50), QPointF(e, sz * 0.50));
        p.drawLine(QPointF(m, sz * 0.75), QPointF(e, sz * 0.75));
        break;
    }
    case ChromeIconKind::WinMin: {
        qreal y = sz * 0.52;
        p.drawLine(QPointF(2.5, y), QPointF(sz - 2.5, y));
        break;
    }
    case ChromeIconKind::WinMax: {
        p.drawRoundedRect(QRectF(2.5, 2.5, sz - 5.0, sz - 5.0), 1.5, 1.5);
        break;
    }
    case ChromeIconKind::WinRestore: {
        p.drawRoundedRect(QRectF(2.2, 4.2, sz - 7.0, sz - 7.0), 1.3, 1.3);
        QPainterPath back;
        back.moveTo(4.6, 4.2);
        back.lineTo(4.6, 2.2);
        back.lineTo(sz - 2.2, 2.2);
        back.lineTo(sz - 2.2, sz - 4.8);
        back.lineTo(sz - 4.6, sz - 4.8);
        p.drawPath(back);
        break;
    }
    case ChromeIconKind::WinClose: {
        qreal m = 3.0;
        p.drawLine(QPointF(m, m), QPointF(sz - m, sz - m));
        p.drawLine(QPointF(sz - m, m), QPointF(m, sz - m));
        break;
    }
    }
    return QIcon(pm);
}

// Reusable crisp close button whose vector X turns white on red hover
class SmoothCloseButton : public QPushButton {
public:
    SmoothCloseButton(const char* css_class, int w, int h, QWidget* parent = nullptr)
        : QPushButton(parent),
          normal_icon_(MakeChromeVectorIcon(ChromeIconKind::WinClose, QColor(0x3A, 0x43, 0x52), 14)),
          hover_icon_(MakeChromeVectorIcon(ChromeIconKind::WinClose, QColor(0xFF, 0xFF, 0xFF), 14)) {
        setProperty("class", css_class);
        setFocusPolicy(Qt::NoFocus);
        setFixedSize(w, h);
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

} // namespace openremote
