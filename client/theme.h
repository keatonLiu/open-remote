#pragma once

#include <QString>

namespace uuremote {

inline QString GetUURemoteDarkStyleSheet() {
    return QStringLiteral(R"(
QMainWindow, QWidget {
    background-color: #0C1017;
    color: #E8EFFA;
    font-family: "Microsoft YaHei UI", "PingFang SC", "Segoe UI", sans-serif;
    font-size: 13px;
}

#Sidebar {
    background-color: #111723;
    border-right: 1px solid #1C2638;
}

#BrandTitle {
    color: #00DFA2;
    font-size: 21px;
    font-weight: 800;
    letter-spacing: 0.8px;
}

#BrandSub {
    color: #6E819C;
    font-size: 11px;
}

QPushButton.NavBtn {
    background-color: transparent;
    color: #93A6C0;
    border: none;
    border-radius: 10px;
    padding: 11px 14px;
    text-align: left;
    font-size: 14px;
    font-weight: 500;
}

QPushButton.NavBtn:hover {
    background-color: #182233;
    color: #FFFFFF;
}

QPushButton.NavBtn[active="true"] {
    background-color: rgba(0, 223, 162, 0.14);
    color: #00DFA2;
    font-weight: 700;
    border-left: 3px solid #00DFA2;
}

QFrame.Card {
    background-color: #151D2B;
    border: 1px solid #223047;
    border-radius: 14px;
}

QFrame.SubCard {
    background-color: #101622;
    border: 1px solid #1E2C42;
    border-radius: 11px;
}

QFrame.SubCard:hover {
    border-color: #2E486B;
}

QLabel.CardTitle {
    color: #FFFFFF;
    font-size: 16px;
    font-weight: 700;
}

QLabel.SectionTitle {
    color: #C7D6EA;
    font-size: 13px;
    font-weight: 700;
}

QLabel.Muted {
    color: #7E91AD;
    font-size: 12px;
}

QLabel#DeviceIdLabel {
    color: #00DFA2;
    font-family: "Consolas", "SF Mono", "Menlo", monospace;
    font-size: 26px;
    font-weight: 800;
    letter-spacing: 2px;
}

QLineEdit, QSpinBox, QComboBox {
    background-color: #0B1019;
    color: #EDF3FC;
    border: 1px solid #25354F;
    border-radius: 8px;
    padding: 8px 12px;
    selection-background-color: #00DFA2;
    selection-color: #071514;
}

QLineEdit:focus, QSpinBox:focus, QComboBox:focus {
    border: 1px solid #00DFA2;
}

QComboBox::drop-down {
    border: none;
    width: 22px;
}

QComboBox QAbstractItemView {
    background-color: #151D2B;
    color: #E6EDF7;
    border: 1px solid #2A3B58;
    selection-background-color: #00DFA2;
    selection-color: #081217;
}

QPushButton.PrimaryBtn {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #00E5A8, stop:1 #00C2B8);
    color: #061414;
    border: none;
    border-radius: 9px;
    padding: 9px 18px;
    font-size: 14px;
    font-weight: 700;
}

QPushButton.PrimaryBtn:hover {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #26F5BC, stop:1 #16D6CC);
}

QPushButton.PrimaryBtn:pressed {
    background-color: #00BA8A;
}

QPushButton.SecondaryBtn {
    background-color: #1D293C;
    color: #D9E4F5;
    border: 1px solid #2C3D57;
    border-radius: 8px;
    padding: 6px 12px;
    font-weight: 600;
}

QPushButton.SecondaryBtn:hover {
    background-color: #263650;
    border-color: #3D557A;
}

QPushButton.DangerBtn {
    background-color: rgba(244, 63, 94, 0.16);
    color: #FB7185;
    border: 1px solid rgba(244, 63, 94, 0.45);
    border-radius: 8px;
    padding: 6px 12px;
    font-weight: 600;
}

QPushButton.DangerBtn:hover {
    background-color: rgba(244, 63, 94, 0.30);
}

