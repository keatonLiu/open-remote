#pragma once
// Building blocks of the settings page: one card per setting with an icon, a title, an explanation and a control

#include <QCheckBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

namespace openremote {

// A check box that looks like a switch. OpenRemoteStyle animates "_or_check_t" for every check box.
class ToggleSwitch : public QCheckBox {
public:
    explicit ToggleSwitch(QWidget* parent = nullptr) : QCheckBox(parent) {
        setFixedSize(40, 21);
        setCursor(Qt::PointingHandCursor);
    }

protected:
    bool hitButton(const QPoint& pos) const override { return rect().contains(pos); }
    void paintEvent(QPaintEvent*) override {
        const QVariant v = property("_or_check_t");
        const double t = std::clamp(v.isValid() ? v.toDouble() : (isChecked() ? 1.0 : 0.0), 0.0, 1.0);
        auto mix = [t](const QColor& a, const QColor& b) {
            return QColor::fromRgbF(static_cast<float>(a.redF() + (b.redF() - a.redF()) * t),
                                    static_cast<float>(a.greenF() + (b.greenF() - a.greenF()) * t),
                                    static_cast<float>(a.blueF() + (b.blueF() - a.blueF()) * t));
        };
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        if (!isEnabled()) p.setOpacity(0.45);
        const QRectF track = QRectF(rect()).adjusted(0.6, 0.6, -0.6, -0.6);
        const QColor blue(43, 117, 243);
        p.setPen(QPen(mix(QColor(138, 144, 152), blue), 1.1));
        p.setBrush(mix(QColor(250, 250, 250), blue));
        p.drawRoundedRect(track, track.height() / 2, track.height() / 2);
        const double r = 5.6 + 1.0 * t, left = track.left() + 10.0, right = track.right() - 10.0;
        p.setPen(Qt::NoPen);
        p.setBrush(mix(QColor(92, 96, 102), Qt::white));
        p.drawEllipse(QPointF(left + (right - left) * t, track.center().y()), r, r);
        if (hasFocus() && property("_or_keyboard_focus").toBool()) {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(QColor(43, 117, 243, 120), 1.0));
            p.drawRoundedRect(track, track.height() / 2, track.height() / 2);
        }
    }
};

