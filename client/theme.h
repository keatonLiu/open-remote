#pragma once

#include <algorithm>
#include <QCheckBox>
#include <QEasingCurve>
#include <QEvent>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QPolygonF>
#include <QProxyStyle>
#include <QPushButton>
#include <QString>
#include <QStyleOption>
#include <QStyleOptionButton>
#include <QVariantAnimation>

namespace openremote {

// Multi-DPI crisp vector application icon (Taskbar, Titlebar, Alt+Tab, Dock)
inline QIcon CreateAppIcon() {
    QIcon icon;
    const int sizes[] = {16, 24, 32, 48, 64, 128, 256};
    for (int sz : sizes) {
        QPixmap pm(sz, sz);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);

        const qreal s = static_cast<qreal>(sz);
        // Blue rounded-square squircle background
        QLinearGradient bg(0, 0, s, s);
        bg.setColorAt(0.0, QColor(43, 117, 243));
        bg.setColorAt(1.0, QColor(24, 88, 214));
        p.setPen(Qt::NoPen);
        p.setBrush(bg);
        p.drawRoundedRect(QRectF(s * 0.04, s * 0.04, s * 0.92, s * 0.92), s * 0.22, s * 0.22);

        // Crisp white & sky-blue geometric wings inside
        QPolygonF leftWing;
        leftWing << QPointF(s * 0.20, s * 0.28)
                 << QPointF(s * 0.56, s * 0.46)
                 << QPointF(s * 0.40, s * 0.80);
        p.setBrush(Qt::white);
        p.drawPolygon(leftWing);

        QPolygonF rightWing;
        rightWing << QPointF(s * 0.82, s * 0.22)
                  << QPointF(s * 0.56, s * 0.46)
                  << QPointF(s * 0.74, s * 0.74);
        p.setBrush(QColor(186, 224, 255));
        p.drawPolygon(rightWing);

        icon.addPixmap(pm);
    }
    return icon;
}

// Smooth 140ms OutCubic animated hover/press overlay filter installed automatically on QPushButtons
class SmoothHoverOverlayFilter : public QObject {
public:
    explicit SmoothHoverOverlayFilter(QPushButton* btn) : QObject(btn), btn_(btn) {
        anim_ = new QVariantAnimation(this);
        anim_->setDuration(145);
        anim_->setEasingCurve(QEasingCurve::OutCubic);
        connect(anim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            if (btn_) {
                btn_->setProperty("_or_hover_t", v.toDouble());
                btn_->update();
            }
        });
        btn->setProperty("_or_hover_t", 0.0);
        btn->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject* obj, QEvent* ev) override {
        if (obj == btn_ && btn_) {
            if (ev->type() == QEvent::Enter && btn_->isEnabled()) {
                AnimateTo(1.0, 140);
            } else if (ev->type() == QEvent::Leave) {
                AnimateTo(0.0, 165);
            } else if (ev->type() == QEvent::Paint) {
                // Draw subtle active indicator bar on active sidebar NavBtn
                if (btn_->property("class").toString() == "NavBtn" && btn_->property("active").toBool()) {
                    // Let Qt paint the button first, then draw the crisp left blue pill indicator after!
                    return false;
                }
            }
        }
        return QObject::eventFilter(obj, ev);
    }

private:
    void AnimateTo(double end_v, int dur) {
        if (!btn_ || !anim_) return;
        double cur = btn_->property("_or_hover_t").toDouble();
        anim_->stop();
        anim_->setDuration(dur);
        anim_->setStartValue(cur);
        anim_->setEndValue(end_v);
        anim_->start();
    }

    QPointer<QPushButton> btn_;
    QVariantAnimation* anim_ = nullptr;
};

// Custom QProxyStyle:
// 1. Draws crisp rounded checkboxes WITH a smooth animated white checkmark stroke.
// 2. Gives every button smooth 140ms OutCubic animated hover shading + active sidebar blue pill indicator!
class OpenRemoteStyle : public QProxyStyle {
public:
    OpenRemoteStyle() : QProxyStyle("fusion") {}

