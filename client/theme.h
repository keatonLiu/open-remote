#pragma once

#include <algorithm>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QEasingCurve>
#include <QEvent>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QPointer>
#include <QPolygonF>
#include <QProxyStyle>
#include <QPushButton>
#include <QSpinBox>
#include <QString>
#include <QStyleHints>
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

// Lets the page scroll when the wheel passes over an unfocused input, instead of silently changing its value
class WheelPassThroughFilter : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* obj, QEvent* ev) override {
        auto* w = qobject_cast<QWidget*>(obj);
        if (ev->type() == QEvent::Wheel && w && !w->hasFocus()) {
            ev->ignore();
            return true;
        }
        return QObject::eventFilter(obj, ev);
    }
};

// Vector drop-down chevron for QComboBox (QSS can only draw this arrow from an image file)
class ComboChevron : public QWidget {
public:
    explicit ComboChevron(QComboBox* combo) : QWidget(combo) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFixedSize(12, 12);
        combo->installEventFilter(this);
        Reposition();
        show();
    }

protected:
    bool eventFilter(QObject* obj, QEvent* ev) override {
        if (ev->type() == QEvent::Resize || ev->type() == QEvent::Show) Reposition();
        return QWidget::eventFilter(obj, ev);
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(QColor(107, 114, 122), 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolyline(QPolygonF() << QPointF(2.0, 4.2) << QPointF(6.0, 8.0) << QPointF(10.0, 4.2));
    }

private:
    void Reposition() {
        move(parentWidget()->width() - width() - 9, (parentWidget()->height() - height()) / 2);
    }
};

// Custom QProxyStyle:
// 1. Draws crisp rounded checkboxes WITH a smooth animated white checkmark stroke.
// 2. Gives every button smooth 140ms OutCubic animated hover shading.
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
        } else if (qobject_cast<QSpinBox*>(widget) || qobject_cast<QComboBox*>(widget)) {
            if (!widget->property("_or_input_hooked").toBool()) {
                widget->setProperty("_or_input_hooked", true);
                widget->setFocusPolicy(Qt::StrongFocus);
                widget->installEventFilter(new WheelPassThroughFilter(widget));
                if (auto* spin = qobject_cast<QSpinBox*>(widget)) {
                    spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
                } else if (auto* combo = qobject_cast<QComboBox*>(widget)) {
                    new ComboChevron(combo);
                }
            }
        }
    }

    int styleHint(StyleHint hint, const QStyleOption* opt = nullptr, const QWidget* widget = nullptr,
                  QStyleHintReturn* ret = nullptr) const override {
        if (hint == SH_ToolTip_WakeUpDelay) return 350; // ms
        return QProxyStyle::styleHint(hint, opt, widget, ret);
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
                } else if (cls == "HeroActionBtn" || cls == "TopIconBtn" || cls == "HubBtn" || cls == "HubIconBtn") {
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
            t = std::clamp(t, 0.0, 1.0);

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
    background-color: #F0F5F8;
    border: none;
}

#ContentStack {
    background-color: #F8FBFD;
    border: none;
    border-left: 1px solid #E8EBED;
    border-top: 1px solid #E8EBED;
    border-top-left-radius: 8px;
}

QWidget[page="true"] {
    background-color: transparent;
}

/* ==================== Unified Frameless Title Bar (Inside Window) ==================== */
#TopHeaderBar {
    background-color: #F0F5F8;
    border: none;
}

#BrandTitle {
    color: #161717;
    font-size: 13px;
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
    background-color: #E4E9EB;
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
    background-color: #E4E9EB;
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

/* ==================== Sidebar (same surface as the title bar) ==================== */
#Sidebar {
    background-color: #F0F5F8;
    border: none;
}

/* ==================== Cards & Hero Preview ==================== */
QFrame[class="Card"] {
    background-color: #FFFFFF;
    border: 1px solid #E3E8EB;
    border-radius: 8px;
}

QFrame[class="SettingCard"] {
    background-color: #FFFFFF;
    border: 1px solid #E3E8EB;
    border-radius: 4px;
}

QLabel[class="PageTitle"] {
    color: #1F2329;
    font-size: 24px;
    font-weight: 700;
    background: transparent;
}

QFrame[class="PageRule"] {
    background-color: #E3E8EB;
    border: none;
}

QLabel[class="SettingTitle"] {
    color: #1F2329;
    font-size: 14px;
    background: transparent;
}

QLabel[class="SettingText"] {
    color: #6B7178;
    font-size: 12px;
    background: transparent;
}

QLabel[class="SettingState"] {
    color: #1F2329;
    font-size: 14px;
    background: transparent;
}

QFrame[class="SettingCard"] QComboBox {
    background-color: #FFFFFF;
    border-color: #DFE2E4;
    border-radius: 4px;
    padding: 3px 10px;
}

QFrame[class="SubCard"] {
    background-color: #FFFFFF;
    border: 1px solid #E3E8EB;
    border-radius: 6px;
}

QFrame[class="SubCard"]:hover {
    border-color: #C4D6F5;
    background-color: #F4F8FF;
}

QFrame#InfoBanner {
    background-color: #E6F2FF;
    border: none;
    border-radius: 6px;
}

QFrame#HeroCard {
    background-color: #FFFFFF;
    border: 1px solid #DFE2E4;
    border-radius: 4px;
}

