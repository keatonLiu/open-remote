#pragma once

#include <QString>

namespace uuremote {

inline QString GetUURemoteLightStyleSheet() {
    return QStringLiteral(R"(
QMainWindow, QWidget {
    background-color: #FFFFFF;
    color: #1F2329;
    font-family: "Microsoft YaHei UI", "PingFang SC", "Segoe UI", sans-serif;
    font-size: 13px;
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

QPushButton.TopIconBtn {
    background-color: transparent;
    color: #4E5969;
    border: none;
    border-radius: 7px;
    padding: 5px 9px;
    font-size: 13px;
    font-weight: 500;
}

QPushButton.TopIconBtn:hover {
    background-color: #E7EDF6;
    color: #111827;
}

/* ==================== Sidebar (Light Frost Grey-Blue) ==================== */
#Sidebar {
    background-color: #F4F6FA;
    border-right: 1px solid #EAEEF4;
}

QLabel.GroupHeader {
    color: #3D4655;
    font-size: 13px;
    font-weight: 600;
    padding: 6px 8px 4px 8px;
    background: transparent;
}

QPushButton.NavBtn {
    background-color: transparent;
    color: #2E3646;
    border: none;
    border-radius: 8px;
    padding: 8px 12px;
    text-align: left;
    font-size: 13px;
    font-weight: 500;
}

QPushButton.NavBtn:hover {
    background-color: #E9EFF8;
    color: #111827;
}

QPushButton.NavBtn[active="true"] {
    background-color: #E2ECF9;
    color: #1D63DB;
    font-weight: 600;
}

/* ==================== Cards & Hero Preview ==================== */
QFrame.Card {
    background-color: #FFFFFF;
    border: 1px solid #E8ECF3;
    border-radius: 12px;
}

QFrame.SubCard {
    background-color: #F8FAFD;
    border: 1px solid #E6EBF3;
    border-radius: 10px;
}

QFrame.SubCard:hover {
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
    border: 1px solid #E6EAF2;
    border-radius: 12px;
}

QLabel.CardTitle {
    color: #181D26;
    font-size: 17px;
    font-weight: 700;
    background: transparent;
}

QLabel.SectionTitle {
    color: #374151;
    font-size: 13px;
    font-weight: 700;
    background: transparent;
}

QLabel.Muted {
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

QPushButton.PrimaryBtn {
    background-color: #2B75F3;
    color: #FFFFFF;
    border: none;
    border-radius: 6px;
    padding: 8px 20px;
    font-size: 13px;
    font-weight: 600;
}

QPushButton.PrimaryBtn:hover {
    background-color: #1D63DB;
}

QPushButton.PrimaryBtn:pressed {
    background-color: #1752BA;
}

QPushButton.SecondaryBtn {
    background-color: #FFFFFF;
    color: #2E3646;
    border: 1px solid #D5DCE7;
    border-radius: 6px;
    padding: 5px 12px;
    font-size: 12px;
    font-weight: 500;
}

QPushButton.SecondaryBtn:hover {
    background-color: #F3F6FB;
    border-color: #B4C2D8;
}

QPushButton.BannerBtn {
    background-color: #FFFFFF;
    color: #1F2329;
    border: 1px solid #C9D8EE;
    border-radius: 6px;
    padding: 4px 12px;
    font-size: 12px;
    font-weight: 500;
}

QPushButton.BannerBtn:hover {
    background-color: #F5F9FF;
    border-color: #2B75F3;
    color: #1D63DB;
}

QPushButton.HeroActionBtn {
    background-color: transparent;
    color: #2E3646;
    border: none;
    border-radius: 7px;
    padding: 8px 12px;
    font-size: 13px;
    font-weight: 500;
}

QPushButton.HeroActionBtn:hover {
    background-color: #F3F6FB;
    color: #1D63DB;
}

QPushButton.IconDotBtn {
    background-color: transparent;
    color: #4E5969;
    border: none;
    border-radius: 6px;
    font-size: 17px;
    font-weight: 700;
}

QPushButton.IconDotBtn:hover {
    background-color: #F0F3F8;
    color: #111827;
}

QPushButton.DangerBtn {
    background-color: #FFF1F2;
    color: #E11D48;
    border: 1px solid #FECDD3;
    border-radius: 6px;
    padding: 5px 11px;
    font-size: 12px;
    font-weight: 600;
}

QPushButton.DangerBtn:hover {
    background-color: #FFE4E6;
}

QPushButton.StarBtn {
    background-color: #FFFFFF;
    color: #9CA3AF;
    border: 1px solid #DCE2EC;
    border-radius: 6px;
    padding: 4px 9px;
    font-size: 14px;
}

QPushButton.StarBtn[starred="true"] {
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
    spacing: 6px;
    color: #374151;
    background: transparent;
    font-size: 12px;
}

QCheckBox::indicator {
    width: 15px;
    height: 15px;
    border-radius: 4px;
    border: 1px solid #C5CFE0;
    background-color: #FFFFFF;
}

QCheckBox::indicator:checked {
    background-color: #2B75F3;
    border-color: #2B75F3;
}

/* ==================== Video Top Docked Bar + Latency Popover + Control Center ==================== */
#FloatingHubBar {
    background-color: rgba(235, 239, 246, 245);
    border: 1px solid #D4DCE8;
    border-top: none;
    border-bottom-left-radius: 14px;
    border-bottom-right-radius: 14px;
}

#LatencyPopover, #ControlCenterPanel {
    background-color: #FFFFFF;
    border: 1px solid #E2E8F0;
    border-radius: 14px;
}

QPushButton.TabScrBtn {
    background-color: transparent;
    color: #4E5969;
    border: none;
    border-radius: 8px;
    padding: 5px 11px;
    font-size: 12px;
    font-weight: 600;
}

QPushButton.TabScrBtn:hover {
    background-color: rgba(255, 255, 255, 165);
    color: #111827;
}

QPushButton.TabScrBtn:checked {
    background-color: #FFFFFF;
    color: #111827;
    border: 1px solid #DCE3EE;
}

QFrame#SignalTimerPill {
    background-color: rgba(215, 222, 233, 185);
    border-radius: 10px;
}

QFrame#SignalTimerPill:hover {
    background-color: #CED7E6;
}