    void polish(QWidget* widget) override {
        QProxyStyle::polish(widget);
        if (auto* cb = qobject_cast<QCheckBox*>(widget)) {
            if (!cb->property("_or_anim_hooked").toBool()) {
                cb->setProperty("_or_anim_hooked", true);
                cb->setProperty("_or_check_t", cb->isChecked() ? 1.0 : 0.0);
                auto* anim = new QVariantAnimation(cb);
                anim->setDuration(190);
                anim->setEasingCurve(QEasingCurve::OutCubic);
                QPointer<QCheckBox> safe_cb(cb);
                QObject::connect(anim, &QVariantAnimation::valueChanged, cb, [safe_cb](const QVariant& val) {
                    if (safe_cb) {
                        safe_cb->setProperty("_or_check_t", val.toDouble());
                        safe_cb->update();
                    }
                });
                QObject::connect(cb, &QCheckBox::toggled, cb, [safe_cb, anim](bool checked) {
                    if (!safe_cb) return;
                    double cur = safe_cb->property("_or_check_t").toDouble();
                    anim->stop();
                    anim->setStartValue(cur);
                    anim->setEndValue(checked ? 1.0 : 0.0);
                    anim->start();
                });
            }
        } else if (auto* btn = qobject_cast<QPushButton*>(widget)) {
            if (!btn->property("_or_hover_hooked").toBool()) {
                btn->setProperty("_or_hover_hooked", true);
                QString cls = btn->property("class").toString();
                if (!cls.isEmpty()) {
                    btn->setCursor(Qt::PointingHandCursor);
                    new SmoothHoverOverlayFilter(btn);
                }
            }
        }
    }

    void drawControl(ControlElement elem, const QStyleOption* opt,
                     QPainter* p, const QWidget* widget = nullptr) const override {
        QProxyStyle::drawControl(elem, opt, p, widget);
        if (elem == CE_PushButton && opt && widget) {
            QString cls = widget->property("class").toString();
            double ht = widget->property("_or_hover_t").toDouble();
            bool pressed = (opt->state & State_Sunken) != 0;

            // Smooth animated hover wash (bridges instant QSS states with fluid 140ms interpolation!)
            if (ht > 0.01 && widget->isEnabled()) {
                p->save();
                p->setRenderHint(QPainter::Antialiasing, true);
                p->setPen(Qt::NoPen);
                if (cls == "PrimaryBtn") {
                    QColor overlay = pressed ? QColor(12, 42, 110, 44) : QColor(255, 255, 255, static_cast<int>(26 * ht));
                    p->setBrush(overlay);
                    p->drawRoundedRect(QRectF(opt->rect), 7.0, 7.0);
                } else if (cls == "NavBtn" || cls == "HeroActionBtn" || cls == "TopIconBtn" || cls == "HubBtn" || cls == "HubIconBtn") {
                    qreal r = (cls == "TopIconBtn" || cls == "HubIconBtn" || cls == "HubBtn") ? 7.0 : 8.0;
                    p->setBrush(QColor(37, 99, 235, static_cast<int>(14 * ht)));
                    p->drawRoundedRect(QRectF(opt->rect), r, r);
                } else if (cls == "TileBtn" || cls == "SegBtn" || cls == "SecondaryBtn" || cls == "BannerBtn") {
                    qreal r = (cls == "TileBtn") ? 10.0 : 7.0;
                    p->setBrush(QColor(43, 117, 243, static_cast<int>(14 * ht)));
                    p->drawRoundedRect(QRectF(opt->rect).adjusted(0.5, 0.5, -0.5, -0.5), r, r);
                }
                p->restore();
            }

            // Iconic vertical blue pill indicator on active sidebar NavBtn (matches screenshot #2!)
            if (cls == "NavBtn" && widget->property("active").toBool()) {
                p->save();
                p->setRenderHint(QPainter::Antialiasing, true);
                p->setPen(Qt::NoPen);
                p->setBrush(QColor(43, 117, 243));
                qreal h = std::min<qreal>(18.0, opt->rect.height() - 14.0);
                qreal y = opt->rect.top() + (opt->rect.height() - h) * 0.5;
                p->drawRoundedRect(QRectF(opt->rect.left() + 2.0, y, 3.2, h), 1.6, 1.6);
                p->restore();
            }
        }
    }

