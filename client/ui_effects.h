#pragma once

#include <QAbstractButton>
#include <QEasingCurve>
#include <QEvent>
#include <QGraphicsDropShadowEffect>
#include <QGraphicsOpacityEffect>
#include <QPainter>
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

} // namespace openremote
