#pragma once

#include <QColor>
#include <QIcon>
#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPushButton>
#include <QString>
#include <QTransform>

#include <algorithm>
#include <cmath>

namespace openremote {

// From here on `p` draws in pixels of the screen, (0, 0) being the whole pixel nearest to `origin`. With a display scale
// like 125 % things otherwise end up between two pixels and are smeared over both. Returns pixels per unit until now.
inline qreal UseScreenPixels(QPainter& p, const QPointF& origin) {
    const QTransform t = p.deviceTransform();
    const QPointF at = t.map(origin);
    p.setTransform(QTransform::fromTranslate(std::round(at.x()), std::round(at.y())) * t.inverted(), true);
    return t.m11();
}

inline const QColor kIconInk(22, 23, 23);

// Outlines one unit thin, on an 18x18 grid. Coordinates are the middle of a line; upright and level lines start on a
// whole pixel, so they are as sharp as the screen allows.
class ThinGlyph {
public:
    ThinGlyph(QPainter& p, qreal pixels_per_unit, const QColor& color)
        : p_(p), k_(pixels_per_unit), line_(std::max(1.0, pixels_per_unit)) {
        p_.setPen(QPen(color, line_, Qt::SolidLine, Qt::FlatCap, Qt::RoundJoin));
        p_.setBrush(Qt::NoBrush);
    }

    QPointF At(qreal x, qreal y) const { return {Snap(x), Snap(y)}; }
    void Line(qreal x0, qreal y0, qreal x1, qreal y1) { p_.drawLine(At(x0, y0), At(x1, y1)); }
    void Box(qreal x0, qreal y0, qreal x1, qreal y1, qreal r) { p_.drawRoundedRect(QRectF(At(x0, y0), At(x1, y1)), r * k_, r * k_); }
    void Circle(qreal x0, qreal y0, qreal x1, qreal y1) { p_.drawEllipse(QRectF(At(x0, y0), At(x1, y1))); }
    void Dot(qreal x, qreal y, qreal r) {
        p_.save();
        p_.setBrush(p_.pen().color());
        p_.setPen(Qt::NoPen);
        p_.drawEllipse(QPointF(x * k_, y * k_), r * k_, r * k_);
        p_.restore();
    }
    // Slanted lines have nothing to gain from whole pixels
    void Slanted(std::initializer_list<QPointF> points) {
        QPolygonF poly;
        for (const QPointF& at : points) poly << at * k_;
        p_.drawPolyline(poly);
    }
    void Draw(const QPainterPath& path) { p_.drawPath(path); }

private:
    qreal Snap(qreal v) const { return std::round(v * k_ - line_ / 2) + line_ / 2; }