    void drawPrimitive(PrimitiveElement elem, const QStyleOption* opt,
                       QPainter* p, const QWidget* widget = nullptr) const override {
        if (elem == PE_IndicatorCheckBox && opt) {
            p->save();
            p->setRenderHint(QPainter::Antialiasing, true);

            const QRectF box = QRectF(opt->rect).adjusted(1.0, 1.0, -1.0, -1.0);
            const bool checked = (opt->state & State_On);
            const bool hovered = (opt->state & State_MouseOver);
            const bool enabled = (opt->state & State_Enabled);

            double t = checked ? 1.0 : 0.0;
            if (widget && widget->property("_or_anim_hooked").toBool()) {
                t = widget->property("_or_check_t").toDouble();
            }
            t = std::max(0.0, std::min(1.0, t));

            // 1. Background fill smoothly fades white -> blue (#2B75F3) over t in [0, 0.55]
            double bg_t = std::min(1.0, t / 0.55);
            QColor base_bg = enabled ? QColor(255, 255, 255) : QColor(243, 244, 246);
            QColor target_bg = enabled ? QColor(43, 117, 243) : QColor(147, 197, 253);
            QColor fill(
                static_cast<int>(base_bg.red()   + (target_bg.red()   - base_bg.red())   * bg_t),
                static_cast<int>(base_bg.green() + (target_bg.green() - base_bg.green()) * bg_t),
                static_cast<int>(base_bg.blue()  + (target_bg.blue()  - base_bg.blue())  * bg_t));

            QColor base_bd = hovered ? QColor(43, 117, 243) : QColor(197, 207, 224);
            QColor border(
                static_cast<int>(base_bd.red()   + (target_bg.red()   - base_bd.red())   * bg_t),
                static_cast<int>(base_bd.green() + (target_bg.green() - base_bd.green()) * bg_t),
                static_cast<int>(base_bd.blue()  + (target_bg.blue()  - base_bd.blue())  * bg_t));

            p->setBrush(fill);
            p->setPen(QPen(border, 1.3));
            p->drawRoundedRect(box, 4.0, 4.0);

            // 2. Animated checkmark stroke draws smoothly from left -> bottom -> top-right over t in [0.20, 1.0]
            if (t > 0.20) {
                double p_tick = (t - 0.20) / 0.80;
                QPointF p0(box.left() + box.width() * 0.22, box.top() + box.height() * 0.52);
                QPointF p1(box.left() + box.width() * 0.43, box.top() + box.height() * 0.73);
                QPointF p2(box.left() + box.width() * 0.79, box.top() + box.height() * 0.28);

                QPainterPath tick;
                tick.moveTo(p0);
                const double split = 0.36;
                if (p_tick <= split) {
                    double k = p_tick / split;
                    tick.lineTo(p0 + (p1 - p0) * k);
                } else {
                    tick.lineTo(p1);
                    double k = (p_tick - split) / (1.0 - split);
                    tick.lineTo(p1 + (p2 - p1) * k);
                }

                QPen tickPen(QColor(255, 255, 255, static_cast<int>(255 * std::min(1.0, p_tick * 1.6))),
                             2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
                p->setPen(tickPen);
                p->setBrush(Qt::NoBrush);
                p->drawPath(tick);
            }

            p->restore();
            return;
        }
        QProxyStyle::drawPrimitive(elem, opt, p, widget);
    }
};

inline QString GetOpenRemoteLightStyleSheet() {
    // IMPORTANT: In Qt QSS, dynamic properties set via setProperty("class", "X")
    // MUST use attribute selectors [class="X"], NOT CSS dot syntax .X!
    return QStringLiteral(R"(
QMainWindow {
    background-color: #FFFFFF;
    color: #1F2329;
}

QWidget {
    color: #1F2329;
    font-family: "Microsoft YaHei UI", "PingFang SC", "Segoe UI", sans-serif;
    font-size: 13px;
}

#CentralRoot {
    background-color: #FFFFFF;
    border: 1px solid #E2E7F0;
}

#ContentStack, QWidget[page="true"] {
    background-color: #FFFFFF;
}

/* ==================== Unified Frameless Title Bar (Inside Window) ==================== */
#TopHeaderBar {
    background-color: #F4F6FA;
    border-bottom: 1px solid #EAEEF4;
}