QPushButton.StarBtn {
    background-color: transparent;
    color: #6B7E99;
    border: 1px solid #25344D;
    border-radius: 7px;
    padding: 4px 9px;
    font-size: 14px;
}

QPushButton.StarBtn[starred="true"] {
    color: #FBBF24;
    border-color: rgba(251, 191, 36, 0.5);
    background-color: rgba(251, 191, 36, 0.12);
}

QScrollArea {
    border: none;
    background-color: transparent;
}

QScrollBar:vertical {
    background: transparent;
    width: 7px;
    margin: 2px;
}

QScrollBar::handle:vertical {
    background: #283852;
    border-radius: 3px;
    min-height: 24px;
}

QPlainTextEdit {
    background-color: #0A0F17;
    color: #B4C4DA;
    border: 1px solid #223047;
    border-radius: 8px;
    font-family: "Consolas", "SF Mono", monospace;
    font-size: 12px;
    padding: 8px;
}

QCheckBox {
    spacing: 8px;
    color: #CFDCEF;
}

QCheckBox::indicator {
    width: 16px;
    height: 16px;
    border-radius: 4px;
    border: 1px solid #354A6B;
    background-color: #0D131E;
}

QCheckBox::indicator:checked {
    background-color: #00DFA2;
    border-color: #00DFA2;
}

/* ==================== Top-Right Floating Control Hub & Control Center ==================== */
#FloatingHubBar {
    background-color: rgba(17, 24, 37, 228);
    border: 1px solid rgba(56, 78, 112, 200);
    border-radius: 19px;
}

#ControlCenterPanel {
    background-color: rgba(16, 22, 34, 244);
    border: 1px solid #2C3E5B;
    border-radius: 14px;
}

QPushButton.HubBtn {
    background-color: rgba(34, 48, 71, 180);
    color: #DCE8F8;
    border: 1px solid rgba(64, 88, 125, 140);
    border-radius: 13px;
    padding: 4px 11px;
    font-size: 12px;
    font-weight: 600;
}

QPushButton.HubBtn:hover {
    background-color: rgba(48, 68, 100, 220);
    color: #FFFFFF;
}

QPushButton.HubAccentBtn {
    background-color: rgba(0, 223, 162, 0.18);
    color: #00DFA2;
    border: 1px solid rgba(0, 223, 162, 0.55);
    border-radius: 13px;
    padding: 4px 12px;
    font-size: 12px;
    font-weight: 700;
}

QPushButton.HubAccentBtn:hover {
    background-color: rgba(0, 223, 162, 0.30);
}

QPushButton.SegBtn {
    background-color: #111826;
    color: #96AAC5;
    border: 1px solid #24334C;
    border-radius: 7px;
    padding: 5px 8px;
    font-size: 12px;
    font-weight: 600;
}

QPushButton.SegBtn:hover {
    border-color: #3D567D;
    color: #FFFFFF;
}

QPushButton.SegBtn:checked {
    background-color: rgba(0, 223, 162, 0.18);
    color: #00DFA2;
    border: 1px solid #00DFA2;
}

QPushButton.TileBtn {
    background-color: #131B2A;
    color: #D2E0F2;
    border: 1px solid #25354E;
    border-radius: 10px;
    padding: 10px 6px;
    font-size: 12px;
    font-weight: 600;
}

QPushButton.TileBtn:hover {
    background-color: #1B273C;
    border-color: #3B547B;
}

QPushButton.TileBtn:checked {
    background-color: rgba(0, 223, 162, 0.18);
    color: #00DFA2;
    border: 1px solid #00DFA2;
}

QPushButton.TileDangerBtn {
    background-color: rgba(244, 63, 94, 0.14);
    color: #FB7185;
    border: 1px solid rgba(244, 63, 94, 0.40);
    border-radius: 10px;
    padding: 10px 6px;
    font-size: 12px;
    font-weight: 700;
}

QPushButton.TileDangerBtn:hover {
    background-color: rgba(244, 63, 94, 0.28);
}
)");
}

} // namespace uuremote