QLabel[class="CardTitle"] {
    color: #181D26;
    font-size: 16px;
    font-weight: 600;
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
    font-size: 18px;
    font-weight: 700;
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

QPushButton[class="HeroEnterBtn"] {
    background-color: transparent;
    color: #FFFFFF;
    border: none;
    border-radius: 6px;
    padding: 6px 16px;
    font-size: 16px;
}

QPushButton[class="HeroEnterBtn"]:hover {
    background-color: rgba(255, 255, 255, 46);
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

/* ==================== Prompts (message box, text input, download progress) ==================== */
QMessageBox, QInputDialog, QProgressDialog {
    background-color: #FFFFFF;
}

QMessageBox QLabel, QInputDialog QLabel, QProgressDialog QLabel {
    color: #1F2329;
    background: transparent;
}

QMessageBox QPushButton, QInputDialog QPushButton, QProgressDialog QPushButton {
    background-color: #FFFFFF;
    color: #1F2329;
    border: 1px solid #D8DFE9;
    border-radius: 7px;
    padding: 7px 18px;
}

QMessageBox QPushButton:hover, QInputDialog QPushButton:hover, QProgressDialog QPushButton:hover {
    background-color: #F4F8FF;
    border-color: #2B75F3;
}

QMessageBox QPushButton:default, QInputDialog QPushButton:default {
    background-color: #2B75F3;
    color: #FFFFFF;
    border-color: #2B75F3;
}

QMessageBox QPushButton:default:hover, QInputDialog QPushButton:default:hover {
    background-color: #1D63DB;
}

QProgressDialog QProgressBar {
    background-color: #E8EDF3;
    color: #1F2329;
    border: none;
    border-radius: 4px;
    min-height: 18px;
    text-align: center;
}

QProgressDialog QProgressBar::chunk {
    background-color: #8DB8FA;
    border-radius: 4px;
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
    margin: 0px;
}

QScrollBar:horizontal {
    background: transparent;
    height: 6px;
    margin: 0px;
}

QScrollBar::handle {
    background: #D3D9DD;
    border-radius: 3px;
}

QScrollBar::handle:hover {
    background: #B8C0C6;
}

QScrollBar::handle:vertical {
    min-height: 24px;
}

QScrollBar::handle:horizontal {
    min-width: 24px;
}

QScrollBar::add-line, QScrollBar::sub-line {
    width: 0px;
    height: 0px;
}

QScrollBar::add-page, QScrollBar::sub-page {
    background: transparent;
}

QToolTip {
    background-color: #FFFFFF;
    color: #161717;
    border: 1px solid #DFE2E4;
    padding: 4px 6px;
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

QSlider {
    background: transparent;
    min-height: 20px;
}

QSlider::groove:horizontal {
    height: 4px;
    border-radius: 2px;
    background: #DDE3EA;
}

QSlider::sub-page:horizontal {
    height: 4px;
    border-radius: 2px;
    background: #2B75F3;
}

QSlider::handle:horizontal {
    width: 14px;
    height: 14px;
    margin: -5px 0px;
    border-radius: 7px;
    background: #2B75F3;
}

QSlider::sub-page:horizontal:disabled, QSlider::handle:horizontal:disabled {
    background: #C5CCD6;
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

// The style sheet is a light theme with dark text. Without a palette of our own, everything it does not cover
// (message boxes, dialogs, plain buttons) turns black when the system is in dark mode.
inline void ApplyLightAppearance(QApplication& app) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    app.styleHints()->setColorScheme(Qt::ColorScheme::Light); // native title bars and file dialogs too
#endif
    QPalette pal;
    auto set = [&pal](QPalette::ColorRole role, const char* normal, const char* disabled) {
        pal.setColor(QPalette::All, role, QColor(normal));
        pal.setColor(QPalette::Disabled, role, QColor(disabled));
    };
    set(QPalette::Window, "#FFFFFF", "#FFFFFF");
    set(QPalette::WindowText, "#1F2329", "#A3ABB6");
    set(QPalette::Base, "#FFFFFF", "#F7F9FC");
    set(QPalette::AlternateBase, "#F7F9FC", "#F7F9FC");
    set(QPalette::Text, "#1F2329", "#A3ABB6");
    set(QPalette::PlaceholderText, "#98A2B0", "#C0C7D0");
    set(QPalette::Button, "#F7F9FC", "#F3F4F6");
    set(QPalette::ButtonText, "#1F2329", "#A3ABB6");
    set(QPalette::BrightText, "#FFFFFF", "#FFFFFF");
    set(QPalette::ToolTipBase, "#FFFFFF", "#FFFFFF");
    set(QPalette::ToolTipText, "#161717", "#161717");
    set(QPalette::Highlight, "#2B75F3", "#C5CFE0");
    set(QPalette::HighlightedText, "#FFFFFF", "#FFFFFF");
    set(QPalette::Link, "#1D63DB", "#A3ABB6");
    set(QPalette::LinkVisited, "#1D63DB", "#A3ABB6");
    set(QPalette::Light, "#FFFFFF", "#FFFFFF");
    set(QPalette::Midlight, "#F0F3F7", "#F0F3F7");
    set(QPalette::Mid, "#C5CCD6", "#C5CCD6");
    set(QPalette::Dark, "#A3ABB6", "#A3ABB6");
    set(QPalette::Shadow, "#6B727A", "#6B727A");
    app.setPalette(pal);
}

inline QString GetOpenRemoteDarkStyleSheet() {
    return GetOpenRemoteLightStyleSheet();
}

} // namespace openremote