#BrandTitle {
    color: #181D26;
    font-size: 15px;
    font-weight: 700;
    background: transparent;
}

QPushButton[class="TopIconBtn"] {
    background-color: transparent;
    color: #4E5969;
    border: none;
    border-radius: 6px;
    padding: 0px;
    font-size: 15px;
    font-weight: 500;
}

QPushButton[class="TopIconBtn"]:hover {
    background-color: #E7EDF6;
    color: #111827;
}

QPushButton[class="WinCtrlBtn"] {
    background-color: transparent;
    color: #4E5969;
    border: none;
    border-radius: 0px;
    font-size: 14px;
    font-weight: 500;
}

QPushButton[class="WinCtrlBtn"]:hover {
    background-color: #E5EBF5;
    color: #111827;
}

QPushButton[class="WinCloseBtn"] {
    background-color: transparent;
    color: #4E5969;
    border: none;
    border-radius: 0px;
    font-size: 15px;
    font-weight: 500;
}

QPushButton[class="WinCloseBtn"]:hover {
    background-color: #E81123;
    color: #FFFFFF;
}

/* ==================== Sidebar (Light Frost Grey-Blue) ==================== */
#Sidebar {
    background-color: #F4F6FA;
    border-right: 1px solid #EAEEF4;
}

QLabel[class="GroupHeader"] {
    color: #3D4655;
    font-size: 13px;
    font-weight: 600;
    padding: 4px 4px 4px 4px;
    background: transparent;
}

QPushButton[class="NavBtn"] {
    background-color: transparent;
    color: #2E3646;
    border: none;
    border-radius: 8px;
    padding: 8px 12px;
    text-align: left;
    font-size: 13px;
    font-weight: 500;
}

QPushButton[class="NavBtn"]:hover {
    background-color: #E9EFF8;
    color: #111827;
}

QPushButton[class="NavBtn"][active="true"] {
    background-color: #E2ECF9;
    color: #1D63DB;
    font-weight: 600;
}

/* ==================== Cards & Hero Preview ==================== */
QFrame[class="Card"] {
    background-color: #FFFFFF;
    border: 1px solid #E6EAF2;
    border-radius: 12px;
}

QFrame[class="SubCard"] {
    background-color: #F8FAFD;
    border: 1px solid #E5EBF3;
    border-radius: 10px;
}

QFrame[class="SubCard"]:hover {
    border-color: #C4D6F5;
    background-color: #F4F8FF;
}

QFrame#InfoBanner {
    background-color: #E6F2FF;
    border: none;
    border-radius: 9px;
}

QFrame#HeroCard {
    background-color: #FFFFFF;
    border: 1px solid #E3E8F1;
    border-radius: 12px;
}

QLabel[class="CardTitle"] {
    color: #181D26;
    font-size: 17px;
    font-weight: 700;
    background: transparent;
}

QLabel[class="SectionTitle"] {
    color: #374151;
    font-size: 13px;
    font-weight: 700;
    background: transparent;
}

QLabel[class="Muted"] {
    color: #86909C;
    font-size: 12px;
    background: transparent;
}

QLabel#DeviceIdLabel {
    color: #1D63DB;
    font-family: "Consolas", "SF Mono", "Menlo", monospace;
    font-size: 20px;
    font-weight: 800;
    letter-spacing: 1.2px;
    background: transparent;
    selection-background-color: #2B75F3;
    selection-color: #FFFFFF;
}

/* ==================== Inputs & Buttons ==================== */
QLineEdit, QSpinBox, QComboBox {
    background-color: #F7F9FC;
    color: #1F2329;
    border: 1px solid #D8DFE9;
    border-radius: 7px;
    padding: 6px 10px;
    min-height: 20px;
    selection-background-color: #2B75F3;
    selection-color: #FFFFFF;
}

