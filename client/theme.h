#pragma once

#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>
#include <QProxyStyle>
#include <QString>
#include <QStyleOption>

namespace uuremote {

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

// Custom QProxyStyle to draw crisp rounded checkboxes WITH a clean anti-aliased white checkmark
class OpenRemoteStyle : public QProxyStyle {
public:
    OpenRemoteStyle() : QProxyStyle("fusion") {}

    void drawPrimitive(PrimitiveElement elem, const QStyleOption* opt,
                       QPainter* p, const QWidget* widget = nullptr) const override {
        if (elem == PE_IndicatorCheckBox && opt) {
            p->save();
            p->setRenderHint(QPainter::Antialiasing, true);

            const QRectF box = QRectF(opt->rect).adjusted(1.0, 1.0, -1.0, -1.0);
            const bool checked = (opt->state & State_On);
            const bool hovered = (opt->state & State_MouseOver);
            const bool enabled = (opt->state & State_Enabled);

            if (checked) {
                QColor fill = enabled ? QColor(43, 117, 243) : QColor(147, 197, 253);
                p->setPen(Qt::NoPen);
                p->setBrush(fill);
                p->drawRoundedRect(box, 4.0, 4.0);

                // Crisp white checkmark
                QPen tickPen(Qt::white, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
                p->setPen(tickPen);
                QPainterPath tick;
                tick.moveTo(box.left() + box.width() * 0.22, box.top() + box.height() * 0.52);
                tick.lineTo(box.left() + box.width() * 0.43, box.top() + box.height() * 0.73);
                tick.lineTo(box.left() + box.width() * 0.79, box.top() + box.height() * 0.28);
                p->drawPath(tick);
            } else {
                p->setBrush(enabled ? QColor(255, 255, 255) : QColor(243, 244, 246));
                p->setPen(QPen(hovered ? QColor(43, 117, 243) : QColor(197, 207, 224), 1.3));
                p->drawRoundedRect(box, 4.0, 4.0);
            }

            p->restore();
            return;
        }
        QProxyStyle::drawPrimitive(elem, opt, p, widget);
    }
};

inline QString GetUURemoteLightStyleSheet() {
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

#CentralRoot, #ContentStack, QWidget[page="true"] {
    background-color: #FFFFFF;
}

/* ==================== Unified Top Window Header ==================== */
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
    border-radius: 7px;
    padding: 5px 10px;
    font-size: 13px;
    font-weight: 500;
}

QPushButton[class="TopIconBtn"]:hover {
    background-color: #E7EDF6;
    color: #111827;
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
    border-radius: 6px;
    padding: 7px 18px;
    font-size: 13px;
    font-weight: 600;
}

QPushButton[class="PrimaryBtn"]:hover {
    background-color: #1D63DB;
}

QPushButton[class="PrimaryBtn"]:pressed {
    background-color: #1752BA;
}

QPushButton[class="SecondaryBtn"] {
    background-color: #FFFFFF;
    color: #2E3646;
    border: 1px solid #D5DCE7;
    border-radius: 6px;
    padding: 5px 12px;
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
#FloatingHubBar {
    background-color: rgba(235, 239, 246, 246);
    border: 1px solid #CFD8E6;
    border-top: none;
    border-bottom-left-radius: 14px;
    border-bottom-right-radius: 14px;
}

#LatencyPopover, #ControlCenterPanel {
    background-color: #FFFFFF;
    border: 1px solid #D8E0EC;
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
    background-color: rgba(215, 222, 233, 195);
    border-radius: 10px;
}

QFrame#SignalTimerPill:hover {
    background-color: #CED7E6;
}

QPushButton[class="HubBtn"] {
    background-color: transparent;
    color: #2E3646;
    border: none;
    border-radius: 9px;
    padding: 5px 10px;
    font-size: 12px;
    font-weight: 600;
}

QPushButton[class="HubBtn"]:hover {
    background-color: #DFE7F3;
    color: #1D63DB;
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

inline QString GetUURemoteDarkStyleSheet() {
    return GetUURemoteLightStyleSheet();
}

} // namespace uuremote