QPushButton.HubBtn {
    background-color: transparent;
    color: #2E3646;
    border: none;
    border-radius: 9px;
    padding: 5px 10px;
    font-size: 12px;
    font-weight: 600;
}

QPushButton.HubBtn:hover {
    background-color: #DFE7F3;
    color: #1D63DB;
}

QPushButton.SegBtn {
    background-color: #F4F6FA;
    color: #4E5969;
    border: 1px solid #E2E8F0;
    border-radius: 7px;
    padding: 5px 8px;
    font-size: 12px;
    font-weight: 600;
}

QPushButton.SegBtn:hover {
    border-color: #B4C8EE;
    color: #1D63DB;
}

QPushButton.SegBtn:checked {
    background-color: #EBF3FF;
    color: #1D63DB;
    border: 1px solid #2B75F3;
}

QPushButton.TileBtn {
    background-color: #F6F8FC;
    color: #2E3646;
    border: 1px solid #E2E8F0;
    border-radius: 10px;
    padding: 9px 6px;
    font-size: 12px;
    font-weight: 600;
}

QPushButton.TileBtn:hover {
    background-color: #EDF3FC;
    border-color: #B6CCF2;
}

QPushButton.TileBtn:checked {
    background-color: #E8F1FF;
    color: #1D63DB;
    border: 1px solid #2B75F3;
}

QPushButton.TileDangerBtn {
    background-color: #FFF1F2;
    color: #E11D48;
    border: 1px solid #FECDD3;
    border-radius: 10px;
    padding: 9px 6px;
    font-size: 12px;
    font-weight: 700;
}

QPushButton.TileDangerBtn:hover {
    background-color: #FFE4E6;
}
)");
}

inline QString GetUURemoteDarkStyleSheet() {
    return GetUURemoteLightStyleSheet();
}

} // namespace uuremote
