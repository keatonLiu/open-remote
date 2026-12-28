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

/* ==================== Sidebar (Light Frost Grey-Blue) ==================== */
#Sidebar {
    background-color: #F4F6FA;
    border-right: 1px solid #E6EAF2;
}

#BrandTitle {
    color: #1A1F29;
    font-size: 16px;
    font-weight: 700;
}

QLabel.GroupHeader {
    color: #4E5969;
    font-size: 13px;
    font-weight: 700;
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
    background-color: #EAEFF7;
    color: #111827;
}

QPushButton.NavBtn[active="true"] {
    background-color: #E3ECF8;
    color: #1D63DB;
    font-weight: 700;
    border-left: 3px solid #2B75F3;
}

/* ==================== Cards & Hero Preview ==================== */
QFrame.Card {
    background-color: #FFFFFF;
    border: 1px solid #E6EAF2;
    border-radius: 12px;
}

QFrame.SubCard {
    background-color: #F8FAFD;
    border: 1px solid #E6EAF2;
    border-radius: 10px;
}

QFrame.SubCard:hover {
    border-color: #B8D0F8;
    background-color: #F3F8FF;
}

QFrame#InfoBanner {
    background-color: #E3F0FF;
    border: none;
    border-radius: 8px;
}

QFrame#HeroCard {
    background-color: #FFFFFF;
    border: 1px solid #E5EAF2;
    border-radius: 12px;
}

QFrame#HeroBackdrop {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:1,
        stop:0 #384459, stop:0.45 #5E4E4B, stop:1 #242E3F);
    border-top-left-radius: 11px;
    border-top-right-radius: 11px;
}

QLabel.OnlinePill {
    background-color: #1A1E24;
    color: #FFFFFF;
    border-radius: 11px;
    padding: 3px 10px;
    font-size: 12px;
    font-weight: 700;
}

QLabel.OfflinePill {
    background-color: #E5E7EB;
    color: #6B7280;
    border-radius: 11px;
    padding: 3px 10px;
    font-size: 12px;
    font-weight: 700;
}

QLabel.CardTitle {
    color: #181D26;
    font-size: 18px;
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
    color: #7B8597;
    font-size: 12px;
    background: transparent;
}

QLabel#DeviceIdLabel {
    color: #1D63DB;
    font-family: "Consolas", "SF Mono", "Menlo", monospace;
    font-size: 22px;
    font-weight: 800;
    letter-spacing: 1.5px;
    background: transparent;
}

/* ==================== Inputs & Buttons ==================== */
QLineEdit, QSpinBox, QComboBox {
    background-color: #F7F9FC;
    color: #1F2329;
    border: 1px solid #D8DFE9;
    border-radius: 8px;
    padding: 7px 11px;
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
    border-radius: 8px;
    padding: 8px 20px;
    font-size: 14px;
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
    border-radius: 7px;
    padding: 5px 12px;
    font-weight: 500;
}

QPushButton.SecondaryBtn:hover {
    background-color: #F3F6FB;
    border-color: #B4C2D8;
}

QPushButton.HeroActionBtn {
    background-color: transparent;
    color: #2E3646;
    border: none;
    border-radius: 6px;
    padding: 8px 14px;
    font-size: 13px;
    font-weight: 500;
}

QPushButton.HeroActionBtn:hover {
    background-color: #F2F5FA;
    color: #1D63DB;
}

QPushButton.DangerBtn {
    background-color: #FFF1F2;
    color: #E11D48;
    border: 1px solid #FECDD3;
    border-radius: 7px;
    padding: 5px 12px;
    font-weight: 600;
}

QPushButton.DangerBtn:hover {
    background-color: #FFE4E6;
}

QPushButton.StarBtn {
    background-color: #FFFFFF;
    color: #9CA3AF;
    border: 1px solid #DCE2EC;
    border-radius: 7px;
    padding: 4px 9px;
    font-size: 14px;
}

QPushButton.StarBtn[starred="true"] {
    color: #F59E0B;
    border-color: #FCD34D;
    background-color: #FFFBEB;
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
}

QCheckBox::indicator {
    width: 16px;
    height: 16px;
    border-radius: 4px;
    border: 1px solid #C5CFE0;
    background-color: #FFFFFF;
}

QCheckBox::indicator:checked {
    background-color: #2B75F3;
    border-color: #2B75F3;
}

/* ==================== Video Top Floating Bar + Latency Popover + Control Center ==================== */
#FloatingHubBar {
    background-color: rgba(242, 245, 250, 240);
    border: 1px solid #D5DCE7;
    border-radius: 18px;
}

#LatencyPopover, #ControlCenterPanel {
    background-color: rgba(255, 255, 255, 250);
    border: 1px solid #DCE3EE;
    border-radius: 14px;
}

QPushButton.TabScrBtn {
    background-color: transparent;
    color: #4B5563;
    border: none;
    border-radius: 10px;
    padding: 4px 10px;
    font-size: 12px;
    font-weight: 600;
}

QPushButton.TabScrBtn:hover {
    background-color: rgba(255, 255, 255, 160);
    color: #111827;
}

QPushButton.TabScrBtn:checked {
    background-color: #FFFFFF;
    color: #111827;
    border: 1px solid #DCE3EE;
}

QPushButton.SignalCapsuleBtn {
    background-color: rgba(226, 232, 240, 175);
    color: #334155;
    border: none;
    border-radius: 12px;
    padding: 3px 10px;
    font-family: "Consolas", "SF Mono", monospace;
    font-size: 12px;
    font-weight: 600;
}

QPushButton.SignalCapsuleBtn:hover {
    background-color: #DCE5F2;
}

QPushButton.HubBtn {
    background-color: transparent;
    color: #2E3646;
    border: none;
    border-radius: 12px;
    padding: 4px 10px;
    font-size: 12px;
    font-weight: 600;
}

QPushButton.HubBtn:hover {
    background-color: #E2E9F4;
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

// Keep alias for backward compatibility
inline QString GetUURemoteDarkStyleSheet() {
    return GetUURemoteLightStyleSheet();
}

} // namespace uuremote