QLineEdit:focus, QSpinBox:focus, QComboBox:focus {
    background-color: #FFFFFF;
    border: 1px solid #2B75F3;
}

QComboBox::drop-down {
    border: none;
    width: 22px;
}

QComboBox QAbstractItemView {
    background-color: #FFFFFF;
    color: #1F2329;
    border: 1px solid #D8DFE9;
    selection-background-color: #E8F1FF;
    selection-color: #1D63DB;
}

QPushButton[class="PrimaryBtn"] {
    background-color: #2B75F3;
    color: #FFFFFF;
    border: none;
    border-radius: 7px;
    padding: 7px 18px;
    font-size: 13px;
    font-weight: 600;
}

QPushButton[class="PrimaryBtn"]:hover {
    background-color: #2468E6;
}

QPushButton[class="PrimaryBtn"]:pressed {
    background-color: #1A56CC;
}

QPushButton[class="SecondaryBtn"] {
    background-color: #FFFFFF;
    color: #2E3646;
    border: 1px solid #D5DCE7;
    border-radius: 6px;
    padding: 6px 14px;
    min-height: 18px;
    font-size: 12px;
    font-weight: 500;
}

QPushButton[class="SecondaryBtn"]:hover {
    background-color: #F3F6FB;
    border-color: #B4C2D8;
}

QPushButton[class="BannerBtn"] {
    background-color: #FFFFFF;
    color: #1F2329;
    border: 1px solid #C9D8EE;
    border-radius: 6px;
    padding: 4px 12px;
    font-size: 12px;
    font-weight: 500;
}

QPushButton[class="BannerBtn"]:hover {
    background-color: #F5F9FF;
    border-color: #2B75F3;
    color: #1D63DB;
}

QPushButton[class="HeroActionBtn"] {
    background-color: transparent;
    color: #2E3646;
    border: none;
    border-radius: 7px;
    padding: 7px 12px;
    font-size: 13px;
    font-weight: 500;
}

QPushButton[class="HeroActionBtn"]:hover {
    background-color: #F3F6FB;
    color: #1D63DB;
}

QPushButton[class="IconDotBtn"] {
    background-color: transparent;
    color: #4E5969;
    border: none;
    border-radius: 6px;
    font-size: 17px;
    font-weight: 700;
}

QPushButton[class="IconDotBtn"]:hover {
    background-color: #F0F3F8;
    color: #111827;
}

QPushButton[class="DangerBtn"] {
    background-color: #FFF1F2;
    color: #E11D48;
    border: 1px solid #FECDD3;
    border-radius: 6px;
    padding: 5px 11px;
    font-size: 12px;
    font-weight: 600;
}

QPushButton[class="DangerBtn"]:hover {
    background-color: #FFE4E6;
}

QPushButton[class="StarBtn"] {
    background-color: #FFFFFF;
    color: #9CA3AF;
    border: 1px solid #DCE2EC;
    border-radius: 6px;
    padding: 4px 9px;
    font-size: 14px;
}

QPushButton[class="StarBtn"][starred="true"] {
    color: #F59E0B;
    border-color: #FCD34D;
    background-color: #FFFBEB;
}

QMenu {
    background-color: #FFFFFF;
    border: 1px solid #E2E8F0;
    border-radius: 8px;
    padding: 4px;
}

QMenu::item {
    padding: 7px 18px;
    border-radius: 5px;
    color: #1F2329;
}

QMenu::item:selected {
    background-color: #EDF4FF;
    color: #1D63DB;
}

QScrollArea {
    border: none;
    background-color: transparent;
}

QScrollBar:vertical {
    background: transparent;
    width: 6px;
}

QScrollBar::handle:vertical {
    background: #D0D7E2;
    border-radius: 3px;
    min-height: 24px;
}

QPlainTextEdit {
    background-color: #F8FAFD;
    color: #334155;
    border: 1px solid #E2E8F0;
    border-radius: 8px;
    font-family: "Consolas", "SF Mono", monospace;
    font-size: 12px;
    padding: 8px;
}

QCheckBox {
    spacing: 7px;
    color: #374151;
    background: transparent;
    font-size: 12px;
}