// Line icons on a 24x24 grid
class SettingIcon : public QWidget {
public:
    SettingIcon(const QString& kind, QWidget* parent) : QWidget(parent), kind_(kind) {
        setFixedSize(24, 24);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QColor ink(31, 35, 41);
        p.setPen(QPen(ink, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        auto monitor = [&] {
            p.drawRoundedRect(QRectF(2.5, 4, 19, 12.5), 2, 2);
            p.drawLine(QPointF(8, 20), QPointF(16, 20));
            p.drawLine(QPointF(12, 16.5), QPointF(12, 20));
        };
        auto padlock = [&](double x, double y, double s) { // filled, as a badge
            p.save();
            p.setPen(QPen(ink, 1.2 * s));
            p.drawArc(QRectF(x + 1.6 * s, y - 3.4 * s, 4.8 * s, 6.4 * s), 0, 180 * 16);
            p.setPen(Qt::NoPen);
            p.setBrush(ink);
            p.drawRoundedRect(QRectF(x, y, 8 * s, 6 * s), 1.2 * s, 1.2 * s);
            p.restore();
        };
        if (kind_ == "power") {
            p.drawArc(QRectF(4, 5, 16, 16), 125 * 16, 290 * 16);
            p.drawLine(QPointF(12, 2.8), QPointF(12, 11.5));
        } else if (kind_ == "awake") {
            monitor();
            p.drawEllipse(QPointF(12, 10.2), 2.0, 2.0);
            for (int i = 0; i < 8; ++i) {
                const double a = i * 3.14159265 / 4;
                p.drawLine(QPointF(12 + 3.6 * std::cos(a), 10.2 + 3.6 * std::sin(a)), QPointF(12 + 4.4 * std::cos(a), 10.2 + 4.4 * std::sin(a)));
            }
        } else if (kind_ == "update") {
            p.drawArc(QRectF(3.5, 3.5, 17, 17), 25 * 16, 135 * 16);
            p.drawArc(QRectF(3.5, 3.5, 17, 17), 205 * 16, 135 * 16);
            p.drawPolyline(QPolygonF() << QPointF(20.6, 4.6) << QPointF(19.9, 8.6) << QPointF(15.9, 8.0));
            p.drawPolyline(QPolygonF() << QPointF(3.4, 19.4) << QPointF(4.1, 15.4) << QPointF(8.1, 16.0));
        } else if (kind_ == "clipboard") {
            p.drawRoundedRect(QRectF(4.5, 4.5, 15, 17), 2, 2);
            p.setBrush(Qt::white);
            p.drawRoundedRect(QRectF(8.5, 2.5, 7, 4), 1.2, 1.2);
            p.drawLine(QPointF(8.2, 11.5), QPointF(15.8, 11.5));
            p.drawLine(QPointF(8.2, 15.5), QPointF(13.2, 15.5));
        } else if (kind_ == "display") {
            monitor();
            p.drawPolyline(QPolygonF() << QPointF(6, 9.6) << QPointF(6, 7.4) << QPointF(8.2, 7.4));
            p.drawPolyline(QPolygonF() << QPointF(18, 11) << QPointF(18, 13.2) << QPointF(15.8, 13.2));
        } else if (kind_ == "window") {
            p.drawRoundedRect(QRectF(3, 4, 18, 16), 2, 2);
            p.drawLine(QPointF(3, 8.6), QPointF(21, 8.6));
            p.drawLine(QPointF(9.8, 12.2), QPointF(14.2, 16.6));
            p.drawLine(QPointF(14.2, 12.2), QPointF(9.8, 16.6));
        } else if (kind_ == "info") {
            p.drawEllipse(QPointF(12, 12), 9, 9);
            p.drawLine(QPointF(12, 11), QPointF(12, 16.4));
            p.setPen(Qt::NoPen);
            p.setBrush(ink);
            p.drawEllipse(QPointF(12, 7.8), 1.05, 1.05);
        } else if (kind_ == "shield" || kind_ == "loss") {
            QPainterPath s;
            s.moveTo(12, 2.6);
            s.lineTo(20, 5.6);
            s.lineTo(20, 11.4);
            s.cubicTo(20, 16.6, 16.6, 19.8, 12, 21.6);
            s.cubicTo(7.4, 19.8, 4, 16.6, 4, 11.4);
            s.lineTo(4, 5.6);
            s.closeSubpath();
            p.drawPath(s);
            if (kind_ == "shield") {
                p.drawPolyline(QPolygonF() << QPointF(8.4, 12) << QPointF(11, 14.6) << QPointF(15.8, 9.4));
            } else {
                p.drawLine(QPointF(8.6, 14.8), QPointF(8.6, 12.8));
                p.drawLine(QPointF(12, 14.8), QPointF(12, 10.8));
                p.drawLine(QPointF(15.4, 14.8), QPointF(15.4, 8.8));
            }
        } else if (kind_ == "mouse") {
            p.drawRoundedRect(QRectF(6, 2.8, 12, 18.4), 6, 6);
            p.drawLine(QPointF(12, 6.6), QPointF(12, 9.8));
        } else if (kind_ == "privacy") {
            QPainterPath eye;
            eye.moveTo(2.6, 12);
            eye.cubicTo(6.6, 5.4, 17.4, 5.4, 21.4, 12);
            eye.cubicTo(17.4, 18.6, 6.6, 18.6, 2.6, 12);
            p.drawPath(eye);
            p.drawEllipse(QPointF(12, 12), 2.9, 2.9);
            p.drawLine(QPointF(4.4, 20), QPointF(19.6, 4));
        } else if (kind_ == "lock") {
            p.drawRoundedRect(QRectF(4.5, 10, 15, 11), 2, 2);
            p.drawArc(QRectF(7.6, 3, 8.8, 13.6), 0, 180 * 16);
            p.drawLine(QPointF(12, 14), QPointF(12, 17));
        } else if (kind_ == "lockscreen") {
            monitor();
            padlock(8.4, 9.4, 0.9);
        } else if (kind_ == "keyboard") {
            p.drawRoundedRect(QRectF(2.2, 5.5, 19.6, 13), 2, 2);
            p.drawLine(QPointF(8, 15), QPointF(16, 15));
            p.setPen(Qt::NoPen);
            p.setBrush(ink);
            for (int i = 0; i < 4; ++i) p.drawEllipse(QPointF(6.2 + i * 3.87, 10), 0.95, 0.95);
        } else if (kind_ == "attention") {
            p.drawRoundedRect(QRectF(2.2, 5.5, 19.6, 13), 2, 2);
            padlock(8.4, 11, 0.9);
        } else { // network
            p.drawEllipse(QPointF(12, 12), 9.2, 9.2);
            p.drawEllipse(QPointF(12, 12), 4.0, 9.2);
            p.drawLine(QPointF(2.8, 12), QPointF(21.2, 12));
        }
    }

private:
    QString kind_;
};

class SettingRow : public QFrame {
public:
    SettingRow(const QString& icon, const QString& title, const QString& text, QWidget* parent) : QFrame(parent) {
        setProperty("class", "SettingCard");
        setMinimumHeight(72);
        line_ = new QHBoxLayout(this);
        line_->setContentsMargins(19, 14, 15, 14);
        line_->setSpacing(0);
        line_->addWidget(new SettingIcon(icon, this), 0, Qt::AlignVCenter);
        line_->addSpacing(17);
        auto* words = new QVBoxLayout();
        words->setSpacing(4);
        auto* t = new QLabel(title, this);
        t->setProperty("class", "SettingTitle");
        text_ = new QLabel(text, this);
        text_->setProperty("class", "SettingText");
        text_->setWordWrap(true);
        text_->setVisible(!text.isEmpty());
        words->addStretch(1);
        words->addWidget(t);
        words->addWidget(text_);
        words->addStretch(1);
        line_->addLayout(words, 1);
        line_->addSpacing(16);
        setAccessibleName(title);
    }

    QLabel* Text() const { return text_; }
    void SetText(const QString& s) {
        text_->setText(s);
        text_->setVisible(!s.isEmpty());
    }
    void Add(QWidget* w) {
        if (added_++) line_->addSpacing(8);
        line_->addWidget(w, 0, Qt::AlignVCenter);
    }
    ToggleSwitch* AddSwitch(bool on) {
        auto* state = new QLabel(this);
        state->setProperty("class", "SettingState");
        auto* sw = new ToggleSwitch(this);
        sw->setAccessibleName(accessibleName());
        sw->setChecked(on);
        auto show = [state](bool checked) { state->setText(checked ? QStringLiteral("开") : QStringLiteral("关")); };
        show(on);
        QObject::connect(sw, &QCheckBox::toggled, state, show);
        line_->addWidget(state, 0, Qt::AlignVCenter);
        line_->addSpacing(11);
        line_->addWidget(sw, 0, Qt::AlignVCenter);
        return sw;
    }
    // The same setting as an existing check box elsewhere in the window
    ToggleSwitch* AddSwitch(QCheckBox* twin) {
        auto* sw = AddSwitch(twin->isChecked());
        QObject::connect(sw, &QCheckBox::toggled, twin, &QCheckBox::setChecked);
        QObject::connect(twin, &QCheckBox::toggled, sw, &QCheckBox::setChecked);
        return sw;
    }

private:
    QHBoxLayout* line_ = nullptr;
    QLabel* text_ = nullptr;
    int added_ = 0;
};

// Heading of a section, with a short blue line under the one that is open
class SettingTab : public QPushButton {
public:
    SettingTab(const QString& text, QWidget* parent) : QPushButton(text, parent) {
        setCheckable(true);
        setAutoExclusive(true);
        setCursor(Qt::PointingHandCursor);
        setFlat(true);
        QFont f = font();
        f.setPixelSize(14);
        setFont(f);
        setFixedSize(QFontMetrics(f).horizontalAdvance(text) + 32, 44);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        QFont f = p.font();
        f.setPixelSize(14);
        f.setWeight(isChecked() ? QFont::DemiBold : QFont::Normal);
        p.setFont(f);
        p.setPen(isChecked() ? QColor(31, 35, 41) : underMouse() ? QColor(43, 117, 243) : QColor(92, 97, 102));
        p.drawText(rect().adjusted(0, 0, 0, -6), Qt::AlignCenter, text());
        if (isChecked()) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(43, 117, 243));
            p.drawRoundedRect(QRectF(width() / 2.0 - 8, height() - 7, 16, 3), 1.5, 1.5);
        }
    }
    void enterEvent(QEnterEvent* e) override { QPushButton::enterEvent(e); update(); }
    void leaveEvent(QEvent* e) override { QPushButton::leaveEvent(e); update(); }
};

} // namespace openremote