    QPainter& p_;
    qreal k_;
    qreal line_;
};

inline bool PaintThinGlyph(QPainter& p, const QString& kind, const QColor& color, qreal k) {
    ThinGlyph g(p, k, color);
    QPainterPath path;
    auto move = [&](qreal x, qreal y) { path.moveTo(g.At(x, y)); };
    auto line = [&](qreal x, qreal y) { path.lineTo(g.At(x, y)); };
    auto bend = [&](qreal cx, qreal cy, qreal x, qreal y) { path.quadTo(g.At(cx, cy), g.At(x, y)); };

    if (kind == "file_transfer") {
        // Folder, its lower right corner left open for one arrow each way
        move(6.4, 14.6);
        line(3.0, 14.6);
        bend(1.4, 14.6, 1.4, 13.0);
        line(1.4, 3.2);
        bend(1.4, 1.6, 3.0, 1.6);
        line(6.0, 1.6);
        bend(7.0, 1.6, 7.5, 2.4);
        line(8.8, 4.4);
        line(15.0, 4.4);
        bend(16.6, 4.4, 16.6, 6.0);
        line(16.6, 8.4);
        g.Draw(path);
        g.Line(8.6, 11.2, 17.0, 11.2);
        g.Slanted({{8.7, 11.3}, {11.0, 9.0}});
        g.Line(8.6, 14.6, 17.0, 14.6);
        g.Slanted({{16.9, 14.5}, {14.6, 16.8}});
    } else if (kind == "play_screen") {
        g.Box(0.9, 3.0, 17.1, 15.0, 2.0);
        move(7.2, 6.1);
        line(12.2, 9.0);
        line(7.2, 11.9);
        path.closeSubpath();
        g.Draw(path);
    } else if (kind == "terminal") {
        g.Box(1.2, 2.6, 16.8, 15.4, 2.0);
        g.Slanted({{4.2, 5.6}, {6.9, 7.8}, {4.2, 10.0}});
        g.Line(7.9, 10.0, 12.2, 10.0);
    } else if (kind == "port_map") {
        // Two ports and the line between them
        g.Box(1.0, 2.6, 7.2, 15.4, 2.4);
        g.Box(10.8, 2.6, 17.0, 15.4, 2.4);
        g.Line(7.2, 9.0, 10.8, 9.0);
        g.Dot(4.2, 5.9, 1.1);
        g.Dot(14.0, 12.3, 1.1);
    } else if (kind == "grid") {
        g.Box(1.5, 1.5, 7.9, 7.9, 1.0);
        g.Circle(10.1, 1.5, 16.5, 7.9);
        g.Box(1.5, 10.1, 7.9, 16.5, 1.0);
        g.Box(10.1, 10.1, 16.5, 16.5, 1.0);
    } else if (kind == "devices") {
        // Desktop screen with a smaller device in front
        move(7.4, 11.6);
        line(1.6, 11.6);
        line(1.6, 3.4);
        line(12.8, 3.4);
        line(12.8, 6.2);
        g.Draw(path);
        g.Line(0.4, 14.2, 7.4, 14.2);
        g.Box(9.4, 8.0, 17.4, 15.6, 1.0);
    } else if (kind == "assist_outline") {
        // Two linked screens
        g.Box(9.8, 2.6, 16.8, 7.8, 1.0);
        g.Box(1.2, 10.2, 8.2, 15.4, 1.0);
        move(7.8, 2.6);
        line(3.0, 2.6);
        bend(1.2, 2.6, 1.2, 4.4);
        line(1.2, 7.8);
        move(10.2, 15.4);
        line(15.0, 15.4);
        bend(16.8, 15.4, 16.8, 13.6);
        line(16.8, 10.2);
        g.Draw(path);
    } else if (kind == "windows") {
        // One window in front of another
        g.Box(0.8, 5.0, 13.4, 16.2, 1.6);
        move(4.0, 5.0);
        line(4.0, 3.4);
        bend(4.0, 1.8, 5.6, 1.8);
        line(15.6, 1.8);
        bend(17.2, 1.8, 17.2, 3.4);
        line(17.2, 11.2);
        bend(17.2, 12.8, 15.6, 12.8);
        line(13.4, 12.8);
        move(8.4, 7.8);
        line(10.8, 7.8);
        line(10.8, 10.2);
        g.Draw(path);
    } else if (kind == "bell") {
        const QRectF dome(g.At(3.4, 1.4), g.At(14.6, 12.6));
        move(3.4, 7.0);
        path.arcTo(dome, 180, -180);
        line(14.6, 11.0);
        line(16.2, 13.8);
        line(1.8, 13.8);
        line(3.4, 11.0);
        path.closeSubpath();
        g.Draw(path);
        QPainterPath clapper;
        clapper.arcMoveTo(QRectF(g.At(6.8, 11.4), g.At(11.2, 16.2)), 180);
        clapper.arcTo(QRectF(g.At(6.8, 11.4), g.At(11.2, 16.2)), 180, 180);
        g.Draw(clapper);
    } else if (kind == "menu") {
        for (qreal y : {4.0, 9.0, 14.0}) g.Line(1.5, y, 16.5, y);
    } else if (kind == "win_min") {
        g.Line(4.0, 9.0, 14.0, 9.0);
    } else if (kind == "win_close") {
        g.Slanted({{4.2, 4.2}, {13.8, 13.8}});
        g.Slanted({{13.8, 4.2}, {4.2, 13.8}});
    } else {
        return false;
    }
    return true;
}

// Filled ones and those of single buttons, `p` on the 18x18 grid
inline void PaintOtherGlyph(QPainter& p, const QString& kind, const QColor& color) {
    if (kind == "all_devices") {
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawEllipse(QRectF(0.8, 0.8, 7.4, 7.4));
        p.drawEllipse(QRectF(0.8, 9.8, 7.4, 7.4));
        p.drawEllipse(QRectF(9.8, 9.8, 7.4, 7.4));
        p.setBrush(color.lighter(125));
        p.drawEllipse(QRectF(9.8, 0.8, 7.4, 7.4));
    } else if (kind == "assist") {
        // Two linked screens
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawRoundedRect(QRectF(7.6, 1.0, 9.6, 7.4), 1.6, 1.6);
        p.drawRoundedRect(QRectF(0.8, 9.6, 9.6, 7.4), 1.6, 1.6);
        p.setPen(QPen(color.lighter(125), 1.9, Qt::SolidLine, Qt::FlatCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        QPainterPath a;
        a.moveTo(1.8, 8.0);
        a.lineTo(1.8, 4.4);
        a.quadTo(1.8, 2.6, 3.6, 2.6);
        a.lineTo(6.0, 2.6);
        a.moveTo(16.2, 10.0);
        a.lineTo(16.2, 13.6);
        a.quadTo(16.2, 15.4, 14.4, 15.4);
        a.lineTo(12.0, 15.4);
        p.drawPath(a);
    } else if (kind == "favorite") {
        // Bookmark ribbon with a white star
        QPainterPath b;
        b.moveTo(1.8, 2.4);
        b.quadTo(1.8, 0.8, 3.4, 0.8);
        b.lineTo(14.6, 0.8);
        b.quadTo(16.2, 0.8, 16.2, 2.4);
        b.lineTo(16.2, 17.2);
        b.lineTo(9.0, 14.4);
        b.lineTo(1.8, 17.2);
        b.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawPath(b);
        p.setBrush(Qt::white);
        QPolygonF star;
        star << QPointF(9, 3.6) << QPointF(10.2, 6.2) << QPointF(13.0, 6.5)
             << QPointF(10.9, 8.4) << QPointF(11.5, 11.1) << QPointF(9, 9.7)
             << QPointF(6.5, 11.1) << QPointF(7.1, 8.4) << QPointF(5.0, 6.5)
             << QPointF(7.8, 6.2);
        p.drawPolygon(star);
    } else if (kind == "settings") {
        // Rounded hexagonal nut
        p.setPen(QPen(color, 1.1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        QPolygonF hex;
        hex << QPointF(9, 1.4) << QPointF(15.6, 5.2) << QPointF(15.6, 12.8)
            << QPointF(9, 16.6) << QPointF(2.4, 12.8) << QPointF(2.4, 5.2);
        p.drawPolygon(hex);
        p.drawEllipse(QPointF(9, 9), 2.6, 2.6);
    } else if (kind == "refresh") {
        p.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawArc(QRectF(3.2, 3.2, 11.6, 11.6), 40 * 16, 290 * 16);
        p.drawPolyline(QPolygonF() << QPointF(14.4, 2.2) << QPointF(14.0, 5.6) << QPointF(10.6, 5.4));
    } else if (kind == "more") {
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        for (qreal y : {3.6, 9.0, 14.4}) p.drawEllipse(QPointF(9, y), 1.4, 1.4);
    } else if (kind == "monitor_outline") {
        QPen pen(color, 1.5);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(2, 3, 14, 10), 2, 2);
        p.drawLine(QPointF(6, 15.5), QPointF(12, 15.5));
    } else if (kind == "copy") {
        QPen pen(color, 1.5);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(6, 5.5, 9, 10), 1.8, 1.8);
        p.drawRoundedRect(QRectF(3, 2.5, 9, 10), 1.8, 1.8);
    }
}

// Icon `kind`, `size` wide and high, with its upper left corner at `at`
inline void PaintGlyph(QPainter& p, const QString& kind, const QColor& color, const QPointF& at, qreal size) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    const qreal k = UseScreenPixels(p, at) * size / 18.0;
    if (!PaintThinGlyph(p, kind, color, k)) {
        p.scale(k, k);
        PaintOtherGlyph(p, kind, color);
    }
    p.restore();
}

// Draws the icon anew for every size and display scale instead of stretching a picture of it
class GlyphIconEngine : public QIconEngine {
public:
    GlyphIconEngine(const QString& kind, const QColor& color) : kind_(kind), color_(color) {}

    void paint(QPainter* p, const QRect& rect, QIcon::Mode mode, QIcon::State) override {
        QColor c = color_;
        if (mode == QIcon::Disabled) c.setAlphaF(c.alphaF() * 0.4f);
        const qreal size = std::min(rect.width(), rect.height());
        PaintGlyph(*p, kind_, c, QRectF(rect).center() - QPointF(size, size) / 2, size);
    }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        QPixmap pm(size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paint(&p, QRect(QPoint(0, 0), size), mode, state);
        return pm;
    }
    QIconEngine* clone() const override { return new GlyphIconEngine(*this); }

private:
    QString kind_;
    QColor color_;
};

inline QIcon MakeVectorIcon(const QString& kind, const QColor& color = QColor(43, 117, 243)) {
    return QIcon(new GlyphIconEngine(kind, color));
}

// Button showing only an icon, drawn straight onto the window: as QPushButton's own icon it would be scaled once more
class GlyphButton : public QPushButton {
public:
    GlyphButton(const QString& kind, const char* css_class, const QSize& size, const QString& tip, QWidget* parent,
                const QColor& hover = kIconInk)
        : QPushButton(parent), kind_(kind), hover_(hover) {
        setProperty("class", css_class);
        setFixedSize(size);
        setFocusPolicy(Qt::NoFocus);
        setToolTip(tip);
        setAccessibleName(tip);
    }

protected:
    void paintEvent(QPaintEvent* e) override {
        QPushButton::paintEvent(e);
        QPainter p(this);
        PaintGlyph(p, kind_, underMouse() ? hover_ : kIconInk, QPointF(width() - kSize, height() - kSize) / 2, kSize);
    }

private:
    static constexpr qreal kSize = 18;
    QString kind_;
    QColor hover_;
};

} // namespace openremote