/* ==================== Video Top Docked Bar + Latency Popover + Control Center ==================== */
#VideoShell {
    background-color: #000000;
}

#VideoChromeBar {
    background-color: #E5E9F0;
    border: none;
}

#FloatingHubBar {
    background-color: #E5E9F0;
    border: 1px solid #D1D8E4;
    border-top: none;
    border-bottom-left-radius: 12px;
    border-bottom-right-radius: 12px;
}

#LatencyPopover, #ControlCenterPanel {
    background-color: #FFFFFF;
    border: 1px solid #DCE3EE;
    border-radius: 14px;
}

QPushButton[class="TabScrBtn"] {
    background-color: transparent;
    color: #4E5969;
    border: none;
    border-radius: 8px;
    padding: 5px 11px;
    font-size: 12px;
    font-weight: 600;
}

QPushButton[class="TabScrBtn"]:hover {
    background-color: rgba(255, 255, 255, 175);
    color: #111827;
}

QPushButton[class="TabScrBtn"]:checked {
    background-color: #FFFFFF;
    color: #111827;
    border: 1px solid #DCE3EE;
}

QFrame#SignalTimerPill {
    background-color: transparent;
    border-radius: 7px;
}

QFrame#SignalTimerPill:hover {
    background-color: #D7DDE8;
}

QFrame#SignalBadge {
    background-color: #B8C0CC;
    border-radius: 6px;
}

QPushButton[class="HubBtn"] {
    background-color: transparent;
    color: #1F2329;
    border: none;
    border-radius: 7px;
    padding: 4px 10px;
    font-size: 13px;
    font-weight: 500;
}

QPushButton[class="HubBtn"]:hover {
    background-color: #D7DDE8;
    color: #111827;
}

QPushButton[class="HubIconBtn"] {
    background-color: transparent;
    color: #374151;
    border: none;
    border-radius: 7px;
    padding: 0px;
}

QPushButton[class="HubIconBtn"]:hover {
    background-color: #D7DDE8;
}

QPushButton[class="VideoWinBtn"] {
    background-color: transparent;
    border: none;
    border-radius: 0px;
    padding: 0px;
}

QPushButton[class="VideoWinBtn"]:hover {
    background-color: #D5DCE8;
}

QPushButton[class="VideoWinCloseBtn"] {
    background-color: transparent;
    border: none;
    border-radius: 0px;
    padding: 0px;
}

QPushButton[class="VideoWinCloseBtn"]:hover {
    background-color: #E81123;
}

QPushButton[class="SegBtn"] {
    background-color: #F4F6FA;
    color: #4E5969;
    border: 1px solid #E2E8F0;
    border-radius: 7px;
    padding: 5px 8px;
    font-size: 12px;
    font-weight: 600;
}

QPushButton[class="SegBtn"]:hover {
    border-color: #B4C8EE;
    color: #1D63DB;
}

QPushButton[class="SegBtn"]:checked {
    background-color: #EBF3FF;
    color: #1D63DB;
    border: 1px solid #2B75F3;
}

QPushButton[class="TileBtn"] {
    background-color: #F6F8FC;
    color: #2E3646;
    border: 1px solid #E2E8F0;
    border-radius: 10px;
    padding: 9px 6px;
    font-size: 12px;
    font-weight: 600;
}

QPushButton[class="TileBtn"]:hover {
    background-color: #EDF3FC;
    border-color: #B6CCF2;
}

QPushButton[class="TileBtn"]:checked {
    background-color: #E8F1FF;
    color: #1D63DB;
    border: 1px solid #2B75F3;
}

QPushButton[class="TileDangerBtn"] {
    background-color: #FFF1F2;
    color: #E11D48;
    border: 1px solid #FECDD3;
    border-radius: 10px;
    padding: 9px 6px;
    font-size: 12px;
    font-weight: 700;
}

QPushButton[class="TileDangerBtn"]:hover {
    background-color: #FFE4E6;
}
)");
}

inline QString GetOpenRemoteDarkStyleSheet() {
    return GetOpenRemoteLightStyleSheet();
}

} // namespace openremote
