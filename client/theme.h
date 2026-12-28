#pragma once

#include <QString>

namespace uuremote {

inline QString GetUURemoteDarkStyleSheet() {
    return QStringLiteral(R"(
QMainWindow, QWidget {
    background-color: #0E131B;
    color: #E6EDF7;
    font-family: "Microsoft YaHei UI", "Segoe UI", sans-serif;
    font-size: 13px;
}

#Sidebar {
    background-color: #131A26;
    border-right: 1px solid #1E293B;
}

#BrandTitle {
    color: #00DFA2;
    font-size: 20px;
    font-weight: 700;
    letter-spacing: 1px;
}

#BrandSub {
    color: #7E8FA6;
    font-size: 11px;
}

QPushButton.NavBtn {
    background-color: transparent;
    color: #9FB0C7;
    border: none;
    border-radius: 8px;
    padding: 10px 14px;
    text-align: left;
    font-size: 14px;
    font-weight: 500;
}

QPushButton.NavBtn:hover {
    background-color: #1B2536;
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

QLabel.CardTitle {
    color: #FFFFFF;
    font-size: 16px;
    font-weight: 700;
}

QLabel.Muted {
    color: #8496B0;
    font-size: 12px;
}

QLabel#DeviceIdLabel {
    color: #00DFA2;
    font-family: "Consolas", "Cascadia Mono", monospace;
    font-size: 28px;
    font-weight: 700;
    letter-spacing: 2px;
}

QLineEdit, QSpinBox, QComboBox {
    background-color: #0D131E;
    color: #EDF3FC;
    border: 1px solid #273752;
    border-radius: 8px;
    padding: 8px 12px;
    selection-background-color: #00DFA2;
    selection-color: #081217;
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
    background-color: #00DFA2;
    color: #071514;
    border: none;
    border-radius: 9px;
    padding: 10px 18px;
    font-size: 14px;
    font-weight: 700;
}

QPushButton.PrimaryBtn:hover {
    background-color: #1FF0B5;
}

QPushButton.PrimaryBtn:pressed {
    background-color: #00BD88;
}

QPushButton.SecondaryBtn {
    background-color: #1E2A3D;
    color: #D9E4F5;
    border: 1px solid #2D3E59;
    border-radius: 8px;
    padding: 7px 14px;
    font-weight: 600;
}

QPushButton.SecondaryBtn:hover {
    background-color: #273751;
    border-color: #3D5478;
}

QPushButton.DangerBtn {
    background-color: rgba(244, 63, 94, 0.16);
    color: #FB7185;
    border: 1px solid rgba(244, 63, 94, 0.45);
    border-radius: 8px;
    padding: 7px 14px;
    font-weight: 600;
}

QPushButton.DangerBtn:hover {
    background-color: rgba(244, 63, 94, 0.28);
}

QListWidget {
    background-color: #0D131E;
    border: 1px solid #223047;
    border-radius: 8px;
    padding: 4px;
    outline: none;
}

QListWidget::item {
    padding: 9px 10px;
    border-radius: 6px;
    color: #D9E4F5;
}

QListWidget::item:hover {
    background-color: #1C273B;
}

QListWidget::item:selected {
    background-color: rgba(0, 223, 162, 0.18);
    color: #00DFA2;
}

QPlainTextEdit {
    background-color: #0B1018;
    color: #B4C4DA;
    border: 1px solid #223047;
    border-radius: 8px;
    font-family: "Consolas", monospace;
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

#VideoToolbar {
    background-color: #141C29;
    border-bottom: 1px solid #24334C;
}

QLabel.Badge {
    border-radius: 10px;
    padding: 3px 10px;
    font-size: 12px;
    font-weight: 700;
}
)");
}

} // namespace uuremote
