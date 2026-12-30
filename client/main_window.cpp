#include "main_window.h"
#include "self_heal.h"
#include "theme.h"
#include "ui_effects.h"
#include "version.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include "secure_desktop.h"
#include <QBuffer>
#endif

#ifdef __APPLE__
#include "mac_permissions.h"
#include "mac_wallpaper.h"
#include <QDialog>
#include <functional>
#endif

#include <chrono>
#include <memory>
#include <utility>
#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <functional>
#include <QFile>
#include <QFormLayout>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLinearGradient>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QProcessEnvironment>
#include <QProgressDialog>
#include <QStandardPaths>
#include <QTextStream>
#include <QThread>
#include <QToolTip>
#include <QUrl>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>
#include <QPointer>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QFileInfo>
#include <QImageReader>
#include <QSaveFile>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QSizeGrip>
#include <QStandardPaths>
#include <QStyle>
#include <QSysInfo>
#include <QUuid>
#include <QVBoxLayout>

namespace openremote {

namespace {

constexpr const char* kSelfDeviceKey = "__SELF__";

// Draggable frameless top title bar integrated inside MainWindow (matches screenshot)
class FramelessTitleBar : public QFrame {
public:
    explicit FramelessTitleBar(QWidget* window, QWidget* parent = nullptr)
        : QFrame(parent), window_(window) {
        setObjectName("TopHeaderBar");
        setFixedHeight(48);
    }

protected:
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && window_) {
            dragging_ = true;
            drag_offset_ = e->globalPosition().toPoint() - window_->frameGeometry().topLeft();
            e->accept();
            return;
        }
        QFrame::mousePressEvent(e);
    }

    void mouseMoveEvent(QMouseEvent* e) override {
        if (dragging_ && (e->buttons() & Qt::LeftButton) && window_) {
            if (window_->isMaximized()) {
                double ratio = static_cast<double>(e->position().x()) / std::max(1, width());
                window_->showNormal();
                drag_offset_ = QPoint(static_cast<int>(window_->width() * ratio), static_cast<int>(e->position().y()));
            }
            window_->move(e->globalPosition().toPoint() - drag_offset_);
            e->accept();
            return;
        }
        QFrame::mouseMoveEvent(e);
    }

    void mouseReleaseEvent(QMouseEvent* e) override {
        dragging_ = false;
        QFrame::mouseReleaseEvent(e);
    }

    void mouseDoubleClickEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && window_) {
            if (window_->isMaximized()) window_->showNormal();
            else window_->showMaximized();
            e->accept();
            return;
        }
        QFrame::mouseDoubleClickEvent(e);
    }

private:
    QWidget* window_ = nullptr;
    bool dragging_ = false;
    QPoint drag_offset_;
};

// Clean custom-painted vector brand logo (matches top-left blue geometric mark)
class BrandLogoWidget : public QWidget {
public:
    explicit BrandLogoWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedSize(24, 24);
        setStyleSheet("background:transparent;");
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);

        QPolygonF leftWing;
        leftWing << QPointF(3, 5) << QPointF(14, 10) << QPointF(9, 20);
        p.setBrush(QColor(43, 117, 243));
        p.drawPolygon(leftWing);

        QPolygonF rightWing;
        rightWing << QPointF(21, 4) << QPointF(14, 10) << QPointF(19, 18);
        p.setBrush(QColor(86, 165, 255));
        p.drawPolygon(rightWing);
    }
};

// Crisp vector icons painted onto QIcon (zero blurry monochrome emoji)
QIcon MakeVectorIcon(const QString& kind, const QColor& color = QColor(43, 117, 243), int sz = 18) {
    QPixmap pm(sz * 2, sz * 2);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.scale(sz / 18.0, sz / 18.0); // all glyphs below are drawn on an 18x18 grid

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
        p.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        QPolygonF hex;
        hex << QPointF(9, 1.4) << QPointF(15.6, 5.2) << QPointF(15.6, 12.8)
            << QPointF(9, 16.6) << QPointF(2.4, 12.8) << QPointF(2.4, 5.2);
        p.drawPolygon(hex);
        p.drawEllipse(QPointF(9, 9), 2.6, 2.6);
    } else if (kind == "devices") {
        // Desktop screen with a smaller device in front
        p.setPen(QPen(color, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        QPainterPath d;
        d.moveTo(7.6, 12.2);
        d.lineTo(2.4, 12.2);
        d.quadTo(1.2, 12.2, 1.2, 11.0);
        d.lineTo(1.2, 4.0);
        d.quadTo(1.2, 2.8, 2.4, 2.8);
        d.lineTo(12.4, 2.8);
        d.quadTo(13.6, 2.8, 13.6, 4.0);
        d.lineTo(13.6, 5.0);
        p.drawPath(d);
        p.drawLine(QPointF(4.4, 15.2), QPointF(7.6, 15.2));
        p.drawRoundedRect(QRectF(10.0, 7.4, 6.8, 7.8), 1.2, 1.2);
    } else if (kind == "log") {
        p.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(2.8, 1.8, 12.4, 14.4), 2, 2);
        p.drawLine(QPointF(6, 6), QPointF(12, 6));
        p.drawLine(QPointF(6, 9), QPointF(12, 9));
        p.drawLine(QPointF(6, 12), QPointF(9.6, 12));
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
    } else if (kind == "shield") {
        QPen pen(color, 1.5);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        QPainterPath path;
        path.moveTo(9, 2.5);
        path.lineTo(15, 5);
        path.lineTo(15, 9.5);
        path.quadTo(15, 14, 9, 16);
        path.quadTo(3, 14, 3, 9.5);
        path.lineTo(3, 5);
        path.closeSubpath();
        p.drawPath(path);
    } else if (kind == "copy") {
        QPen pen(color, 1.5);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(6, 5.5, 9, 10), 1.8, 1.8);
        p.drawRoundedRect(QRectF(3, 2.5, 9, 10), 1.8, 1.8);
    } else if (kind == "grid") {
        QPen pen(color, 1.5);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(2.5, 2.5, 5.2, 5.2), 1.2, 1.2);
        p.drawRoundedRect(QRectF(10.2, 2.5, 5.2, 5.2), 1.2, 1.2);
        p.drawRoundedRect(QRectF(2.5, 10.2, 5.2, 5.2), 1.2, 1.2);
        p.drawRoundedRect(QRectF(10.2, 10.2, 5.2, 5.2), 1.2, 1.2);
    } else if (kind == "play_screen") {
        QPen pen(color, 1.5);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(2, 3.5, 14, 11), 2, 2);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        QPolygonF tri;
        tri << QPointF(7.5, 6.5) << QPointF(12.2, 9.0) << QPointF(7.5, 11.5);
        p.drawPolygon(tri);
    } else if (kind == "file_transfer") {
        QPen pen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        // Clean folder outline with bidirectional transfer arrows
        QPainterPath fp;
        fp.moveTo(2.2, 5.2);
        fp.lineTo(2.2, 13.8);
        fp.quadTo(2.2, 15.0, 3.4, 15.0);
        fp.lineTo(14.6, 15.0);
        fp.quadTo(15.8, 15.0, 15.8, 13.8);
        fp.lineTo(15.8, 6.5);
        fp.quadTo(15.8, 5.3, 14.6, 5.3);
        fp.lineTo(8.8, 5.3);
        fp.lineTo(7.2, 3.4);
        fp.lineTo(3.4, 3.4);
        fp.quadTo(2.2, 3.4, 2.2, 4.6);
        p.drawPath(fp);
        // Bidirectional mini arrows inside
        p.drawLine(QPointF(6.2, 9.2), QPointF(11.8, 9.2));
        p.drawLine(QPointF(10.1, 7.6), QPointF(11.8, 9.2));
        p.drawLine(QPointF(11.8, 12.1), QPointF(6.2, 12.1));
        p.drawLine(QPointF(7.9, 13.7), QPointF(6.2, 12.1));
    } else if (kind == "terminal") {
        QPen pen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(2.2, 3.2, 13.6, 11.6), 2.2, 2.2);
        // >_ prompt
        p.drawLine(QPointF(5.2, 7.0), QPointF(7.8, 9.1));
        p.drawLine(QPointF(7.8, 9.1), QPointF(5.2, 11.2));
        p.drawLine(QPointF(9.2, 11.2), QPointF(12.6, 11.2));
    } else if (kind == "port_map") {
        QPen pen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        // Dual port capsules connected by tunnel line (matches screenshot 0-0 icon)
        p.drawRoundedRect(QRectF(2.0, 4.2, 4.8, 9.6), 1.8, 1.8);
        p.drawRoundedRect(QRectF(11.2, 4.2, 4.8, 9.6), 1.8, 1.8);
        p.drawLine(QPointF(6.8, 9.0), QPointF(11.2, 9.0));
        p.setBrush(color);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(4.4, 9.0), 1.1, 1.1);
        p.drawEllipse(QPointF(13.6, 9.0), 1.1, 1.1);
    }
    return QIcon(pm);
}

// Shared sidebar row surface: neutral grey selection plus a short blue bar on the left edge
void PaintSidebarRow(QPainter& p, const QRect& r, bool selected, bool hovered) {
    p.setPen(Qt::NoPen);
    if (selected || hovered) {
        p.setBrush(selected ? QColor(228, 233, 235) : QColor(234, 239, 242));
        p.drawRoundedRect(r, 4, 4);
    }
    if (selected) {
        p.setBrush(QColor(58, 123, 252));
        p.drawRoundedRect(QRectF(0, (r.height() - 16) / 2.0, 3.0, 16), 1.5, 1.5);
    }
}

// Sidebar navigation row; its "active" property is driven by MainWindow::onSwitchPage
class SidebarNavButton : public QPushButton {
public:
    SidebarNavButton(const QIcon& icon, int icon_size, int icon_x, int text_x,
                     const QString& label, QWidget* parent)
        : QPushButton(label, parent), icon_x_(icon_x), text_x_(text_x) {
        setIcon(icon);
        setIconSize(QSize(icon_size, icon_size));
        setFixedHeight(40);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        PaintSidebarRow(p, rect(), property("active").toBool(), underMouse());
        icon().paint(&p, QRect(QPoint(icon_x_, (height() - iconSize().height()) / 2), iconSize()));
        QFont f = font();
        f.setPixelSize(14);
        p.setFont(f);
        p.setPen(QColor(22, 23, 23));
        p.drawText(rect().adjusted(text_x_, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft, text());
    }

private:
    int icon_x_;
    int text_x_;
};

// Collapsible sidebar group header (icon + title + chevron)
class SidebarGroupHeader : public QPushButton {
public:
    SidebarGroupHeader(const QIcon& icon, const QString& label, QWidget* parent)
        : QPushButton(label, parent) {
        setIcon(icon);
        setFixedHeight(40);
        setCursor(Qt::PointingHandCursor);
        connect(this, &QPushButton::clicked, this, [this]() {
            collapsed_ = !collapsed_;
            for (QWidget* w : members_) w->setVisible(!collapsed_);
            update();
        });
    }
    void AddMember(QWidget* w) { members_.push_back(w); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        icon().paint(&p, QRect(13, (height() - 18) / 2, 18, 18));
        QFont f = font();
        f.setPixelSize(14);
        p.setFont(f);
        p.setPen(QColor(22, 23, 23));
        p.drawText(rect().adjusted(40, 0, -32, 0), Qt::AlignVCenter | Qt::AlignLeft, text());

        const qreal cx = width() - 20.0;
        const qreal cy = height() / 2.0;
        const qreal d = collapsed_ ? -2.0 : 2.0;
        p.setPen(QPen(QColor(78, 84, 90), 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolyline(QPolygonF() << QPointF(cx - 4, cy + d) << QPointF(cx, cy - d) << QPointF(cx + 4, cy + d));
    }

private:
    QVector<QWidget*> members_;
    bool collapsed_ = false;
};

// Screenshot-matched sidebar device row (left 3px blue bar + green dot + OS icon + name + session pill)
class SidebarDeviceButton : public QPushButton {
public:
    SidebarDeviceButton(const QString& dev_id, const QString& label,
                        bool online, bool active_session, bool is_mac_hint, QWidget* parent = nullptr)
        : QPushButton(parent), dev_id_(dev_id), label_(label),
          online_(online), active_session_(active_session), is_mac_(is_mac_hint)
    {
        setFixedHeight(40);
        setCursor(Qt::PointingHandCursor);
        setProperty("dev_id", dev_id);
        setFlat(true);
    }

    void SetSelected(bool sel) {
        selected_ = sel;
        update();
    }

protected:
    void enterEvent(QEnterEvent* e) override {
        hovered_ = true;
        update();
        QPushButton::enterEvent(e);
    }
    void leaveEvent(QEvent* e) override {
        hovered_ = false;
        update();
        QPushButton::leaveEvent(e);
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        PaintSidebarRow(p, rect(), selected_, hovered_);

        // Tiny status dot
        if (online_) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(51, 221, 54));
            p.drawEllipse(QPointF(26, height() / 2.0), 3.0, 3.0);
        }

        // Rounded OS badge (20x20)
        QRectF badge(38, (height() - 20) / 2.0, 20, 20);
        p.setPen(Qt::NoPen);
        p.setBrush(online_ ? QColor(51, 131, 251) : QColor(173, 173, 178));
        p.drawRoundedRect(badge, 4, 4);

        // Crisp white OS glyph inside badge
        p.setBrush(Qt::white);
        if (is_mac_) {
            QPainterPath body;
            body.addEllipse(QRectF(4.9, 6.9, 6.0, 8.4));
            QPainterPath lobe;
            lobe.addEllipse(QRectF(8.9, 6.9, 6.0, 8.4));
            body = body.united(lobe);
            QPainterPath bite;
            bite.addEllipse(QPointF(15.4, 10.1), 2.3, 2.3);
            body = body.subtracted(bite);
            QPainterPath leaf;
            leaf.moveTo(9.9, 6.3);
            leaf.quadTo(9.8, 4.0, 12.2, 3.4);
            leaf.quadTo(12.4, 5.8, 9.9, 6.3);
            p.save();
            p.translate(badge.topLeft());
            p.drawPath(body);
            p.drawPath(leaf);
            p.restore();
        } else {
            // 4-pane Windows grid
            double bx = badge.x() + 5.0;
            double by = badge.y() + 5.0;
            p.drawRect(QRectF(bx, by, 4.4, 4.4));
            p.drawRect(QRectF(bx + 5.6, by, 4.4, 4.4));
            p.drawRect(QRectF(bx, by + 5.6, 4.4, 4.4));
            p.drawRect(QRectF(bx + 5.6, by + 5.6, 4.4, 4.4));
        }

        // Optional right connected badge [1]
        int right_limit = width() - 10;
        if (active_session_) {
            QRectF tag(width() - 36, (height() - 20) / 2.0, 26, 20);
            p.setBrush(QColor(232, 242, 255));
            p.setPen(QPen(QColor(156, 194, 250), 1.0));
            p.drawRoundedRect(tag, 5, 5);
            p.setPen(QColor(29, 99, 219));
            QFont tf = font();
            tf.setPixelSize(11);
            tf.setBold(true);
            p.setFont(tf);
            p.drawText(tag, Qt::AlignCenter, QStringLiteral("●1"));
            right_limit = static_cast<int>(tag.left()) - 6;
        }

        // Device name (elided)
        QFont f = font();
        f.setPixelSize(14);
        p.setFont(f);
        p.setPen(online_ ? QColor(22, 23, 23) : QColor(96, 101, 105));
        QRect text_rect(70, 0, qMax(20, right_limit - 70), height());
        QString elided = p.fontMetrics().elidedText(label_, Qt::ElideRight, text_rect.width());
        p.drawText(text_rect, Qt::AlignVCenter | Qt::AlignLeft, elided);
    }

private:
    QString dev_id_;
    QString label_;
    bool online_ = true;
    bool active_session_ = false;
    bool is_mac_ = false;
    bool selected_ = false;
    bool hovered_ = false;
};

// Screenshot-matched Hero Preview Backdrop:
// Sent to the controlling side as the picture of this device
constexpr QSize kWallpaperMax(1920, 1200);
constexpr size_t kWallpaperBytes = 900 * 1024;

#ifdef _WIN32
std::vector<uint8_t> CaptureWallpaperJpeg() {
    static QString made_from; // a session is about to start, decoding a 4K picture once is enough
    static std::vector<uint8_t> made;
    wchar_t path[MAX_PATH] = {};
    if (!SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, path, 0) || !path[0]) return {};
    const QString file = QString::fromWCharArray(path);
    const QString source = file + QFileInfo(file).lastModified().toString(Qt::ISODateWithMs);
    if (!made.empty() && source == made_from) return made;
    made.clear();
    made_from = source;
    QImageReader reader(file);
    reader.setAutoTransform(true);
    reader.setDecideFormatFromContent(true); // Windows keeps it without a file extension
    QImage img = reader.read();
    if (img.isNull()) return {};
    if (img.width() > kWallpaperMax.width() || img.height() > kWallpaperMax.height()) img = img.scaled(kWallpaperMax, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    for (int quality : {92, 85, 72, 55}) {
        QByteArray ba;
        QBuffer buf(&ba);
        buf.open(QIODevice::WriteOnly);
        if (!img.save(&buf, "JPEG", quality) || static_cast<size_t>(ba.size()) > kWallpaperBytes) continue;
        made.assign(ba.cbegin(), ba.cend());
        break;
    }
    return made;
}
#endif

// Smooth 260ms OutCubic wallpaper zoom-in (1.00x -> 1.06x) on hover with zero pixel jitter!
class HeroBackdropWidget : public QFrame {
public:
    explicit HeroBackdropWidget(QWidget* parent = nullptr) : QFrame(parent) {
        setFixedHeight(240);
        setCursor(Qt::PointingHandCursor);
        zoom_anim_ = new QVariantAnimation(this);
        zoom_anim_->setDuration(260);
        zoom_anim_->setEasingCurve(QEasingCurve::OutCubic);
        connect(zoom_anim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            zoom_t_ = v.toDouble();
            update();
        });
    }

    void SetCoverPixmap(const QPixmap& pm) {
        cover_ = pm;
        still_ = zoomed_ = QPixmap();
        update();
    }

    void SetOnBackdropClick(std::function<void()> cb) {
        on_click_ = std::move(cb);
    }

protected:
    void enterEvent(QEnterEvent* e) override {
        AnimateZoom(1.0);
        QFrame::enterEvent(e);
    }

    void leaveEvent(QEvent* e) override {
        AnimateZoom(0.0);
        QFrame::leaveEvent(e);
    }

    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && on_click_) {
            on_click_();
            e->accept();
            return;
        }
        QFrame::mouseReleaseEvent(e);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);

        // Clean single-path clip: rounded top corners only, flush square bottom edge
        QPainterPath clip;
        const qreal r = 3.0;
        const qreal w = static_cast<qreal>(width());
        const qreal h = static_cast<qreal>(height());
        clip.moveTo(0.0, h);
        clip.lineTo(0.0, r);
        clip.arcTo(QRectF(0.0, 0.0, r * 2.0, r * 2.0), 180.0, -90.0);
        clip.lineTo(w - r, 0.0);
        clip.arcTo(QRectF(w - r * 2.0, 0.0, r * 2.0, r * 2.0), 90.0, -90.0);
        clip.lineTo(w, h);
        clip.closeSubpath();
        p.setClipPath(clip);

        const qreal scale = 1.0 + (kZoom - 1.0) * zoom_t_;

        if (!cover_.isNull()) {
            // Reduced once with a good filter for the size it is shown in, then drawn pixel for pixel. Only the 260 ms
            // of zooming in between scale the larger one of the two, by a few percent.
            const qreal dpr = devicePixelRatioF();
            const QSize px = (QSizeF(w, h) * dpr).toSize();
            if (still_.isNull() || made_for_ != px) {
                made_for_ = px;
                const QImage src = cover_.toImage();
                auto fill = [&](qreal zoom) {
                    const QSize want = QSizeF(px.width() * zoom, px.height() * zoom).toSize();
                    const QImage all = src.scaled(want, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
                    return QPixmap::fromImage(all.copy((all.width() - want.width()) / 2, (all.height() - want.height()) / 2, want.width(), want.height()));
                };
                still_ = fill(1.0);
                zoomed_ = fill(kZoom);
            }
            const QPixmap& pm = zoom_t_ > 0 ? zoomed_ : still_;
            const QSizeF part = QSizeF(px) * (zoom_t_ > 0 ? kZoom / scale : 1.0); // of the pixmap that is visible
            p.drawPixmap(QRectF(0, 0, w, h), pm, QRectF((pm.width() - part.width()) / 2, (pm.height() - part.height()) / 2, part.width(), part.height()));

            PaintBottomScrim(p);
            return;
        }

        // Fallback: calm blue dusk over water, zoomed the same way
        p.translate(w * 0.5, h * 0.5);
        p.scale(scale, scale);
        p.translate(-w * 0.5, -h * 0.5);

        QLinearGradient sky(0, 0, 0, h);
        sky.setColorAt(0.0, QColor(112, 146, 196));
        sky.setColorAt(0.52, QColor(226, 205, 214));
        sky.setColorAt(0.53, QColor(150, 184, 216));
        sky.setColorAt(1.0, QColor(30, 88, 134));
        p.fillRect(QRectF(0, 0, w, h), sky);

        QPainterPath hills;
        const qreal hy = h * 0.53;
        hills.moveTo(0, hy);
        hills.quadTo(w * 0.14, hy - 26, w * 0.30, hy - 8);
        hills.quadTo(w * 0.48, hy - 22, w * 0.64, hy - 6);
        hills.quadTo(w * 0.84, hy - 30, w, hy - 10);
        hills.lineTo(w, hy);
        hills.closeSubpath();
        p.fillPath(hills, QColor(92, 116, 158));
        p.resetTransform();
        PaintBottomScrim(p);
    }

private:
    // Keeps the wallpaper clear while the white caption at the bottom stays readable on bright images
    void PaintBottomScrim(QPainter& p) {
        QLinearGradient g(0, height() * 0.45, 0, height());
        g.setColorAt(0.0, QColor(0, 0, 0, 0));
        g.setColorAt(1.0, QColor(0, 0, 0, 125));
        p.fillRect(rect(), g);
    }

    void AnimateZoom(double target) {
        if (!zoom_anim_) return;
        zoom_anim_->stop();
        zoom_anim_->setStartValue(zoom_t_);
        zoom_anim_->setEndValue(target);
        zoom_anim_->start();
    }

    static constexpr qreal kZoom = 1.062;
    QPixmap cover_;
    QPixmap still_, zoomed_; // cover_ in pixels of the screen, at rest and at full zoom
    QSize made_for_;
    double zoom_t_ = 0.0;
    QVariantAnimation* zoom_anim_ = nullptr;
    std::function<void()> on_click_;
};

// Elevated Hero Action Bar Button: paints a silky multi-layer soft drop shadow + floating pill lift on hover
// (no QGraphicsEffect clipping, supports inline amber badge like "只读" elevating seamlessly together!)
class HeroActionTileButton : public QPushButton {
public:
    HeroActionTileButton(const QString& icon_kind, const QString& label,
                         const QString& badge_text = {}, QWidget* parent = nullptr)
        : QPushButton(parent), icon_kind_(icon_kind), label_(label), badge_text_(badge_text)
    {
        setCursor(Qt::PointingHandCursor);
        setFixedHeight(50);
        setFlat(true);
        anim_ = new QVariantAnimation(this);
        anim_->setDuration(155);
        anim_->setEasingCurve(QEasingCurve::OutCubic);
        connect(anim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            t_ = v.toDouble();
            update();
        });
    }

protected:
    void enterEvent(QEnterEvent* e) override {
        hovered_ = true;
        AnimateTo(1.0);
        QPushButton::enterEvent(e);
    }

    void leaveEvent(QEvent* e) override {
        hovered_ = false;
        pressed_ = false;
        AnimateTo(0.0);
        QPushButton::leaveEvent(e);
    }

    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton) {
            pressed_ = true;
            update();
        }
        QPushButton::mousePressEvent(e);
    }

    void mouseReleaseEvent(QMouseEvent* e) override {
        pressed_ = false;
        update();
        QPushButton::mouseReleaseEvent(e);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const qreal lift = pressed_ ? 0.4 : (-1.4 * t_);
        QRectF pill = QRectF(rect()).adjusted(6.0, 7.0 + lift, -6.0, -7.0 + lift);

        // Multi-layer feathered soft drop shadow on hover (authentic elevated card feel!)
        if (t_ > 0.01) {
            p.setPen(Qt::NoPen);
            struct ShadowLayer { qreal expand; qreal dy; int alpha; };
            const ShadowLayer layers[] = {
                {3.5, 4.2, 8},
                {2.2, 3.0, 13},
                {1.0, 1.8, 18},
                {0.2, 0.9, 22},
            };
            double strength = pressed_ ? (t_ * 0.55) : t_;
            for (const auto& sl : layers) {
                QRectF sr = pill.adjusted(-sl.expand, -sl.expand * 0.5 + sl.dy,
                                          sl.expand, sl.expand * 0.7 + sl.dy);
                p.setBrush(QColor(15, 23, 42, static_cast<int>(sl.alpha * strength)));
                p.drawRoundedRect(sr, 9.0 + sl.expand * 0.5, 9.0 + sl.expand * 0.5);
            }

            // Crisp floating white surface with soft cool-blue border highlight
            p.setBrush(QColor(255, 255, 255, static_cast<int>(255 * std::min(1.0, t_ * 1.15))));
            p.setPen(QPen(QColor(218, 227, 242, static_cast<int>(220 * t_)), 1.0));
            p.drawRoundedRect(pill, 8.0, 8.0);
        }

        // Interpolate icon & text color smoothly from #161717 -> #1D63DB
        QColor fg(
            static_cast<int>(22 + (29  - 22) * t_),
            static_cast<int>(23 + (99  - 23) * t_),
            static_cast<int>(23 + (219 - 23) * t_));

        QFont f = font();
        f.setPixelSize(14);
        QFontMetrics fm(f);

        const int icon_sz = 18;
        const int text_w = label_.isEmpty() ? 0 : fm.horizontalAdvance(label_);
        const int gap_ico = label_.isEmpty() ? 0 : 8;

        QFont bf = font();
        bf.setPixelSize(10);
        QFontMetrics bfm(bf);
        const int badge_w = badge_text_.isEmpty() ? 0 : (bfm.horizontalAdvance(badge_text_) + 6);

        const int total_w = icon_sz + gap_ico + text_w; // badge hangs off the top-right corner
        qreal x = pill.center().x() - total_w * 0.5;
        if (badge_w > 0) x = std::min<qreal>(x, width() - total_w - badge_w - 3.0);
        const qreal cy = pill.center().y();

        QIcon ico = MakeVectorIcon(icon_kind_, fg, icon_sz);
        ico.paint(&p, QRect(static_cast<int>(std::round(x)),
                            static_cast<int>(std::round(cy - icon_sz * 0.5)),
                            icon_sz, icon_sz));
        x += icon_sz + gap_ico;

        if (!label_.isEmpty()) {
            p.setFont(f);
            p.setPen(fg);
            p.drawText(QRectF(x, pill.top(), text_w + 4.0, pill.height()),
                       Qt::AlignVCenter | Qt::AlignLeft, label_);
            x += text_w;
        }

        if (!badge_text_.isEmpty()) {
            QRectF br(x + 1.0, cy - 15.0, badge_w, 13.0);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0xA2, 0x69, 0x34));
            p.drawRoundedRect(br, 2.0, 2.0);
            p.setFont(bf);
            p.setPen(Qt::white);
            p.drawText(br, Qt::AlignCenter, badge_text_);
        }
    }

private:
    void AnimateTo(double end_v) {
        if (!anim_) return;
        anim_->stop();
        anim_->setStartValue(t_);
        anim_->setEndValue(end_v);
        anim_->start();
    }

    QString icon_kind_;
    QString label_;
    QString badge_text_;
    double t_ = 0.0;
    bool hovered_ = false;
    bool pressed_ = false;
    QVariantAnimation* anim_ = nullptr;
};

// Quick Launch Circular Tile Button (+ 添加 / Saved App Shortcut) with smooth shadow lift on hover
class QuickLaunchTileButton : public QPushButton {
public:
    QuickLaunchTileButton(const QString& label, bool is_add_btn, QWidget* parent = nullptr)
        : QPushButton(parent), label_(label), is_add_(is_add_btn)
    {
        setCursor(Qt::PointingHandCursor);
        setFixedSize(96, 92);
        setFlat(true);
        anim_ = new QVariantAnimation(this);
        anim_->setDuration(155);
        anim_->setEasingCurve(QEasingCurve::OutCubic);
        connect(anim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            t_ = v.toDouble();
            update();
        });
    }

protected:
    void enterEvent(QEnterEvent* e) override {
        AnimateTo(1.0);
        QPushButton::enterEvent(e);
    }

    void leaveEvent(QEvent* e) override {
        AnimateTo(0.0);
        QPushButton::leaveEvent(e);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const qreal lift = -2.0 * t_;
        const qreal cx = width() * 0.5;
        const qreal cy = 34.0 + lift;
        const qreal rad = 22.0;

        // Subtle soft shadow under circle on hover
        if (t_ > 0.01) {
            p.setPen(Qt::NoPen);
            for (int k = 3; k >= 1; --k) {
                p.setBrush(QColor(15, 23, 42, static_cast<int>((14 - k * 3) * t_)));
                p.drawEllipse(QPointF(cx, cy + k * 1.4), rad + k * 1.1, rad + k * 1.1);
            }
        }

        if (is_add_) {
            QColor bg(
                static_cast<int>(233 + (255 - 233) * t_),
                static_cast<int>(236 + (255 - 236) * t_),
                static_cast<int>(238 + (255 - 238) * t_));
            p.setBrush(bg);
            p.setPen(t_ > 0.05 ? QPen(QColor(43, 117, 243, static_cast<int>(150 * t_)), 1.2) : Qt::NoPen);
            p.drawEllipse(QPointF(cx, cy), rad, rad);

            QColor pc(
                static_cast<int>(110 + (29 - 110) * t_),
                static_cast<int>(120 + (99 - 120) * t_),
                static_cast<int>(136 + (219 - 136) * t_));
            p.setPen(QPen(pc, 1.6, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(cx - 7.0, cy), QPointF(cx + 7.0, cy));
            p.drawLine(QPointF(cx, cy - 7.0), QPointF(cx, cy + 7.0));
        } else {
            QLinearGradient g(cx - rad, cy - rad, cx + rad, cy + rad);
            g.setColorAt(0.0, QColor(59, 130, 246));
            g.setColorAt(1.0, QColor(37, 99, 235));
            p.setPen(Qt::NoPen);
            p.setBrush(g);
            p.drawEllipse(QPointF(cx, cy), rad, rad);

            QFont mf = font();
            mf.setPixelSize(16);
            mf.setBold(true);
            p.setFont(mf);
            p.setPen(Qt::white);
            QString glyph = label_.isEmpty() ? QStringLiteral("A") : label_.left(1).toUpper();
            p.drawText(QRectF(cx - rad, cy - rad, rad * 2.0, rad * 2.0), Qt::AlignCenter, glyph);
        }

        QFont lf = font();
        lf.setPixelSize(12);
        lf.setWeight(t_ > 0.5 ? QFont::DemiBold : QFont::Normal);
        p.setFont(lf);
        p.setPen(is_add_
            ? QColor(static_cast<int>(22 + (29 - 22) * t_),
                     static_cast<int>(23 + (99 - 23) * t_),
                     static_cast<int>(23 + (219 - 23) * t_))
            : QColor(static_cast<int>(31 + (29 - 31) * t_),
                     static_cast<int>(35 + (99 - 35) * t_),
                     static_cast<int>(41 + (219 - 41) * t_)));
        QString elided = p.fontMetrics().elidedText(label_, Qt::ElideRight, width() - 8);
        p.drawText(QRectF(4, 62 + lift * 0.4, width() - 8, 22), Qt::AlignHCenter | Qt::AlignTop, elided);
    }

private:
    void AnimateTo(double end_v) {
        if (!anim_) return;
        anim_->stop();
        anim_->setStartValue(t_);
        anim_->setEndValue(end_v);
        anim_->start();
    }

    QString label_;
    bool is_add_ = false;
    double t_ = 0.0;
    QVariantAnimation* anim_ = nullptr;
};

#ifdef __APPLE__
// Mandatory macOS onboarding wizard: guides & enforces granting Screen Recording + Accessibility permissions
void ShowMacPermissionOnboardingIfNeeded(QWidget* parent) {
    if (HasMacScreenRecordingPermission() && HasMacAccessibilityPermission()) {
        return;
    }

    auto* dlg = new QDialog(parent);
    dlg->setWindowTitle(QStringLiteral("OpenRemote · macOS 首次权限引导"));
    dlg->setModal(true);
    dlg->setFixedWidth(540);
    dlg->setWindowFlags(Qt::Dialog | Qt::WindowTitleHint | Qt::WindowCloseButtonHint);
    dlg->setStyleSheet("QDialog { background-color:#FFFFFF; }");

    auto* root = new QVBoxLayout(dlg);
    root->setContentsMargins(28, 24, 28, 22);
    root->setSpacing(14);

    auto* title = new QLabel(QStringLiteral("首次使用请开启以下两项 macOS 必要权限"), dlg);
    title->setStyleSheet("color:#111827; font-size:18px; font-weight:700; background:transparent;");
    root->addWidget(title);

    auto* sub = new QLabel(QStringLiteral("为确保画面超低延迟采集、窗口拖动及键鼠精准控制正常工作，请在系统设置中勾选允许 OpenRemote。"), dlg);
    sub->setWordWrap(true);
    sub->setStyleSheet("color:#6B7280; font-size:13px; background:transparent;");
    root->addWidget(sub);

    auto make_step = [&](const QString& step_title, const QString& desc, QLabel*& badge_out, std::function<void()> on_open) {
        auto* card = new QFrame(dlg);
        card->setProperty("class", "SubCard");
        auto* row = new QHBoxLayout(card);
        row->setContentsMargins(16, 14, 16, 14);
        row->setSpacing(12);

        auto* left = new QVBoxLayout();
        left->setSpacing(4);
        auto* hrow = new QHBoxLayout();
        hrow->setSpacing(8);
        auto* t = new QLabel(step_title, card);
        t->setStyleSheet("color:#181D26; font-size:14px; font-weight:700; background:transparent;");
        hrow->addWidget(t);
        badge_out = new QLabel(QStringLiteral("● 未授权"), card);
        badge_out->setStyleSheet("background-color:#FFE4E6; color:#BE123C; border-radius:9px; padding:2px 8px; font-size:11px; font-weight:700;");
        hrow->addWidget(badge_out);
        hrow->addStretch(1);
        left->addLayout(hrow);

        auto* d = new QLabel(desc, card);
        d->setWordWrap(true);
        d->setStyleSheet("color:#6B7280; font-size:12px; background:transparent;");
        left->addWidget(d);
        row->addLayout(left, 1);

        auto* btn = new QPushButton(QStringLiteral("前往开启"), card);
        btn->setProperty("class", "PrimaryBtn");
        QObject::connect(btn, &QPushButton::clicked, dlg, [on_open]() { on_open(); });
        row->addWidget(btn);

        root->addWidget(card);
    };

    QLabel* scr_badge = nullptr;
    QLabel* acc_badge = nullptr;
    make_step(
        QStringLiteral("1. 屏幕录制权限"),
        QStringLiteral("用于 ScreenCaptureKit 硬件采集本机画面（系统设置 → 隐私与安全性 → 屏幕录制）"),
        scr_badge,
        []() { RequestMacScreenRecordingPermission(); });
    make_step(
        QStringLiteral("2. 辅助功能权限（键鼠控制）"),
        QStringLiteral("用于接收远端鼠标移动、拖动窗口、点击按钮及键盘输入（隐私与安全性 → 辅助功能）"),
        acc_badge,
        []() { RequestMacAccessibilityPermission(); });

    auto* tip = new QLabel(QStringLiteral(
        "若已在系统设置中勾选但仍显示「未授权」：\n"
        "因为未公证的自编译更新会改变签名哈希，macOS 会保留旧版授权条目导致新包不生效。\n"
        "请点击下方「清理旧授权缓存」，再重新勾选两项权限并点击「重启应用生效」。"), dlg);
    tip->setWordWrap(true);
    tip->setStyleSheet("background-color:#E6F2FF; color:#1D63DB; border-radius:8px; padding:10px 12px; font-size:12px;");
    root->addWidget(tip);

    auto* btn_row = new QHBoxLayout();
    btn_row->setSpacing(8);

    auto* reset_btn = new QPushButton(QStringLiteral("清理旧授权缓存"), dlg);
    reset_btn->setProperty("class", "SecondaryBtn");
    QObject::connect(reset_btn, &QPushButton::clicked, dlg, [reset_btn]() {
        ResetMacStaleTccPermissions();
        reset_btn->setText(QStringLiteral("✓ 已清理，请重新勾选"));
    });
    btn_row->addWidget(reset_btn);

    auto* restart_btn = new QPushButton(QStringLiteral("重启应用生效"), dlg);
    restart_btn->setProperty("class", "SecondaryBtn");
    QObject::connect(restart_btn, &QPushButton::clicked, dlg, []() {
        QProcess::startDetached(QCoreApplication::applicationFilePath(), QCoreApplication::arguments().mid(1));
        QCoreApplication::quit();
    });
    btn_row->addWidget(restart_btn);
    btn_row->addStretch(1);

    auto* skip_btn = new QPushButton(QStringLiteral("直接进入"), dlg);
    skip_btn->setProperty("class", "SecondaryBtn");
    QObject::connect(skip_btn, &QPushButton::clicked, dlg, &QDialog::accept);
    btn_row->addWidget(skip_btn);

    auto* done_btn = new QPushButton(QStringLiteral("等待两项权限开启..."), dlg);
    done_btn->setProperty("class", "PrimaryBtn");
    done_btn->setEnabled(false);
    QObject::connect(done_btn, &QPushButton::clicked, dlg, &QDialog::accept);
    btn_row->addWidget(done_btn);
    root->addLayout(btn_row);

    auto* poll = new QTimer(dlg);
    poll->setInterval(800);
    auto refresh = [scr_badge, acc_badge, done_btn]() {
        bool scr_ok = HasMacScreenRecordingPermission();
        bool acc_ok = HasMacAccessibilityPermission();
        scr_badge->setText(scr_ok ? QStringLiteral("✓ 已授权") : QStringLiteral("● 未授权"));
        scr_badge->setStyleSheet(scr_ok
            ? "background-color:#DCFCE7; color:#15803D; border-radius:9px; padding:2px 8px; font-size:11px; font-weight:700;"
            : "background-color:#FFE4E6; color:#BE123C; border-radius:9px; padding:2px 8px; font-size:11px; font-weight:700;");
        acc_badge->setText(acc_ok ? QStringLiteral("✓ 已授权") : QStringLiteral("● 未授权"));
        acc_badge->setStyleSheet(acc_ok
            ? "background-color:#DCFCE7; color:#15803D; border-radius:9px; padding:2px 8px; font-size:11px; font-weight:700;"
            : "background-color:#FFE4E6; color:#BE123C; border-radius:9px; padding:2px 8px; font-size:11px; font-weight:700;");
        bool all_ok = scr_ok && acc_ok;
        done_btn->setEnabled(all_ok);
        done_btn->setText(all_ok ? QStringLiteral("权限已就绪，开始使用") : QStringLiteral("等待两项权限开启..."));
    };
    QObject::connect(poll, &QTimer::timeout, dlg, refresh);
    refresh();
    poll->start();

    dlg->exec();
    dlg->deleteLater();
}
#endif

} // namespace

MainWindow::MainWindow(const QString& profile_name, QWidget* parent)
    : QMainWindow(parent), profile_name_(profile_name), selected_device_id_(kSelfDeviceKey)
{
    setWindowTitle(profile_name_ == "default"
        ? QStringLiteral("OpenRemote")
        : QStringLiteral("OpenRemote [%1]").arg(profile_name_));
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowMinimizeButtonHint |
                   Qt::WindowMaximizeButtonHint | Qt::WindowSystemMenuHint);
    setWindowIcon(CreateAppIcon());
    resize(960, 690);
    setMinimumSize(900, 600);

    host_transport_.BindLocal(0);
    viewer_transport_.BindLocal(0);

    lan_ips_ = CurrentLanIps();

    BuildUi();
    ApplyNativeWindowChrome(this);
    LoadSettings();
    RebuildDeviceViews();
    RefreshSelectedDeviceHero();

    connect(&signal_client_, &SignalClient::connectionStateChanged, this, &MainWindow::onSignalStateChanged);
    connect(&signal_client_, &SignalClient::registered, this, &MainWindow::onRegistered);
    connect(&signal_client_, &SignalClient::incomingCall, this, &MainWindow::onIncomingCall);
    connect(&signal_client_, &SignalClient::connectAck, this, &MainWindow::onConnectAck);
    connect(&signal_client_, &SignalClient::peerDisconnected, this, &MainWindow::onPeerDisconnected);
    connect(&signal_client_, &SignalClient::deviceStatus, this, &MainWindow::onDeviceStatus);
    status_timer_.setInterval(5000);
    connect(&status_timer_, &QTimer::timeout, this, [this]() {
        if (isVisible() && !isMinimized()) QueryDeviceStatus();
    });
    status_timer_.start();
    network_timer_.setInterval(4000);
    connect(&network_timer_, &QTimer::timeout, this, &MainWindow::WatchNetwork);
    network_timer_.start();
    connect(&signal_client_, &SignalClient::logMessage, this, &MainWindow::onAppendLog);
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, &MainWindow::onLocalClipboardChanged);
#ifdef __APPLE__
    // Qt looks at the clipboard only when this program comes to the front, but who controls this Mac works in another
    auto* clipboard_timer = new QTimer(this);
    connect(clipboard_timer, &QTimer::timeout, this, [this, seen = MacClipboardChangeCount()]() mutable {
        const long now = MacClipboardChangeCount();
        if (std::exchange(seen, now) != now && (HostActive() || video_window_)) emit QApplication::clipboard()->dataChanged();
    });
    clipboard_timer->start(500);
#endif

    host_stats_timer_.setInterval(700);
    connect(&host_stats_timer_, &QTimer::timeout, this, &MainWindow::onHostStatsTick);
    host_stats_timer_.start();

    update_reconnect_.request = [this]() {
        if (!video_window_ || !signal_client_.IsConnected()) return false;
        pending_viewer_alias_ = video_window_->TargetAlias();
        pending_viewer_view_only_ = video_window_->IsViewOnly();
        RequestViewerSession(video_window_->TargetId(), pending_viewer_pwd_);
        return true;
    };
    update_reconnect_.gave_up = [this](const QString& why) {
        onAppendLog(QStringLiteral("[主控] 远端更新后未能自动重连: %1").arg(why.isEmpty() ? QStringLiteral("等待超时") : why));
        StopUpdateReconnect();
        if (video_window_) video_window_->ShowUpdateFailed(why);
    };

    net_mgr_ = new QNetworkAccessManager(this);
    SetupSystemTray();
    UpdatePowerAssertion();
    ApplyAutoStart(auto_start_chk_ && auto_start_chk_->isChecked());
    power_mgr_.StartWakeObserver([this]() {
        QMetaObject::invokeMethod(this, [this]() {
            if (HostActive()) {
                remote_host_.NotifyDisplayWoke();
                // An incoming call wakes the display itself. Probing NAT now would read from the UDP socket the
                // session is using and steal its packets, so leave a working connection alone.
                if (signal_client_.IsConnected()) {
                    onAppendLog(QStringLiteral("[电源] 屏幕已唤醒，正在重启屏幕采集"));
                    return;
                }
            }
            onAppendLog(QStringLiteral("[电源] 检测到系统/屏幕唤醒，立即刷新 NAT 映射并重连信令..."));
            onProbeAndRegister();
        }, Qt::QueuedConnection);
    });

    QTimer::singleShot(150, this, &MainWindow::onProbeAndRegister);
    if (auto_update_chk_ && auto_update_chk_->isChecked()) {
        QTimer::singleShot(4500, this, [this]() { CheckForUpdates(true); });
    }
    // A computer that is only ever controlled runs for weeks and would never hear of a new version
    auto* update_timer = new QTimer(this);
    connect(update_timer, &QTimer::timeout, this, [this]() {
        if (auto_update_chk_->isChecked() && !video_window_ && !HostBusy() && !QApplication::activeModalWidget()) CheckForUpdates(true);
    });
    update_timer->start(std::chrono::hours(4));
#ifdef _WIN32
    QTimer::singleShot(350, this, &MainWindow::EnsureFirewallRule);
#endif
#ifdef __APPLE__
    QTimer::singleShot(280, this, [this]() { ShowMacPermissionOnboardingIfNeeded(this); });
#endif
}

#ifdef _WIN32
// Direct connections need an inbound rule. Looks for it at every start and adds it; Windows may ask for consent.
void MainWindow::EnsureFirewallRule() {
    struct Result { bool added = false, ok = true; };
    auto result = std::make_shared<Result>(); // the window may be gone before Windows gets its answer
    auto* t = QThread::create([result, exe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath())]() {
        auto allowed = [&exe](bool& known) {
            QProcess proc;
            proc.start(QStringLiteral("netsh"), {QStringLiteral("advfirewall"), QStringLiteral("firewall"), QStringLiteral("show"),
                                                 QStringLiteral("rule"), QStringLiteral("name=OpenRemote"), QStringLiteral("verbose")});
            known = proc.waitForFinished(10000);
            return known && proc.exitCode() == 0 && QString::fromLocal8Bit(proc.readAllStandardOutput()).contains(exe, Qt::CaseInsensitive);
        };
        bool known = false;
        if (allowed(known) || !known) return;
        const std::wstring args = QStringLiteral(
            "/c netsh advfirewall firewall delete rule name=\"OpenRemote\" >nul 2>&1 & "
            "netsh advfirewall firewall add rule name=\"OpenRemote\" dir=in action=allow program=\"%1\" enable=yes profile=any edge=yes")
            .arg(exe).toStdWString();
        SHELLEXECUTEINFOW ei{};
        ei.cbSize = sizeof(ei);
        ei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
        ei.lpVerb = L"runas";
        ei.lpFile = L"cmd.exe";
        ei.lpParameters = args.c_str();
        ei.nShow = SW_HIDE;
        if (ShellExecuteExW(&ei) && ei.hProcess) {
            WaitForSingleObject(ei.hProcess, 15000);
            CloseHandle(ei.hProcess);
        }
        result->added = true;
        result->ok = allowed(known);
    });
    connect(t, &QThread::finished, this, [this, result]() {
        firewall_blocked_ = !result->ok;
        if (result->added) {
            onAppendLog(result->ok ? QStringLiteral("[防火墙] 已自动放行 OpenRemote") : QStringLiteral("[防火墙] 未能放行 OpenRemote，直连可能失败"));
        }
        RefreshNetworkStatus();
    });
    connect(t, &QThread::finished, t, &QObject::deleteLater);
    t->start();
}
#endif

MainWindow::~MainWindow() {
    if (probe_thread_) probe_thread_->wait();
    PrepareQuit();
    if (video_window_) {
        video_window_->close();
        video_window_ = nullptr;
    }
    if (host_stop_thread_ && !host_stop_thread_->wait(8000)) std::_Exit(0);
    remote_host_.Stop();
    signal_client_.DisconnectFromServer();
}

void MainWindow::ShowAndActivate() {
    bool was_hidden = !isVisible();
    if (isMinimized()) showNormal();
    show();
    raise();
    activateWindow();
    if (was_hidden) {
        AnimateWindowReveal(this);
    }
}

void MainWindow::PrepareQuit() {
    if (really_quit_) return;
    really_quit_ = true;
    self_heal::Quitting();
    SaveSettings();
    power_mgr_.StopWakeObserver();
    power_mgr_.SetKeepDisplayAwake(false);
    power_mgr_.SetPreventSystemSleep(false);
    if (tray_icon_) {
        tray_icon_->hide();
    }
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (!really_quit_ && close_action_combo_->currentData().toBool() &&
        tray_icon_ && QSystemTrayIcon::isSystemTrayAvailable()) {
        event->ignore();
        hide();
        return;
    }
    PrepareQuit();
    QMainWindow::closeEvent(event);
    QCoreApplication::quit();
}

void MainWindow::SetupSystemTray() {
    if (!QSystemTrayIcon::isSystemTrayAvailable()) return;
    tray_icon_ = new QSystemTrayIcon(CreateAppIcon(), this);
    tray_menu_ = new QMenu(this);

    auto* show_act = tray_menu_->addAction(QStringLiteral("显示主界面"));
    connect(show_act, &QAction::triggered, this, &MainWindow::ShowAndActivate);

    tray_id_act_ = tray_menu_->addAction(QStringLiteral("本机控制码: %1 (点击复制)").arg(FormatDeviceId(device_id_)));
    connect(tray_id_act_, &QAction::triggered, this, [this]() {
        QApplication::clipboard()->setText(device_id_);
        if (tray_icon_) {
            tray_icon_->showMessage(QStringLiteral("已复制本机控制码"),
                                    QStringLiteral("设备识别码 %1 已复制到剪贴板").arg(FormatDeviceId(device_id_)),
                                    QSystemTrayIcon::Information, 2000);
        }
    });

    tray_menu_->addSeparator();

    tray_allow_act_ = tray_menu_->addAction(QStringLiteral("允许被远控"));
    tray_allow_act_->setCheckable(true);
    tray_allow_act_->setChecked(allow_control_chk_ ? allow_control_chk_->isChecked() : true);
    connect(tray_allow_act_, &QAction::toggled, this, [this](bool on) {
        if (allow_control_chk_ && allow_control_chk_->isChecked() != on) {
            allow_control_chk_->setChecked(on);
        }
    });

    tray_autostart_act_ = tray_menu_->addAction(QStringLiteral("开机自动启动"));
    tray_autostart_act_->setCheckable(true);
    tray_autostart_act_->setChecked(auto_start_chk_ ? auto_start_chk_->isChecked() : true);
    connect(tray_autostart_act_, &QAction::toggled, this, [this](bool on) {
        if (auto_start_chk_ && auto_start_chk_->isChecked() != on) {
            auto_start_chk_->setChecked(on);
        }
    });

    auto* update_act = tray_menu_->addAction(QStringLiteral("检查更新..."));
    connect(update_act, &QAction::triggered, this, [this]() { CheckForUpdates(false); });

    tray_menu_->addSeparator();

    auto* quit_act = tray_menu_->addAction(QStringLiteral("退出 OpenRemote"));
    connect(quit_act, &QAction::triggered, this, [this]() {
        PrepareQuit();
        QCoreApplication::quit();
    });

    tray_icon_->setContextMenu(tray_menu_);
    connect(tray_icon_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
            ShowAndActivate();
        }
    });
    UpdateTrayStatus();
    tray_icon_->show();
}

void MainWindow::UpdateTrayStatus() {
    if (!tray_icon_) return;
    QString st = HostActive()
        ? QStringLiteral("被控中")
        : (signal_client_.IsConnected() ? QStringLiteral("在线待机") : QStringLiteral("连接中"));
    tray_icon_->setToolTip(QStringLiteral("OpenRemote v%1 · %2 (%3)")
        .arg(QString::fromLatin1(kOpenRemoteVersion), FormatDeviceId(device_id_), st));
    if (tray_id_act_) {
        tray_id_act_->setText(QStringLiteral("本机控制码: %1 (点击复制)").arg(FormatDeviceId(device_id_)));
    }
    if (tray_allow_act_ && allow_control_chk_) {
        QSignalBlocker b(tray_allow_act_);
        tray_allow_act_->setChecked(allow_control_chk_->isChecked());
    }
    if (tray_autostart_act_ && auto_start_chk_) {
        QSignalBlocker b(tray_autostart_act_);
        tray_autostart_act_->setChecked(auto_start_chk_->isChecked());
    }
}

void MainWindow::ApplyAutoStart(bool enable) {
    // Only manage OS startup entries for the default profile so multi-instance dev profiles never collide
    if (profile_name_ != "default") return;
#ifdef _WIN32
    QSettings runReg(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run"),
                     QSettings::NativeFormat);
    if (enable) {
        QString exePath = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
        runReg.setValue(QStringLiteral("OpenRemote"), QStringLiteral("\"%1\" --background").arg(exePath));
    } else {
        runReg.remove(QStringLiteral("OpenRemote"));
    }
#elif defined(__APPLE__)
    QString dirPath = QDir::homePath() + QStringLiteral("/Library/LaunchAgents");
    QString plistPath = dirPath + QStringLiteral("/com.openremote.client.plist");
    if (enable) {
        QDir().mkpath(dirPath);
        QString exePath = QCoreApplication::applicationFilePath();
        QFile f(plistPath);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            QTextStream ts(&f);
            ts << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
               << "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
               << "<plist version=\"1.0\">\n<dict>\n"
               << "  <key>Label</key><string>com.openremote.client</string>\n"
               << "  <key>ProgramArguments</key>\n  <array>\n"
               << "    <string>" << exePath.toHtmlEscaped() << "</string>\n"
               << "    <string>--background</string>\n"
               << "  </array>\n"
               << "  <key>RunAtLoad</key><true/>\n"
               << "  <key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>\n"
               << "  <key>LimitLoadToSessionType</key><string>Aqua</string>\n"
               << "  <key>ProcessType</key><string>Interactive</string>\n"
               << "</dict>\n</plist>\n";
            f.close();
        }
    } else {
        QFile::remove(plistPath);
    }
#else
    (void)enable;
#endif
}

void MainWindow::CheckForUpdates(bool silent) {
    if (checking_update_ || !net_mgr_) return;
    checking_update_ = true;
    if (check_update_btn_) {
        check_update_btn_->setEnabled(false);
        check_update_btn_->setText(QStringLiteral("检查中..."));
    }

    QNetworkRequest req{QUrl(QString::fromLatin1(kOpenRemoteUpdateManifestUrl))};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader,
                  QStringLiteral("OpenRemote/%1").arg(QString::fromLatin1(kOpenRemoteVersion)));
    req.setTransferTimeout(12000);

    QNetworkReply* reply = net_mgr_->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, silent]() {
        checking_update_ = false;
        if (check_update_btn_) {
            check_update_btn_->setEnabled(true);
            check_update_btn_->setText(QStringLiteral("检查更新"));
        }

        const auto err = reply->error();
        const QString err_str = reply->errorString();
        const QByteArray body = reply->readAll();
        reply->deleteLater();

        if (err != QNetworkReply::NoError || body.isEmpty()) {
            onAppendLog(QStringLiteral("[更新] 检查更新失败: %1").arg(err_str));
            if (!silent) {
                QMessageBox::warning(this, QStringLiteral("检查更新失败"),
                    QStringLiteral("无法连接到更新服务器（GitHub Releases）：\n%1\n\n请检查网络或稍后重试。").arg(err_str));
            }
            return;
        }

        QJsonParseError pe{};
        QJsonDocument doc = QJsonDocument::fromJson(body, &pe);
        if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
            if (!silent) {
                QMessageBox::warning(this, QStringLiteral("检查更新失败"),
                                     QStringLiteral("版本清单格式无效，请稍后重试。"));
            }
            return;
        }

        QJsonObject o = doc.object();
        QString remote_ver = o.value("version").toString();
        int remote_build = o.value("build").toInt(0);
        QString remote_commit = o.value("commit").toString();
        QString notes = o.value("notes").toString();
        QStringList missed; // what changed since this version, newest first
        for (const auto& v : o.value("changelog").toArray()) {
            const QJsonObject e = v.toObject();
            if (e.value("build").toInt() <= kOpenRemoteBuildNumber || missed.size() >= 24) continue;
            missed << QStringLiteral("v1.2.%1").arg(e.value("build").toInt());
            missed << e.value("notes").toString().split('\n', Qt::SkipEmptyParts);
        }
        if (kOpenRemoteBuildNumber > 0 && !missed.isEmpty()) {
            if (missed.size() > 24) missed = missed.mid(0, 24) << QStringLiteral("…");
            for (QString& l : missed) if (l.startsWith("- ")) l = QStringLiteral("• ") + l.mid(2);
            notes = missed.size() > 1 && missed.filter(QRegularExpression("^v1")).size() == 1 ? missed.mid(1).join('\n') : missed.join('\n');
        }
#ifdef __APPLE__
        QString dl_url = o.value("macos_url").toString();
#else
        QString dl_url = o.value("windows_url").toString();
#endif

        bool has_update = false;
        const QString local_commit = QString::fromLatin1(kOpenRemoteGitCommit);
        if (!remote_commit.isEmpty() && remote_commit == local_commit) {
            has_update = false;
        } else if (kOpenRemoteBuildNumber > 0) {
            has_update = (remote_build > kOpenRemoteBuildNumber);
        } else {
            has_update = (remote_build > 0 && remote_commit != local_commit);
        }

        if (!has_update) {
            onAppendLog(QStringLiteral("[更新] 当前已是最新版本 v%1 (%2)")
                .arg(QString::fromLatin1(kOpenRemoteVersion), QString::fromLatin1(kOpenRemoteGitCommit)));
            if (!silent) {
                QMessageBox::information(this, QStringLiteral("检查更新"),
                    QStringLiteral("当前已是最新版本！\n\n当前版本：v%1 (%2)\n最新构建：v%3 (%4)")
                        .arg(QString::fromLatin1(kOpenRemoteVersion),
                             QString::fromLatin1(kOpenRemoteGitCommit),
                             remote_ver.isEmpty() ? QString::fromLatin1(kOpenRemoteVersion) : remote_ver,
                             remote_commit));
            }
            return;
        }

        onAppendLog(QStringLiteral("[更新] 发现新版本 v%1 (%2)").arg(remote_ver, remote_commit));

        if (silent && !isVisible() && tray_icon_) {
            tray_icon_->showMessage(
                QStringLiteral("发现 OpenRemote 新版本 v%1").arg(remote_ver),
                notes.isEmpty() ? QStringLiteral("右键托盘菜单点击「检查更新」可一键升级。") : notes,
                QSystemTrayIcon::Information, 5000);
            return;
        }

        QMessageBox box(this);
        box.setWindowTitle(QStringLiteral("发现新版本 OpenRemote v%1").arg(remote_ver));
        box.setIcon(QMessageBox::Information);
        box.setText(QStringLiteral("检测到新版本 <b>v%1</b>（当前 v%2）")
            .arg(remote_ver, QString::fromLatin1(kOpenRemoteVersion)));
        box.setInformativeText(QStringLiteral("%1\n\n是否立即下载并自动更新？")
            .arg(notes.isEmpty() ? QStringLiteral("性能优化与问题修复") : notes));
        QPushButton* btn_now = box.addButton(QStringLiteral("立即下载并更新"), QMessageBox::AcceptRole);
        QPushButton* btn_web = box.addButton(QStringLiteral("浏览器打开"), QMessageBox::ActionRole);
        box.addButton(QStringLiteral("稍后再说"), QMessageBox::RejectRole);
        box.setDefaultButton(btn_now);
        box.exec();

        if (box.clickedButton() == btn_now && !dl_url.isEmpty()) {
            StartDownloadAndInstallUpdate(dl_url, remote_ver);
        } else if (box.clickedButton() == btn_web) {
            QDesktopServices::openUrl(QUrl(QString::fromLatin1(kOpenRemoteReleasesPageUrl)));
        }
    });
}

void MainWindow::StartDownloadAndInstallUpdate(const QString& url_str, const QString& remote_version) {
    if (!net_mgr_ || url_str.isEmpty()) return;

    QString tmp_dir = QStandardPaths::writableLocation(QStandardPaths::TempLocation) + QStringLiteral("/OpenRemoteUpdate");
    QDir().mkpath(tmp_dir);
#ifdef __APPLE__
    QString pkg_path = tmp_dir + QStringLiteral("/OpenRemote-macOS-arm64.dmg");
#else
    QString pkg_path = tmp_dir + QStringLiteral("/OpenRemote-Windows-x86_64.zip");
#endif
    QFile::remove(pkg_path);
    auto* out_file = new QFile(pkg_path, this);
    if (!out_file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        out_file->deleteLater();
        QMessageBox::warning(this, QStringLiteral("更新失败"),
                             QStringLiteral("无法写入临时下载文件：%1").arg(pkg_path));
        return;
    }

    auto* dlg = new QProgressDialog(
        QStringLiteral("正在下载 OpenRemote v%1 ...").arg(remote_version),
        QStringLiteral("取消"), 0, 100, this);
    dlg->setWindowTitle(QStringLiteral("应用内更新"));
    dlg->setWindowModality(Qt::WindowModal);
    dlg->setMinimumWidth(380);
    dlg->setAutoClose(false);
    dlg->setAutoReset(false);
    dlg->show();

    // Whoever is watching this computer sees how far it is
    auto* tell_viewer = new QTimer(dlg);
    connect(tell_viewer, &QTimer::timeout, this, [this, dlg]() {
        remote_host_.SendUpdateState(HOST_UPDATE_DOWNLOADING, static_cast<uint8_t>(std::clamp(dlg->value(), 0, 100)));
    });
    tell_viewer->start(500);

    QNetworkRequest req{QUrl(url_str)};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader,
                  QStringLiteral("OpenRemote/%1").arg(QString::fromLatin1(kOpenRemoteVersion)));

    QNetworkReply* reply = net_mgr_->get(req);
    connect(dlg, &QProgressDialog::canceled, reply, &QNetworkReply::abort);

    connect(reply, &QNetworkReply::readyRead, this, [reply, out_file]() {
        if (out_file->isOpen()) out_file->write(reply->readAll());
    });

    connect(reply, &QNetworkReply::downloadProgress, this, [dlg, remote_version](qint64 recvd, qint64 total) {
        if (total > 0) {
            int pct = static_cast<int>((recvd * 100) / total);
            dlg->setValue(std::clamp(pct, 0, 100));
            dlg->setLabelText(QStringLiteral("正在下载 OpenRemote v%1 ... %2 MB / %3 MB")
                .arg(remote_version)
                .arg(recvd / (1024.0 * 1024.0), 0, 'f', 1)
                .arg(total / (1024.0 * 1024.0), 0, 'f', 1));
        } else {
            dlg->setRange(0, 0);
            dlg->setLabelText(QStringLiteral("正在下载 OpenRemote v%1 ... %2 MB")
                .arg(remote_version)
                .arg(recvd / (1024.0 * 1024.0), 0, 'f', 1));
        }
    });

    connect(reply, &QNetworkReply::finished, this, [this, reply, out_file, dlg, pkg_path, tmp_dir]() {
        if (out_file->isOpen()) {
            out_file->write(reply->readAll());
            out_file->flush();
            out_file->close();
        }
        const auto err = reply->error();
        const QString err_str = reply->errorString();
        reply->deleteLater();
        out_file->deleteLater();
        dlg->close();
        dlg->deleteLater();

        if (err != QNetworkReply::NoError) {
            remote_host_.SendUpdateState(HOST_UPDATE_NONE, 0);
            QFile::remove(pkg_path);
            if (err != QNetworkReply::OperationCanceledError) {
                QMessageBox::warning(this, QStringLiteral("下载失败"),
                    QStringLiteral("下载更新包失败：%1").arg(err_str));
            }
            return;
        }

        const qint64 pid = QCoreApplication::applicationPid();
#ifdef _WIN32
        QString install_dir = QDir::toNativeSeparators(QCoreApplication::applicationDirPath());
        QString exe_path = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
        QString zip_native = QDir::toNativeSeparators(pkg_path);
        QString stage_dir = QDir::toNativeSeparators(tmp_dir + QStringLiteral("/stage"));
        QString ps_path = QDir::toNativeSeparators(tmp_dir + QStringLiteral("/apply_update.ps1"));

        QFile ps(ps_path);
        if (ps.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            QTextStream ts(&ps);
            ts << "$ErrorActionPreference = 'SilentlyContinue'\n"
               << "Wait-Process -Id " << pid << " -Timeout 20\n"
               << "Start-Sleep -Milliseconds 600\n"
               << "Remove-Item -Recurse -Force '" << stage_dir << "'\n"
               << "Expand-Archive -Path '" << zip_native << "' -DestinationPath '" << stage_dir << "' -Force\n"
               << "Copy-Item -Path '" << stage_dir << "\\*' -Destination '" << install_dir << "' -Recurse -Force\n"
               << "Start-Process -FilePath '" << exe_path << "' -WorkingDirectory '" << install_dir << "'\n"
               << "Remove-Item -Recurse -Force '" << stage_dir << "'\n";
            ps.close();
        }
        QProcess installer;
        // Started from a PowerShell 7 prompt we inherit its module path, and with those modules the Windows
        // PowerShell used here cannot unpack anything: the old version would simply start again
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.remove(QStringLiteral("PSModulePath"));
        installer.setProcessEnvironment(env);
        installer.setProgram(QStringLiteral("powershell.exe"));
        installer.setArguments(
            {QStringLiteral("-NoProfile"), QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
             QStringLiteral("-WindowStyle"), QStringLiteral("Hidden"), QStringLiteral("-File"), ps_path});
        installer.startDetached();
        TellViewerAboutRestart();
        PrepareQuit();
        QCoreApplication::quit();
#elif defined(__APPLE__)
        QString sh_path = tmp_dir + QStringLiteral("/apply_update.sh");
        QFile sh(sh_path);
        if (sh.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            QTextStream ts(&sh);
            ts << "#!/bin/bash\n"
               << "for i in $(seq 1 100); do kill -0 " << pid << " 2>/dev/null || break; sleep 0.2; done\n"
               << "MNT=\"$(mktemp -d /tmp/openremote_mnt.XXXXXX)\"\n"
               << "if hdiutil attach -nobrowse -quiet -mountpoint \"$MNT\" \"" << pkg_path << "\"; then\n"
               << "  if [ -d \"$MNT/OpenRemote.app\" ] && [ -w \"/Applications\" ]; then\n"
               << "    rm -rf /Applications/OpenRemote.app\n"
               << "    cp -R \"$MNT/OpenRemote.app\" /Applications/OpenRemote.app\n"
               << "    xattr -cr /Applications/OpenRemote.app 2>/dev/null || true\n"
               << "    hdiutil detach -quiet \"$MNT\" || true\n"
               << "    open /Applications/OpenRemote.app\n"
               << "    exit 0\n"
               << "  fi\n"
               << "  hdiutil detach -quiet \"$MNT\" || true\n"
               << "fi\n"
               << "open \"" << pkg_path << "\"\n";
            sh.close();
            sh.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        }
        QProcess::startDetached(QStringLiteral("/bin/bash"), {sh_path});
        TellViewerAboutRestart();
        PrepareQuit();
        QCoreApplication::quit();
#endif
    });
}

// The viewer keeps its window open and reconnects by itself (UpdateReconnector). Signing off right away matters: as
// long as the server knows this process, the viewer's request would still reach it instead of the new version.
void MainWindow::TellViewerAboutRestart() {
    if (HostActive()) {
        for (int i = 0; i < 3; ++i) {
            remote_host_.SendUpdateState(HOST_UPDATE_RESTARTING, 100);
            QThread::msleep(20);
        }
        signal_client_.SendDisconnect(active_host_session_id_, active_host_peer_id_, UpdateRestartReason());
    }
    signal_client_.SendUpdating();
    signal_client_.SignOff();
}

void MainWindow::UpdatePowerAssertion() {
    bool keep_online = allow_control_chk_ && allow_control_chk_->isChecked() &&
                       prevent_sleep_chk_ && prevent_sleep_chk_->isChecked();
    power_mgr_.SetPreventSystemSleep(keep_online);
    UpdateTrayStatus();
}

QString MainWindow::GenerateDeviceId() const {
    uint32_t v = QRandomGenerator::global()->bounded(100000000u, 999999999u);
    return QString::number(v);
}

// Letters and digits, both of them, 8 to 16 characters
bool MainWindow::IsGoodPassword(const QString& password) {
    static const QRegularExpression rule(QStringLiteral("^(?=.*[0-9])(?=.*[A-Za-z])[A-Za-z0-9]{8,16}$"));
    return rule.match(password).hasMatch();
}

QString MainWindow::GeneratePassword() {
    static const QString chars = QStringLiteral("abcdefghjkmnpqrstuvwxyz23456789"); // without 0 and o, 1, i and l
    for (;;) {
        QString password;
        while (password.size() < 8) password += chars[QRandomGenerator::system()->bounded(static_cast<int>(chars.size()))];
        if (IsGoodPassword(password)) return password; // chance may have left out the digits
    }
}

void MainWindow::SetPassword(const QString& password) {
    password_ = password;
    password_edit_->setText(password);
    weak_password_btn_->setVisible(!IsGoodPassword(password));
    SaveSettings();
    signal_client_.UpdateEndpoint(lan_ips_, host_transport_.LocalPort(),
                                  QString::fromStdString(nat_info_.public_ip),
                                  nat_info_.public_port1,
                                  QString::fromStdString(nat_info_.nat_type), password_);
}

QString MainWindow::FormatDeviceId(const QString& raw) const {
    if (raw.size() == 9) {
        return raw.mid(0, 3) + " " + raw.mid(3, 3) + " " + raw.mid(6, 3);
    }
    return raw;
}

QString MainWindow::CoverImagePath(const QString& dev_id) const {
    QString dir_path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/covers";
    QDir().mkpath(dir_path);
    QString safe_id = dev_id;
    safe_id.replace(QRegularExpression("[^A-Za-z0-9_-]"), "_");
    return dir_path + "/" + safe_id + ".jpg";
}

void MainWindow::SaveDeviceCover(const QString& dev_id, const QByteArray& jpeg) {
    if (dev_id.isEmpty() || QImage::fromData(jpeg, "JPEG").isNull()) return;
    QSaveFile f(CoverImagePath(dev_id));
    if (!f.open(QIODevice::WriteOnly)) return;
    f.write(jpeg); // as it came, saving it anew would cost quality
    f.commit();
    if (selected_device_id_ == dev_id) RefreshSelectedDeviceHero();
}

void MainWindow::CopyWithFeedback(const QString& text, QPushButton* btn, const QString& done_text) {
    if (text.isEmpty()) return;
    if (auto* cb = QApplication::clipboard()) {
        cb->setText(text, QClipboard::Clipboard);
    }
    onAppendLog(QStringLiteral("[剪贴板] 已复制")); // not what: it may be the password

    if (!btn) return;
    if (!btn->isVisible() || btn->text().isEmpty()) {
        // Icon-only button, or triggered from a menu: confirm with a tooltip instead of swapping the caption
        QToolTip::showText(QCursor::pos(), done_text, this);
        return;
    }
    QString orig = btn->property("orig_text").toString();
    if (orig.isEmpty()) {
        orig = btn->text();
        btn->setProperty("orig_text", orig);
    }
    btn->setText(done_text);
    QPointer<QPushButton> safe_btn(btn);
    QTimer::singleShot(1600, this, [safe_btn, orig]() {
        if (safe_btn) safe_btn->setText(orig);
    });
}

void MainWindow::BuildUi() {
    auto* central = new QWidget(this);
    central->setObjectName("CentralRoot");
    auto* outer = new QVBoxLayout(central);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // ================= 1. Unified Frameless Title Bar Inside Window (Matches Screenshot) =================
    auto* top_bar = new FramelessTitleBar(this, central);
    auto* tb_lay = new QHBoxLayout(top_bar);
    tb_lay->setContentsMargins(16, 0, 0, 0);
    tb_lay->setSpacing(4);

    tb_lay->addWidget(new BrandLogoWidget(top_bar));
    auto* brand_title = new QLabel(QStringLiteral("OpenRemote"), top_bar);
    brand_title->setObjectName("BrandTitle");
    tb_lay->addWidget(brand_title);
    tb_lay->addStretch(1);

    auto* top_dev_btn = new QPushButton(top_bar);
    top_dev_btn->setProperty("class", "TopIconBtn");
    top_dev_btn->setFixedSize(36, 32);
    top_dev_btn->setIcon(MakeVectorIcon("devices", QColor(40, 42, 44), 17));
    top_dev_btn->setIconSize(QSize(17, 17));
    top_dev_btn->setToolTip(QStringLiteral("开始远程协助"));
    connect(top_dev_btn, &QPushButton::clicked, this, [this]() { onSwitchPage(1); });
    tb_lay->addWidget(top_dev_btn);

    auto* top_log_btn = new QPushButton(top_bar);
    top_log_btn->setProperty("class", "TopIconBtn");
    top_log_btn->setFixedSize(36, 32);
    top_log_btn->setIcon(MakeVectorIcon("log", QColor(40, 42, 44), 16));
    top_log_btn->setIconSize(QSize(16, 16));
    top_log_btn->setToolTip(QStringLiteral("实时链路与打洞日志"));
    connect(top_log_btn, &QPushButton::clicked, this, [this]() { onSwitchPage(4); });
    tb_lay->addWidget(top_log_btn);

    auto* top_set_btn = new QPushButton(top_bar);
    top_set_btn->setProperty("class", "TopIconBtn");
    top_set_btn->setFixedSize(36, 32);
    top_set_btn->setIcon(MakeChromeVectorIcon(ChromeIconKind::MenuLines, QColor(78, 89, 105), 15));
    top_set_btn->setIconSize(QSize(15, 15));
    top_set_btn->setToolTip(QStringLiteral("网络与系统设置"));
    connect(top_set_btn, &QPushButton::clicked, this, [this]() { onSwitchPage(3); });
    tb_lay->addWidget(top_set_btn);

    auto* tb_sep = new QFrame(top_bar);
    tb_sep->setFixedSize(1, 18);
    tb_sep->setStyleSheet("background-color:#D9DFE2; border:none;");
    tb_lay->addSpacing(4);
    tb_lay->addWidget(tb_sep);
    tb_lay->addSpacing(4);

    auto* min_btn = new QPushButton(top_bar);
    min_btn->setProperty("class", "WinCtrlBtn");
    min_btn->setFixedSize(44, 48);
    min_btn->setIcon(MakeChromeVectorIcon(ChromeIconKind::WinMin, QColor(78, 89, 105), 14));
    min_btn->setIconSize(QSize(14, 14));
    min_btn->setToolTip(QStringLiteral("最小化"));
    connect(min_btn, &QPushButton::clicked, this, &QWidget::showMinimized);
    tb_lay->addWidget(min_btn);

    auto* close_btn = new SmoothCloseButton("WinCloseBtn", 46, 48, top_bar);
    close_btn->setToolTip(QStringLiteral("关闭到后台托盘（右键托盘可退出）"));
    connect(close_btn, &QPushButton::clicked, this, &QWidget::close);
    tb_lay->addWidget(close_btn);

    outer->addWidget(top_bar);

    // ================= 2. Body: Left Sidebar + Right Pure White Canvas =================
    auto* body = new QHBoxLayout();
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);

    // ---------- Left Sidebar (UU metrics: 240 wide, 40px rows) ----------
    auto* sidebar = new QWidget(central);
    sidebar->setObjectName("Sidebar");
    sidebar->setFixedWidth(240);
    auto* sb_lay = new QVBoxLayout(sidebar);
    sb_lay->setContentsMargins(4, 6, 4, 6);
    sb_lay->setSpacing(0);

    const QColor nav_blue(51, 131, 251);
    const QColor nav_ink(40, 42, 44);

    auto* g1_header = new SidebarGroupHeader(MakeVectorIcon("devices", nav_ink, 18), QStringLiteral("我的设备"), sidebar);
    sb_lay->addWidget(g1_header);

    auto* dev_scroll = new QScrollArea(sidebar);
    dev_scroll->setWidgetResizable(true);
    dev_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    sidebar_devices_scroll_ = dev_scroll;
    auto* dev_holder = new QWidget(dev_scroll);
    dev_holder->setStyleSheet("background:transparent;");
    sidebar_devices_layout_ = new QVBoxLayout(dev_holder);
    sidebar_devices_layout_->setContentsMargins(0, 0, 0, 0);
    sidebar_devices_layout_->setSpacing(0);
    dev_scroll->setWidget(dev_holder);
    sb_lay->addWidget(dev_scroll);

    g1_header->AddMember(dev_scroll);

    nav_all_devices_btn_ = new SidebarNavButton(MakeVectorIcon("all_devices", nav_blue, 20), 20, 38, 70,
                                                QStringLiteral("全部设备"), sidebar);
    connect(nav_all_devices_btn_, &QPushButton::clicked, this, [this]() { onSwitchPage(1); });
    sb_lay->addWidget(nav_all_devices_btn_);
    g1_header->AddMember(nav_all_devices_btn_);

    auto* g2_header = new SidebarGroupHeader(MakeVectorIcon("grid", nav_ink, 18), QStringLiteral("远程协助"), sidebar);
    sb_lay->addWidget(g2_header);

    nav_assist_btn_ = new SidebarNavButton(MakeVectorIcon("assist", nav_blue, 20), 20, 38, 70,
                                           QStringLiteral("开始协助"), sidebar);
    connect(nav_assist_btn_, &QPushButton::clicked, this, [this]() { onSwitchPage(1); });
    sb_lay->addWidget(nav_assist_btn_);
    g2_header->AddMember(nav_assist_btn_);

    nav_favorites_btn_ = new SidebarNavButton(MakeVectorIcon("favorite", nav_blue, 20), 20, 38, 70,
                                              QStringLiteral("收藏设备"), sidebar);
    connect(nav_favorites_btn_, &QPushButton::clicked, this, [this]() { onSwitchPage(2); });
    sb_lay->addWidget(nav_favorites_btn_);
    g2_header->AddMember(nav_favorites_btn_);

    sb_lay->addStretch(1);

    // Bottom clean divider + ONLY 设置 (matching screenshot!)
    auto* sb_div = new QFrame(sidebar);
    sb_div->setFrameShape(QFrame::HLine);
    sb_div->setFixedHeight(1);
    sb_div->setStyleSheet("background-color:#E1E6E8; border:none;");
    sb_lay->addWidget(sb_div);
    sb_lay->addSpacing(4);

    nav_settings_btn_ = new SidebarNavButton(MakeVectorIcon("settings", nav_ink, 18), 18, 13, 40,
                                             QStringLiteral("设置"), sidebar);
    connect(nav_settings_btn_, &QPushButton::clicked, this, [this]() { onSwitchPage(3); });
    sb_lay->addWidget(nav_settings_btn_);

    body->addWidget(sidebar);

    // ---------- Right Stacked Content Pages ----------
    pages_ = new QStackedWidget(central);
    pages_->setObjectName("ContentStack");
    body->addWidget(pages_, 1);
    outer->addLayout(body, 1);

    // ========== Page 0: 1:1 Screenshot-Aligned Device Detail Hero Page ==========
    auto* hero_scroll = new QScrollArea(pages_);
    hero_scroll->setWidgetResizable(true);
    hero_scroll->setFrameShape(QFrame::NoFrame);
    hero_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    hero_scroll->viewport()->setAutoFillBackground(false);

    auto* hero_page = new QWidget(hero_scroll);
    hero_page->setProperty("page", true);
    auto* hp_lay = new QVBoxLayout(hero_page);
    hp_lay->setContentsMargins(40, 20, 40, 20);
    hp_lay->setSpacing(14);

    // Row 1: [● 在线] Device Name [⋮]
    auto* title_row = new QHBoxLayout();
    title_row->setSpacing(10);

    hero_status_pill_ = new QLabel(QStringLiteral("<span style='color:#0EFFAF;'>●</span>&nbsp;在线"), hero_page);
    hero_status_pill_->setTextFormat(Qt::RichText);
    hero_status_pill_->setStyleSheet("background-color:#191919; color:#FFFFFF; border-radius:11px; padding:3px 8px; font-size:12px;");
    title_row->addWidget(hero_status_pill_, 0, Qt::AlignVCenter);

    hero_device_name_ = new QLabel(QSysInfo::machineHostName(), hero_page);
    hero_device_name_->setStyleSheet("color:#161717; font-size:24px; font-weight:600; background:transparent;");
    title_row->addWidget(hero_device_name_);

    hero_more_btn_ = new QPushButton(hero_page);
    hero_more_btn_->setIcon(MakeVectorIcon("more", QColor(22, 23, 23), 18));
    hero_more_btn_->setIconSize(QSize(18, 18));
    hero_more_btn_->setProperty("class", "IconDotBtn");
    hero_more_btn_->setFixedSize(28, 28);
    connect(hero_more_btn_, &QPushButton::clicked, this, [this]() {
        QMenu menu(this);
        if (selected_device_id_ == kSelfDeviceKey) {
            menu.addAction(QStringLiteral("复制本机控制码"), [this]() {
                CopyWithFeedback(device_id_, hero_banner_btn_);
            });
            menu.addAction(QStringLiteral("复制控制码 + 密码"), [this]() {
                QString txt = QStringLiteral("设备ID: %1  密码: %2").arg(device_id_, password_);
                CopyWithFeedback(txt, hero_banner_btn_);
            });
            menu.addAction(QStringLiteral("查看实时链路日志"), [this]() { onSwitchPage(4); });
        } else {
            bool is_fav = false;
            for (const auto& d : saved_devices_) {
                if (d.device_id == selected_device_id_) { is_fav = d.favorite; break; }
            }
            menu.addAction(is_fav ? QStringLiteral("取消收藏") : QStringLiteral("加入收藏设备"), [this]() {
                ToggleFavoriteDevice(selected_device_id_);
                RefreshSelectedDeviceHero();
            });
            menu.addAction(QStringLiteral("重命名设备备注"), [this]() {
                RenameDevice(selected_device_id_);
                RefreshSelectedDeviceHero();
            });
            menu.addAction(QStringLiteral("复制设备 ID"), [this]() {
                CopyWithFeedback(selected_device_id_, hero_banner_btn_);
            });
            menu.addSeparator();
            menu.addAction(QStringLiteral("从列表删除"), [this]() {
                DeleteDevice(selected_device_id_);
            });
        }
        menu.exec(hero_more_btn_->mapToGlobal(QPoint(0, hero_more_btn_->height() + 4)));
    });
    title_row->addWidget(hero_more_btn_);
    title_row->addStretch(1);
    hp_lay->addLayout(title_row);

    // Row 2: Light-blue status banner, shown only while a session is active (Matches "被控中  本机正在控制此电脑  [断开所有远控] ⌄")
    hero_banner_ = new QFrame(hero_page);
    hero_banner_->setObjectName("InfoBanner");
    hero_banner_->setFixedHeight(44);
    hero_banner_->hide();
    auto* bn_lay = new QHBoxLayout(hero_banner_);
    bn_lay->setContentsMargins(16, 0, 14, 0);
    bn_lay->setSpacing(10);

    auto* bn_ico = new QLabel(hero_banner_);
    bn_ico->setPixmap(MakeVectorIcon("monitor_outline", QColor(29, 99, 219), 18).pixmap(18, 18));
    bn_ico->setStyleSheet("background:transparent;");
    bn_lay->addWidget(bn_ico);

    hero_banner_tag_ = new QLabel(QStringLiteral("已在线"), hero_banner_);
    hero_banner_tag_->setStyleSheet("color:#1D63DB; font-size:14px; font-weight:700; background:transparent;");
    bn_lay->addWidget(hero_banner_tag_);

    hero_banner_lbl_ = new QLabel(QStringLiteral("本机控制码已就绪，可复制给主控端建立超低延迟 P2P 连接"), hero_banner_);
    hero_banner_lbl_->setStyleSheet("color:#2C6EE0; font-size:13px; background:transparent;");
    bn_lay->addWidget(hero_banner_lbl_, 1);

    hero_banner_btn_ = new QPushButton(QStringLiteral("复制控制码"), hero_banner_);
    hero_banner_btn_->setProperty("class", "BannerBtn");
    connect(hero_banner_btn_, &QPushButton::clicked, this, [this]() {
        bool has_active = (selected_device_id_ == kSelfDeviceKey && HostActive()) ||
                          (video_window_ && video_window_->TargetId() == selected_device_id_);
        if (has_active) {
            if (HostActive()) onKickHostSession();
            if (video_window_) video_window_->close();
            RefreshSelectedDeviceHero();
        } else {
            QString id = (selected_device_id_ == kSelfDeviceKey) ? device_id_ : selected_device_id_;
            CopyWithFeedback(id, hero_banner_btn_, QStringLiteral("✓ 已复制"));
        }
    });
    bn_lay->addWidget(hero_banner_btn_);

    hp_lay->addWidget(hero_banner_);

    // Row 3: Rounded Hero Preview Card + Elevated 5-Action White Bar (Zero Jitter!)
    auto* hero_card = new QFrame(hero_page);
    hero_card->setObjectName("HeroCard");
    auto* hc_lay = new QVBoxLayout(hero_card);
    hc_lay->setContentsMargins(0, 0, 0, 0);
    hc_lay->setSpacing(0);

    auto trigger_primary_action = [this]() {
        if (selected_device_id_ == kSelfDeviceKey) {
            if (HostActive()) {
                onKickHostSession();
            } else {
                onSwitchPage(1);
            }
            return;
        }
        if (video_window_ && video_window_->TargetId() == selected_device_id_) {
            video_window_->showNormal();
            video_window_->raise();
            video_window_->activateWindow();
            return;
        }
        for (const auto& d : saved_devices_) {
            if (d.device_id == selected_device_id_) {
                onQuickConnectDevice(d.device_id, d.password, d.alias, false);
                return;
            }
        }
    };

    auto* backdrop = new HeroBackdropWidget(hero_card);
    hero_backdrop_ = backdrop;
    backdrop->SetOnBackdropClick(trigger_primary_action);
    auto* bd_lay = new QVBoxLayout(backdrop);
    bd_lay->setContentsMargins(16, 16, 16, 30);
    bd_lay->setSpacing(4);
    bd_lay->addStretch(1);

    hero_center_status_lbl_ = new QLabel(QStringLiteral("本机已准备就绪，等待连接"), backdrop);
    hero_center_status_lbl_->setAlignment(Qt::AlignCenter);
    hero_center_status_lbl_->setStyleSheet("color:#F8FAFC; font-size:13px; background:transparent;");
    bd_lay->addWidget(hero_center_status_lbl_);

    hero_primary_btn_ = new QPushButton(QStringLiteral("进入桌面  →"), backdrop);
    hero_primary_btn_->setProperty("class", "HeroEnterBtn");
    connect(hero_primary_btn_, &QPushButton::clicked, this, trigger_primary_action);
    bd_lay->addWidget(hero_primary_btn_, 0, Qt::AlignCenter);
    hc_lay->addWidget(backdrop);

    // Bottom White Action Bar: 文件传输 | 观看模式 [只读] | 终端 | 端口映射 | ⊞
    auto* bar = new QWidget(hero_card);
    bar->setFixedHeight(50);
    bar->setStyleSheet("background:#FFFFFF; border:none; border-bottom-left-radius:3px; border-bottom-right-radius:3px;");
    auto* bar_lay = new QHBoxLayout(bar);
    bar_lay->setContentsMargins(8, 0, 8, 0);
    bar_lay->setSpacing(0);

    auto make_vdiv = [bar]() {
        auto* d = new QFrame(bar);
        d->setFixedSize(1, 20);
        d->setStyleSheet("background-color:#D9DCDF; border:none;");
        return d;
    };

    // Action 1: 文件传输
    hero_file_btn_ = new HeroActionTileButton("file_transfer", QStringLiteral("文件传输"), {}, bar);
    connect(hero_file_btn_, &QPushButton::clicked, this, [this]() {
        onTriggerDeviceTool(PendingToolAction::FileTransfer);
    });
    bar_lay->addWidget(hero_file_btn_, 1);
    bar_lay->addWidget(make_vdiv(), 0, Qt::AlignVCenter);

    // Action 2: 观看模式 [只读]
    hero_viewonly_btn_ = new HeroActionTileButton("play_screen", QStringLiteral("观看模式"), QStringLiteral("只读"), bar);
    connect(hero_viewonly_btn_, &QPushButton::clicked, this, [this]() {
        for (const auto& d : saved_devices_) {
            if (d.device_id == selected_device_id_) {
                onQuickConnectDevice(d.device_id, d.password, d.alias, true);
                return;
            }
        }
        onSwitchPage(1);
    });
    bar_lay->addWidget(hero_viewonly_btn_, 1);
    bar_lay->addWidget(make_vdiv(), 0, Qt::AlignVCenter);

    // Action 3: 终端
    hero_term_btn_ = new HeroActionTileButton("terminal", QStringLiteral("终端"), {}, bar);
    connect(hero_term_btn_, &QPushButton::clicked, this, [this]() {
        onTriggerDeviceTool(PendingToolAction::Terminal);
    });
    bar_lay->addWidget(hero_term_btn_, 1);
    bar_lay->addWidget(make_vdiv(), 0, Qt::AlignVCenter);

    // Action 4: 端口映射
    hero_tunnel_btn_ = new HeroActionTileButton("port_map", QStringLiteral("端口映射"), {}, bar);
    connect(hero_tunnel_btn_, &QPushButton::clicked, this, [this]() {
        onTriggerDeviceTool(PendingToolAction::PortMapping);
    });
    bar_lay->addWidget(hero_tunnel_btn_, 1);
    bar_lay->addWidget(make_vdiv(), 0, Qt::AlignVCenter);

    // Action 5: ⊞ More Tools Popup Menu (隐私屏 / 复制控制码 / 网络设置 / 实时日志)
    hero_grid_btn_ = new HeroActionTileButton("grid", QString(), {}, bar);
    hero_grid_btn_->setFixedWidth(56);
    hero_grid_btn_->setToolTip(QStringLiteral("更多快捷操作"));
    connect(hero_grid_btn_, &QPushButton::clicked, this, [this]() {
        QMenu menu(this);
        bool priv_on = HostActive() ? remote_host_.IsPrivacyScreenEnabled()
                                                : (default_privacy_chk_ && default_privacy_chk_->isChecked());
        menu.addAction(priv_on ? QStringLiteral("关闭隐私屏") : QStringLiteral("开启隐私屏"), [this]() {
            if (HostActive()) {
                remote_host_.SetPrivacyScreen(!remote_host_.IsPrivacyScreenEnabled());
                RefreshSelectedDeviceHero();
            } else if (default_privacy_chk_) {
                default_privacy_chk_->setChecked(!default_privacy_chk_->isChecked());
                SaveSettings();
            }
        });
        menu.addAction(QStringLiteral("复制控制码"), [this]() {
            QString id = (selected_device_id_ == kSelfDeviceKey) ? device_id_ : selected_device_id_;
            CopyWithFeedback(id, hero_banner_btn_, QStringLiteral("✓ 已复制"));
        });
        menu.addSeparator();
        menu.addAction(QStringLiteral("网络与系统设置"), [this]() { onSwitchPage(3); });
        menu.addAction(QStringLiteral("查看实时链路日志"), [this]() { onSwitchPage(4); });
        menu.exec(hero_grid_btn_->mapToGlobal(QPoint(0, hero_grid_btn_->height() + 2)));
    });
    bar_lay->addWidget(hero_grid_btn_);

    hc_lay->addWidget(bar);
    hp_lay->addWidget(hero_card);

    // Row 3.5: 快速启动 (Quick Launch Dashed Panel matching screenshot!)
    quick_launch_section_ = new QWidget(hero_page);
    quick_launch_section_->setStyleSheet("background:transparent;");
    auto* ql_outer = new QVBoxLayout(quick_launch_section_);
    ql_outer->setContentsMargins(0, 2, 0, 0);
    ql_outer->setSpacing(10);

    auto* ql_title = new QLabel(QStringLiteral("快速启动"), quick_launch_section_);
    ql_title->setStyleSheet("color:#161717; font-size:14px; background:transparent;");
    ql_outer->addWidget(ql_title);

    auto* ql_box = new QFrame(quick_launch_section_);
    ql_box->setMinimumHeight(108);
    quick_launch_section_->setMaximumHeight(200);
    ql_box->setStyleSheet(
        "QFrame { background-color:transparent; border:1.5px dashed #E0E5E8; border-radius:6px; }");
    quick_launch_row_ = new QHBoxLayout(ql_box);
    quick_launch_row_->setContentsMargins(20, 12, 20, 12);
    quick_launch_row_->setSpacing(14);
    ql_outer->addWidget(ql_box, 1);
    hp_lay->addWidget(quick_launch_section_, 1);

    // Row 4: Clean Copyable Local Control Code & Password Bar (Visible when Local Machine selected)
    self_cred_panel_ = new QFrame(hero_page);
    self_cred_panel_->setProperty("class", "SubCard");
    auto* scp = new QVBoxLayout(self_cred_panel_);
    scp->setContentsMargins(16, 12, 16, 12);
    scp->setSpacing(10);

    auto* cred_row = new QHBoxLayout();
    cred_row->setSpacing(8);

    auto* id_cap = new QLabel(QStringLiteral("控制码"), self_cred_panel_);
    id_cap->setProperty("class", "Muted");
    cred_row->addWidget(id_cap);

    device_id_lbl_ = new QLabel(QStringLiteral("000 000 000"), self_cred_panel_);
    device_id_lbl_->setObjectName("DeviceIdLabel");
    // CRITICAL FIX: Allow mouse selection & Ctrl+C copy!
    device_id_lbl_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    device_id_lbl_->setCursor(Qt::IBeamCursor);
    cred_row->addWidget(device_id_lbl_);

    auto make_icon_btn = [this](const char* icon, const QString& tip) {
        auto* b = new QPushButton(self_cred_panel_);
        b->setProperty("class", "TopIconBtn");
        b->setFixedSize(28, 28);
        b->setIcon(MakeVectorIcon(icon, QColor(78, 84, 90), 16));
        b->setIconSize(QSize(16, 16));
        b->setToolTip(tip);
        return b;
    };
    auto* copy_id_btn = make_icon_btn("copy", QStringLiteral("复制控制码"));
    connect(copy_id_btn, &QPushButton::clicked, this, [this, copy_id_btn]() {
        CopyWithFeedback(device_id_, copy_id_btn, QStringLiteral("✓ 已复制"));
    });
    cred_row->addWidget(copy_id_btn);

    cred_row->addSpacing(12);

    auto* pwd_cap = new QLabel(QStringLiteral("密码"), self_cred_panel_);
    pwd_cap->setProperty("class", "Muted");
    cred_row->addWidget(pwd_cap);

    password_edit_ = new QLineEdit(self_cred_panel_);
    password_edit_->setFixedWidth(168);
    password_edit_->setToolTip(QStringLiteral("8-16 位，同时包含字母和数字；字母区分大小写"));
    cred_row->addWidget(password_edit_);

    auto* copy_pwd_btn = make_icon_btn("copy", QStringLiteral("复制密码"));
    connect(copy_pwd_btn, &QPushButton::clicked, this, [this, copy_pwd_btn]() {
        CopyWithFeedback(password_, copy_pwd_btn, QStringLiteral("✓ 已复制"));
    });
    cred_row->addWidget(copy_pwd_btn);

    auto* rand_pwd_btn = make_icon_btn("refresh", QStringLiteral("换一个随机密码"));
    connect(rand_pwd_btn, &QPushButton::clicked, this, [this]() { SetPassword(GeneratePassword()); });
    cred_row->addWidget(rand_pwd_btn);

    // Not changed without asking: every computer that has saved the old one would be locked out
    weak_password_btn_ = new QPushButton(QStringLiteral("密码较弱，点此更换"), self_cred_panel_);
    weak_password_btn_->setFlat(true);
    weak_password_btn_->setCursor(Qt::PointingHandCursor);
    weak_password_btn_->setStyleSheet("color:#D97706; font-size:12px; border:none; background:transparent; padding:0 4px;");
    weak_password_btn_->setToolTip(QStringLiteral("换成 8 位字母数字组合。更换后，保存过旧密码的设备需要重新输入一次"));
    weak_password_btn_->setVisible(false);
    connect(weak_password_btn_, &QPushButton::clicked, this, [this]() { SetPassword(GeneratePassword()); });
    cred_row->addWidget(weak_password_btn_);

    auto* copy_both_btn = new QPushButton(QStringLiteral("复制ID+密码"), self_cred_panel_);
    copy_both_btn->setProperty("class", "PrimaryBtn");
    copy_both_btn->setStyleSheet("padding:5px 12px; font-size:12px;");
    connect(copy_both_btn, &QPushButton::clicked, this, [this, copy_both_btn]() {
        QString combined = QStringLiteral("设备ID: %1  密码: %2").arg(device_id_, password_);
        CopyWithFeedback(combined, copy_both_btn, QStringLiteral("✓ 已复制"));
    });
    cred_row->addStretch(1);
    cred_row->addWidget(copy_both_btn);
    scp->addLayout(cred_row);

    connect(password_edit_, &QLineEdit::editingFinished, this, [this]() {
        const QString typed = password_edit_->text().trimmed();
        if (typed != password_ && IsGoodPassword(typed)) {
            SetPassword(typed);
            return;
        }
        password_edit_->setText(password_);
        if (typed != password_) {
            QToolTip::showText(password_edit_->mapToGlobal(QPoint(0, password_edit_->height())),
                               QStringLiteral("密码没有修改：需要 8-16 位，同时包含字母和数字"), password_edit_, {}, 5000);
        }
    });

    auto* tog_row = new QHBoxLayout();
    tog_row->setSpacing(18);
    allow_control_chk_ = new QCheckBox(QStringLiteral("允许被远控"), self_cred_panel_);
    allow_control_chk_->setChecked(true);
    connect(allow_control_chk_, &QCheckBox::toggled, this, [this](bool) { UpdatePowerAssertion(); });
    allow_input_chk_ = new QCheckBox(QStringLiteral("允许键鼠操作"), self_cred_panel_);
    allow_input_chk_->setChecked(true);
    connect(allow_input_chk_, &QCheckBox::toggled, this, [this](bool on) { remote_host_.SetAllowInput(on); });
    auto_clip_chk_ = new QCheckBox(QStringLiteral("自动双向剪贴板"), self_cred_panel_);
    auto_clip_chk_->setChecked(true);
    default_privacy_chk_ = new QCheckBox(QStringLiteral("被控默认隐私屏"), self_cred_panel_);
    default_privacy_chk_->setChecked(false);

    tog_row->addWidget(allow_control_chk_);
    tog_row->addWidget(allow_input_chk_);
    tog_row->addWidget(auto_clip_chk_);
    tog_row->addWidget(default_privacy_chk_);
    tog_row->addStretch(1);
    scp->addLayout(tog_row);

    hp_lay->addWidget(self_cred_panel_);
    hp_lay->addStretch(0);
    hero_scroll->setWidget(hero_page);
    pages_->addWidget(hero_scroll);

    // ========== Page 1: Remote Assist & Connection History ==========
    auto* assist_page = new QWidget(pages_);
    assist_page->setProperty("page", true);
    auto* assist_lay = new QVBoxLayout(assist_page);
    assist_lay->setContentsMargins(40, 24, 40, 24);
    assist_lay->setSpacing(14);

    // Compact self control code bar on Assist page too
    auto* my_bar = new QFrame(assist_page);
    my_bar->setProperty("class", "SubCard");
    auto* mb_lay = new QHBoxLayout(my_bar);
    mb_lay->setContentsMargins(16, 10, 16, 10);
    mb_lay->setSpacing(10);
    auto* mb_cap = new QLabel(QStringLiteral("本机控制码:"), my_bar);
    mb_cap->setProperty("class", "Muted");
    mb_lay->addWidget(mb_cap);
    assist_my_id_lbl_ = new QLabel(QStringLiteral("000 000 000"), my_bar);
    assist_my_id_lbl_->setObjectName("DeviceIdLabel");
    assist_my_id_lbl_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    assist_my_id_lbl_->setCursor(Qt::IBeamCursor);
    mb_lay->addWidget(assist_my_id_lbl_);
    auto* mb_copy = new QPushButton(QStringLiteral("复制控制码"), my_bar);
    mb_copy->setProperty("class", "SecondaryBtn");
    connect(mb_copy, &QPushButton::clicked, this, [this, mb_copy]() {
        CopyWithFeedback(device_id_, mb_copy, QStringLiteral("✓ 已复制"));
    });
    mb_lay->addWidget(mb_copy);
    mb_lay->addStretch(1);
    assist_lay->addWidget(my_bar);

    auto* conn_card = new QFrame(assist_page);
    conn_card->setProperty("class", "Card");
    auto* cc_lay = new QVBoxLayout(conn_card);
    cc_lay->setContentsMargins(20, 18, 20, 18);
    cc_lay->setSpacing(12);

    auto* cc_title = new QLabel(QStringLiteral("发起远程协助"), conn_card);
    cc_title->setProperty("class", "CardTitle");
    cc_lay->addWidget(cc_title);

    auto* inp_row = new QHBoxLayout();
    inp_row->setSpacing(10);
    target_id_edit_ = new QLineEdit(conn_card);
    target_id_edit_->setPlaceholderText(QStringLiteral("输入或粘贴对方 9 位控制码（自动去除空格）"));
    inp_row->addWidget(target_id_edit_, 2);

    target_pwd_edit_ = new QLineEdit(conn_card);
    target_pwd_edit_->setPlaceholderText(QStringLiteral("输入对方连接密码"));
    target_pwd_edit_->setEchoMode(QLineEdit::Password);
    inp_row->addWidget(target_pwd_edit_, 1);

    auto* conn_btn = new QPushButton(QStringLiteral("立即连接"), conn_card);
    conn_btn->setProperty("class", "PrimaryBtn");
    connect(conn_btn, &QPushButton::clicked, this, &MainWindow::onConnectClicked);
    inp_row->addWidget(conn_btn);
    cc_lay->addLayout(inp_row);

    auto* opt_row = new QHBoxLayout();
    opt_row->setSpacing(12);
    init_quality_combo_ = new QComboBox(conn_card);
    init_quality_combo_->addItem(QStringLiteral("流畅 4Mbps"), 4000);
    init_quality_combo_->addItem(QStringLiteral("高清 8Mbps"), 8000);
    init_quality_combo_->addItem(QStringLiteral("超清 16Mbps"), 16000);
    init_quality_combo_->addItem(QStringLiteral("蓝光 30Mbps"), 30000);
    init_quality_combo_->setCurrentIndex(3); // 默认蓝光 30Mbps
    connect(init_quality_combo_, &QComboBox::currentIndexChanged, this, [this](int) { SaveSettings(); });
    opt_row->addWidget(init_quality_combo_);

    init_fps_combo_ = new QComboBox(conn_card);
    init_fps_combo_->addItem(QStringLiteral("30 FPS"), 30);
    init_fps_combo_->addItem(QStringLiteral("60 FPS"), 60);
    init_fps_combo_->addItem(QStringLiteral("90 FPS"), 90);
    init_fps_combo_->setCurrentIndex(1);
    connect(init_fps_combo_, &QComboBox::currentIndexChanged, this, [this](int) { SaveSettings(); });
    opt_row->addWidget(init_fps_combo_);

    fav_after_connect_chk_ = new QCheckBox(QStringLiteral("连接时加入收藏设备"), conn_card);
    opt_row->addWidget(fav_after_connect_chk_);
    opt_row->addStretch(1);
    cc_lay->addLayout(opt_row);
    assist_lay->addWidget(conn_card);

    auto* hist_card = new QFrame(assist_page);
    hist_card->setProperty("class", "Card");
    auto* hist_lay = new QVBoxLayout(hist_card);
    hist_lay->setContentsMargins(20, 16, 20, 16);
    hist_lay->setSpacing(10);

    auto* hist_hdr = new QHBoxLayout();
    auto* hist_title = new QLabel(QStringLiteral("最近连接历史"), hist_card);
    hist_title->setProperty("class", "CardTitle");
    hist_hdr->addWidget(hist_title);
    hist_hdr->addStretch(1);
    auto* hist_hint = new QLabel(QStringLiteral("点击 ★ 加入收藏"), hist_card);
    hist_hint->setProperty("class", "Muted");
    hist_hdr->addWidget(hist_hint);
    hist_lay->addLayout(hist_hdr);

    auto* hist_scroll = new QScrollArea(hist_card);
    hist_scroll->setWidgetResizable(true);
    hist_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* hist_holder = new QWidget(hist_scroll);
    hist_holder->setProperty("page", true); // transparent via theme; an unscoped sheet here would cascade into the buttons
    history_cards_layout_ = new QVBoxLayout(hist_holder);
    history_cards_layout_->setContentsMargins(0, 0, 4, 0);
    history_cards_layout_->setSpacing(8);
    hist_scroll->setWidget(hist_holder);
    hist_lay->addWidget(hist_scroll, 1);

    assist_lay->addWidget(hist_card, 1);
    pages_->addWidget(assist_page);

    // ========== Page 2: Favorite Devices ==========
    auto* fav_page = new QWidget(pages_);
    fav_page->setProperty("page", true);
    auto* fav_lay = new QVBoxLayout(fav_page);
    fav_lay->setContentsMargins(40, 24, 40, 24);
    fav_lay->setSpacing(14);

    auto* fav_card = new QFrame(fav_page);
    fav_card->setProperty("class", "Card");
    auto* fc_lay = new QVBoxLayout(fav_card);
    fc_lay->setContentsMargins(20, 18, 20, 18);
    fc_lay->setSpacing(12);

    auto* fav_title = new QLabel(QStringLiteral("收藏设备"), fav_card);
    fav_title->setProperty("class", "CardTitle");
    fc_lay->addWidget(fav_title);

    auto* fav_scroll = new QScrollArea(fav_card);
    fav_scroll->setWidgetResizable(true);
    fav_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* fav_holder = new QWidget(fav_scroll);
    fav_holder->setProperty("page", true); // transparent via theme; an unscoped sheet here would cascade into the buttons
    fav_cards_layout_ = new QVBoxLayout(fav_holder);
    fav_cards_layout_->setContentsMargins(0, 0, 4, 0);
    fav_cards_layout_->setSpacing(8);
    fav_scroll->setWidget(fav_holder);
    fc_lay->addWidget(fav_scroll, 1);

    fav_lay->addWidget(fav_card, 1);
    pages_->addWidget(fav_page);

    // ========== Page 3: Settings ==========
    pages_->addWidget(BuildSettingsPage());

    // ========== Page 4: Logs ==========
    auto* log_page = new QWidget(pages_);
    log_page->setProperty("page", true);
    auto* log_lay = new QVBoxLayout(log_page);
    log_lay->setContentsMargins(40, 24, 40, 24);
    log_lay->setSpacing(10);

    auto* log_hdr = new QHBoxLayout();
    auto* log_title = new QLabel(QStringLiteral("实时链路与打洞日志"), log_page);
    log_title->setProperty("class", "CardTitle");
    log_hdr->addWidget(log_title);
    log_hdr->addStretch(1);
    auto* clear_btn = new QPushButton(QStringLiteral("清空"), log_page);
    clear_btn->setProperty("class", "SecondaryBtn");
    log_hdr->addWidget(clear_btn);
    log_lay->addLayout(log_hdr);

    log_edit_ = new QPlainTextEdit(log_page);
    log_edit_->setReadOnly(true);
    connect(clear_btn, &QPushButton::clicked, log_edit_, &QPlainTextEdit::clear);
    log_lay->addWidget(log_edit_, 1);
    pages_->addWidget(log_page);

    setCentralWidget(central);
}

void MainWindow::onSwitchPage(int index) {
    bool changed = (pages_->currentIndex() != index);
    pages_->setCurrentIndex(index);
    if (changed && isVisible()) {
        AnimatePageFadeIn(pages_->currentWidget());
    }
    auto set_active = [](QPushButton* b, bool on) {
        if (!b) return;
        b->setProperty("active", on);
        b->style()->unpolish(b);
        b->style()->polish(b);
        b->update();
    };
    set_active(nav_all_devices_btn_, false);
    set_active(nav_assist_btn_, index == 1);
    set_active(nav_favorites_btn_, index == 2);
    set_active(nav_settings_btn_, index == 3);

    if (sidebar_devices_layout_) {
        for (int i = 0; i < sidebar_devices_layout_->count(); ++i) {
            if (auto* b = dynamic_cast<SidebarDeviceButton*>(sidebar_devices_layout_->itemAt(i)->widget())) {
                bool on = (index == 0 && b->property("dev_id").toString() == selected_device_id_);
                b->SetSelected(on);
            }
        }
    }
}

void MainWindow::onSelectSidebarDevice(const QString& dev_id) {
    selected_device_id_ = dev_id;
    RefreshSelectedDeviceHero();
    onSwitchPage(0);
}

void MainWindow::RefreshSelectedDeviceHero() {
    bool is_self = (selected_device_id_ == kSelfDeviceKey);
    self_cred_panel_->setVisible(is_self);
    const bool session_active = is_self
        ? HostActive()
        : (video_window_ && video_window_->TargetId() == selected_device_id_);
    hero_banner_->setVisible(session_active);
    hero_center_status_lbl_->setVisible(session_active);
    hero_device_name_->setToolTip(QString());

    // Load cached desktop cover image for the selected device into HeroBackdropWidget
    if (auto* hb = dynamic_cast<HeroBackdropWidget*>(hero_backdrop_)) {
        QPixmap pm;
        QString cov_path = CoverImagePath(is_self ? QStringLiteral("self") : selected_device_id_);
        if (QFile::exists(cov_path)) {
            pm.load(cov_path);
        }
        hb->SetCoverPixmap(pm);
    }

    if (is_self) {
        QString host_name = QSysInfo::machineHostName();
        hero_device_name_->setText(host_name);
        hero_status_pill_->setText(signal_client_.IsConnected()
            ? QStringLiteral("<span style='color:#0EFFAF;'>●</span>&nbsp;在线")
            : QStringLiteral("<span style='color:#9CA3AF;'>●</span>&nbsp;离线"));

        if (HostActive()) {
            auto st = remote_host_.GetStats();
            hero_banner_tag_->setText(QStringLiteral("被控中"));
            hero_banner_lbl_->setText(QStringLiteral("设备 %1 正在控制此电脑 (%2×%3 · %4 FPS)")
                .arg(active_host_peer_id_).arg(st.width).arg(st.height).arg(st.encode_fps, 0, 'f', 0));
            hero_banner_btn_->setText(QStringLiteral("断开所有远控"));
            hero_center_status_lbl_->setText(QStringLiteral("已建立远程连接（隐私屏: %1）")
                .arg(st.privacy_enabled ? QStringLiteral("已开启") : QStringLiteral("未开启")));
            hero_primary_btn_->setText(QStringLiteral("断开被控"));
        } else {
            hero_banner_tag_->setText(QStringLiteral("已就绪"));
            hero_banner_lbl_->setText(QStringLiteral("本机控制码 %1 · 允许远程控制已开启").arg(FormatDeviceId(device_id_)));
            hero_banner_btn_->setText(QStringLiteral("复制控制码"));
            hero_primary_btn_->setText(QStringLiteral("控制其他设备  →"));
        }
        RebuildQuickLaunchPanel();
        return;
    }

    SavedDevice cur{};
    for (const auto& d : saved_devices_) {
        if (d.device_id == selected_device_id_) { cur = d; break; }
    }
    QString title = cur.alias.isEmpty() ? QStringLiteral("设备 %1").arg(cur.device_id) : cur.alias;
    hero_device_name_->setText(title);
    const char* dot = "#9CA3AF";
    QString state = QStringLiteral("状态未知");
    switch (StateOf(cur.device_id)) {
    case DeviceState::Online:   dot = "#0EFFAF"; state = QStringLiteral("在线"); break;
    case DeviceState::Updating: dot = "#F5A524"; state = QStringLiteral("正在更新"); break;
    case DeviceState::Offline:  state = QStringLiteral("离线"); break;
    case DeviceState::Unknown:  break;
    }
    hero_status_pill_->setText(QStringLiteral("<span style='color:%1;'>●</span>&nbsp;%2").arg(QLatin1String(dot), state));

    bool viewing_this = (video_window_ && video_window_->TargetId() == cur.device_id);
    if (viewing_this) {
        const bool waiting = video_window_->IsWaitingForUpdate();
        hero_banner_tag_->setText(waiting ? QStringLiteral("等待重连") : QStringLiteral("被控中"));
        hero_banner_lbl_->setText(waiting ? QStringLiteral("对方上线后会自动重新连接") : QStringLiteral("本机正在控制此电脑"));
        hero_banner_btn_->setText(QStringLiteral("断开所有远控"));
        hero_center_status_lbl_->setText(waiting ? QStringLiteral("远程连接已中断") : QStringLiteral("已建立远程连接"));
        hero_primary_btn_->setText(QStringLiteral("显示远控窗口"));
    } else {
        hero_banner_tag_->setText(QStringLiteral("待连接"));
        hero_banner_lbl_->setText(QStringLiteral("设备 ID: %1  ·  最近连接: %2")
            .arg(FormatDeviceId(cur.device_id), cur.last_connected.isEmpty() ? QStringLiteral("从未") : cur.last_connected));
        hero_banner_btn_->setText(QStringLiteral("复制控制码"));
        hero_device_name_->setToolTip(hero_banner_lbl_->text());
        hero_primary_btn_->setText(QStringLiteral("进入桌面  →"));
    }
    RebuildQuickLaunchPanel();
}

QList<QuickLaunchItem> MainWindow::LoadQuickLaunchItems(const QString& dev_id) const {
    QList<QuickLaunchItem> out;
    QSettings s("OpenRemote", QString("Client_%1").arg(profile_name_));
    QByteArray raw = s.value(QStringLiteral("quick_launch_%1").arg(dev_id)).toByteArray();
    QJsonDocument doc = QJsonDocument::fromJson(raw);
    if (doc.isArray()) {
        for (const auto& v : doc.array()) {
            QJsonObject o = v.toObject();
            QuickLaunchItem it;
            it.name = o.value("name").toString();
            it.target = o.value("target").toString();
            it.args = o.value("args").toString();
            if (!it.name.isEmpty() && !it.target.isEmpty()) out.push_back(it);
        }
    }
    return out;
}

void MainWindow::SaveQuickLaunchItems(const QString& dev_id, const QList<QuickLaunchItem>& items) const {
    QJsonArray arr;
    for (const auto& it : items) {
        QJsonObject o;
        o["name"] = it.name;
        o["target"] = it.target;
        o["args"] = it.args;
        arr.append(o);
    }
    QSettings s("OpenRemote", QString("Client_%1").arg(profile_name_));
    s.setValue(QStringLiteral("quick_launch_%1").arg(dev_id), QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

void MainWindow::RebuildQuickLaunchPanel() {
    if (!quick_launch_row_) return;
    while (QLayoutItem* item = quick_launch_row_->takeAt(0)) {
        if (QWidget* w = item->widget()) w->deleteLater();
        delete item;
    }

    QString key = selected_device_id_.isEmpty() ? QString::fromLatin1(kSelfDeviceKey) : selected_device_id_;
    auto items = LoadQuickLaunchItems(key);

    if (items.isEmpty()) {
        quick_launch_row_->addStretch(1);
    }

    for (int i = 0; i < items.size(); ++i) {
        const auto& it = items[i];
        auto* btn = new QuickLaunchTileButton(it.name, false, quick_launch_row_->parentWidget());
        btn->setToolTip(it.args.isEmpty()
            ? QStringLiteral("启动 %1 (%2)\n右键可移除").arg(it.name, it.target)
            : QStringLiteral("启动 %1 (%2 %3)\n右键可移除").arg(it.name, it.target, it.args));
        connect(btn, &QPushButton::clicked, this, [this, target = it.target, args = it.args]() {
            if (selected_device_id_ == kSelfDeviceKey) {
#ifdef _WIN32
                std::wstring wt = target.toStdWString();
                std::wstring wa = args.toStdWString();
                ShellExecuteW(nullptr, L"open", wt.c_str(), wa.empty() ? nullptr : wa.c_str(), nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
                QStringList pargs;
                if (target.startsWith('/') || target.contains("://")) pargs << target;
                else pargs << QStringLiteral("-a") << target;
                QProcess::startDetached(QStringLiteral("/usr/bin/open"), pargs);
#endif
                return;
            }
            onTriggerDeviceTool(PendingToolAction::LaunchApp, target, args);
        });
        btn->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(btn, &QWidget::customContextMenuRequested, this, [this, key, i, btn](const QPoint& pt) {
            QMenu m(this);
            m.addAction(QStringLiteral("删除此快捷启动"), [this, key, i]() {
                auto list = LoadQuickLaunchItems(key);
                if (i >= 0 && i < list.size()) {
                    list.removeAt(i);
                    SaveQuickLaunchItems(key, list);
                    RebuildQuickLaunchPanel();
                }
            });
            m.exec(btn->mapToGlobal(pt));
        });
        quick_launch_row_->addWidget(btn);
    }

    auto* add_btn = new QuickLaunchTileButton(QStringLiteral("添加"), true, quick_launch_row_->parentWidget());
    add_btn->setToolTip(QStringLiteral("添加常用远程应用到快速启动"));
    connect(add_btn, &QPushButton::clicked, this, &MainWindow::onAddQuickLaunchItem);
    quick_launch_row_->addWidget(add_btn);

    quick_launch_row_->addStretch(1);
}

void MainWindow::onAddQuickLaunchItem() {
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("添加快速启动应用"));
    dlg.setFixedWidth(440);
    dlg.setStyleSheet("QDialog { background:#FFFFFF; }");

    auto* lay = new QVBoxLayout(&dlg);
    lay->setContentsMargins(20, 18, 20, 18);
    lay->setSpacing(12);

    auto* preset_lbl = new QLabel(QStringLiteral("常用预设（点击自动填入）:"), &dlg);
    preset_lbl->setProperty("class", "SectionTitle");
    lay->addWidget(preset_lbl);

    auto* form = new QFormLayout();
    form->setSpacing(10);
    auto* name_edit = new QLineEdit(&dlg);
    name_edit->setPlaceholderText(QStringLiteral("如：VS Code、终端、Chrome"));
    auto* target_edit = new QLineEdit(&dlg);
    target_edit->setPlaceholderText(QStringLiteral("程序路径、命令或 macOS 应用名（如 code / Safari / notepad.exe）"));
    auto* args_edit = new QLineEdit(&dlg);
    args_edit->setPlaceholderText(QStringLiteral("可选启动参数"));

    auto* preset_row = new QHBoxLayout();
    preset_row->setSpacing(6);
    struct Preset { const char* label; const char* target; };
    bool likely_mac = hero_device_name_ && hero_device_name_->text().contains("Mac", Qt::CaseInsensitive);
    const Preset win_presets[] = {
        {"VS Code", "code"},
        {"终端", "powershell.exe"},
        {"Chrome", "chrome.exe"},
        {"记事本", "notepad.exe"},
    };
    const Preset mac_presets[] = {
        {"VS Code", "Visual Studio Code"},
        {"终端", "Terminal"},
        {"Safari", "Safari"},
        {"访达", "Finder"},
    };
    const Preset* chosen = likely_mac ? mac_presets : win_presets;
    for (int i = 0; i < 4; ++i) {
        auto* pb = new QPushButton(QString::fromUtf8(chosen[i].label), &dlg);
        pb->setProperty("class", "SecondaryBtn");
        connect(pb, &QPushButton::clicked, &dlg, [name_edit, target_edit, l = QString::fromUtf8(chosen[i].label), t = QString::fromUtf8(chosen[i].target)]() {
            name_edit->setText(l);
            target_edit->setText(t);
        });
        preset_row->addWidget(pb);
    }
    preset_row->addStretch(1);
    lay->addLayout(preset_row);

    form->addRow(QStringLiteral("显示名称:"), name_edit);
    form->addRow(QStringLiteral("目标程序:"), target_edit);
    form->addRow(QStringLiteral("启动参数:"), args_edit);
    lay->addLayout(form);

    auto* btns = new QHBoxLayout();
    btns->addStretch(1);
    auto* cancel = new QPushButton(QStringLiteral("取消"), &dlg);
    cancel->setProperty("class", "SecondaryBtn");
    connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
    btns->addWidget(cancel);

    auto* ok = new QPushButton(QStringLiteral("添加到快速启动"), &dlg);
    ok->setProperty("class", "PrimaryBtn");
    connect(ok, &QPushButton::clicked, &dlg, [&]() {
        if (name_edit->text().trimmed().isEmpty() || target_edit->text().trimmed().isEmpty()) {
            QMessageBox::warning(&dlg, QStringLiteral("提示"), QStringLiteral("请填写显示名称和目标程序。"));
            return;
        }
        dlg.accept();
    });
    btns->addWidget(ok);
    lay->addLayout(btns);

    if (dlg.exec() == QDialog::Accepted) {
        QString key = selected_device_id_.isEmpty() ? QString::fromLatin1(kSelfDeviceKey) : selected_device_id_;
        auto list = LoadQuickLaunchItems(key);
        QuickLaunchItem item;
        item.name = name_edit->text().trimmed();
        item.target = target_edit->text().trimmed();
        item.args = args_edit->text().trimmed();
        list.push_back(item);
        SaveQuickLaunchItems(key, list);
        RebuildQuickLaunchPanel();
    }
}

void MainWindow::onTriggerDeviceTool(PendingToolAction act,
                                     const QString& launch_target,
                                     const QString& launch_args) {
    if (selected_device_id_ == kSelfDeviceKey) {
        QMessageBox::information(this, QStringLiteral("提示"),
            QStringLiteral("请先在左侧「我的设备」选择一台远端设备，再使用文件传输、远程终端或端口映射功能。"));
        return;
    }
    if (video_window_ && video_window_->TargetId() == selected_device_id_) {
        video_window_->SetPendingAction(act, launch_target, launch_args);
        return;
    }
    for (const auto& d : saved_devices_) {
        if (d.device_id == selected_device_id_) {
            onQuickConnectDevice(d.device_id, d.password, d.alias, false, act, launch_target, launch_args);
            return;
        }
    }
    onSwitchPage(1);
}

void MainWindow::LoadSettings() {
    // Setting widget values below fires their change signals; saving at that point would
    // overwrite the stored device list before it has been read.
    loading_settings_ = true;
    QSettings s("OpenRemote", QString("Client_%1").arg(profile_name_));
    device_id_ = s.value("device_id").toString();
    if (device_id_.isEmpty()) {
        device_id_ = GenerateDeviceId();
        s.setValue("device_id", device_id_);
    }
    QString formatted = FormatDeviceId(device_id_);
    device_id_lbl_->setText(formatted);
    if (assist_my_id_lbl_) assist_my_id_lbl_->setText(formatted);

    password_ = s.value("password").toString();
    if (password_.isEmpty()) {
        password_ = GeneratePassword();
        s.setValue("password", password_);
    }
    password_edit_->setText(password_);
    weak_password_btn_->setVisible(!IsGoodPassword(password_));

    // Not in the settings page; whoever runs a server of their own changes these stored values
    server_host_ = s.value("server_host", "39.106.176.56").toString().trimmed();
    signal_port_ = static_cast<uint16_t>(s.value("signal_port", kDefaultSignalPort).toInt());
    stun1_port_ = static_cast<uint16_t>(s.value("stun1_port", kDefaultStunPort1).toInt());
    stun2_port_ = static_cast<uint16_t>(s.value("stun2_port", kDefaultStunPort2).toInt());
    fec_chk_->setChecked(s.value("fec_enabled", true).toBool());
    prevent_sleep_chk_->setChecked(s.value("prevent_sleep", true).toBool());
    close_action_combo_->setCurrentIndex(s.value("close_to_tray", true).toBool() ? 0 : 1);
    allow_control_chk_->setChecked(s.value("allow_control", true).toBool());
    allow_input_chk_->setChecked(s.value("allow_input", true).toBool());
    key_map_chk_->setChecked(s.value("key_map", key_map_chk_->isChecked()).toBool());
    auto_start_chk_->setChecked(s.value("auto_start", true).toBool());
    auto_update_chk_->setChecked(s.value("auto_update", true).toBool());
    auto_clip_chk_->setChecked(s.value("auto_clipboard", true).toBool());
    default_privacy_chk_->setChecked(s.value("default_privacy", false).toBool());
    lock_on_end_chk_->setChecked(s.value("lock_on_end", false).toBool());

    int saved_kbps = s.value("init_bitrate_kbps", 30000).toInt();
    int qi = init_quality_combo_->findData(saved_kbps);
    init_quality_combo_->setCurrentIndex(qi >= 0 ? qi : 3); // 默认蓝光 4K (30M)

    int saved_fps = s.value("init_fps", 60).toInt();
    int fi = init_fps_combo_->findData(saved_fps);
    init_fps_combo_->setCurrentIndex(fi >= 0 ? fi : 1);

    int saved_max_h = s.value("max_res_height", 0).toInt();
    int ri = max_res_combo_->findData(saved_max_h);
    max_res_combo_->setCurrentIndex(ri >= 0 ? ri : 0);

    saved_devices_.clear();
    QByteArray json_bytes = s.value("saved_devices_json").toByteArray();
    if (!json_bytes.isEmpty()) {
        QJsonDocument doc = QJsonDocument::fromJson(json_bytes);
        if (doc.isArray()) {
            for (const auto& v : doc.array()) {
                QJsonObject o = v.toObject();
                SavedDevice d;
                d.device_id = o.value("id").toString();
                d.alias = o.value("alias").toString();
                d.password = o.value("pwd").toString();
                d.favorite = o.value("fav").toBool();
                d.last_connected = o.value("last").toString();
                d.connect_count = o.value("cnt").toInt(1);
                if (!d.device_id.isEmpty()) saved_devices_.push_back(d);
            }
        }
    }
    loading_settings_ = false;
}

void MainWindow::SaveSettings() {
    if (loading_settings_) return;
    QSettings s("OpenRemote", QString("Client_%1").arg(profile_name_));
    s.setValue("device_id", device_id_);
    s.setValue("password", password_);
    s.setValue("fec_enabled", fec_chk_->isChecked());
    s.setValue("prevent_sleep", prevent_sleep_chk_->isChecked());
    s.setValue("close_to_tray", close_action_combo_->currentData().toBool());
    s.setValue("allow_control", allow_control_chk_->isChecked());
    s.setValue("allow_input", allow_input_chk_->isChecked());
    s.setValue("key_map", key_map_chk_->isChecked());
    s.setValue("auto_start", auto_start_chk_->isChecked());
    s.setValue("auto_update", auto_update_chk_->isChecked());
    s.setValue("auto_clipboard", auto_clip_chk_->isChecked());
    s.setValue("default_privacy", default_privacy_chk_->isChecked());
    s.setValue("lock_on_end", lock_on_end_chk_->isChecked());
    s.setValue("init_bitrate_kbps", init_quality_combo_->currentData().toInt());
    s.setValue("init_fps", init_fps_combo_->currentData().toInt());
    s.setValue("max_res_height", max_res_combo_->currentData().toInt());
    SaveDevicesStore();
}

void MainWindow::SaveDevicesStore() {
    QJsonArray arr;
    for (const auto& d : saved_devices_) {
        QJsonObject o;
        o["id"] = d.device_id;
        o["alias"] = d.alias;
        o["pwd"] = d.password;
        o["fav"] = d.favorite;
        o["last"] = d.last_connected;
        o["cnt"] = d.connect_count;
        arr.append(o);
    }
    QSettings s("OpenRemote", QString("Client_%1").arg(profile_name_));
    s.setValue("saved_devices_json", QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

QString MainWindow::LookupAlias(const QString& dev_id) const {
    for (const auto& d : saved_devices_) {
        if (d.device_id == dev_id) return d.alias;
    }
    return {};
}

void MainWindow::UpsertDeviceRecord(const QString& dev_id, const QString& pwd, const QString& alias, bool mark_favorite_if_new) {
    QString now_str = QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm");
    for (int i = 0; i < saved_devices_.size(); ++i) {
        if (saved_devices_[i].device_id == dev_id) {
            SavedDevice d = saved_devices_[i];
            if (!pwd.isEmpty()) d.password = pwd;
            if (!alias.isEmpty()) d.alias = alias;
            if (mark_favorite_if_new) d.favorite = true;
            d.last_connected = now_str;
            d.connect_count++;
            saved_devices_.removeAt(i);
            saved_devices_.prepend(d);
            SaveDevicesStore();
            RebuildDeviceViews();
            return;
        }
    }
    SavedDevice d;
    d.device_id = dev_id;
    d.alias = alias;
    d.password = pwd;
    d.favorite = mark_favorite_if_new;
    d.last_connected = now_str;
    d.connect_count = 1;
    saved_devices_.prepend(d);
    while (saved_devices_.size() > 30) saved_devices_.removeLast();
    SaveDevicesStore();
    RebuildDeviceViews();
}

void MainWindow::ToggleFavoriteDevice(const QString& dev_id) {
    for (auto& d : saved_devices_) {
        if (d.device_id == dev_id) {
            d.favorite = !d.favorite;
            break;
        }
    }
    SaveDevicesStore();
    RebuildDeviceViews();
}

void MainWindow::RenameDevice(const QString& dev_id) {
    QString cur = LookupAlias(dev_id);
    bool ok = false;
    QString name = QInputDialog::getText(this, QStringLiteral("设置设备备注"),
                                         QStringLiteral("为设备 %1 设置备注名:").arg(dev_id),
                                         QLineEdit::Normal, cur, &ok);
    if (!ok) return;
    for (auto& d : saved_devices_) {
        if (d.device_id == dev_id) {
            d.alias = name.trimmed();
            break;
        }
    }
    SaveDevicesStore();
    RebuildDeviceViews();
}

void MainWindow::DeleteDevice(const QString& dev_id) {
    for (int i = 0; i < saved_devices_.size(); ++i) {
        if (saved_devices_[i].device_id == dev_id) {
            saved_devices_.removeAt(i);
            break;
        }
    }
    if (selected_device_id_ == dev_id) selected_device_id_ = kSelfDeviceKey;
    SaveDevicesStore();
    RebuildDeviceViews();
    RefreshSelectedDeviceHero();
}

void MainWindow::RebuildDeviceViews() {
    auto clear_layout = [](QVBoxLayout* lay) {
        if (!lay) return;
        while (QLayoutItem* item = lay->takeAt(0)) {
            if (QWidget* w = item->widget()) w->deleteLater();
            delete item;
        }
    };
    clear_layout(sidebar_devices_layout_);
    clear_layout(fav_cards_layout_);
    clear_layout(history_cards_layout_);

    // 1. Rebuild Screenshot-Matched Sidebar "我的设备" list
    auto add_sidebar_item = [this](const QString& id, const QString& label, bool online, bool active_sess, bool is_mac) {
        auto* btn = new SidebarDeviceButton(id, label, online, active_sess, is_mac, sidebar_devices_layout_->parentWidget());
        btn->SetSelected(pages_->currentIndex() == 0 && selected_device_id_ == id);
        connect(btn, &QPushButton::clicked, this, [this, id]() { onSelectSidebarDevice(id); });
        sidebar_devices_layout_->addWidget(btn);
    };

#ifdef __APPLE__
    bool self_is_mac = true;
#else
    bool self_is_mac = false;
#endif
    add_sidebar_item(kSelfDeviceKey, QSysInfo::machineHostName(), signal_client_.IsConnected(), HostActive(), self_is_mac);
    for (const auto& d : saved_devices_) {
        QString label = d.alias.isEmpty() ? FormatDeviceId(d.device_id) : d.alias;
        bool is_mac = label.contains("Mac", Qt::CaseInsensitive);
        bool viewing = (video_window_ && video_window_->TargetId() == d.device_id);
        add_sidebar_item(d.device_id, label, StateOf(d.device_id) == DeviceState::Online, viewing, is_mac);
    }
    sidebar_devices_layout_->addStretch(1);
    // Exactly fit the rows (up to 7), then scroll
    sidebar_devices_scroll_->setFixedHeight(40 * std::min(7, static_cast<int>(saved_devices_.size()) + 1));

    // 2. Rebuild History & Favorites Cards
    auto make_card = [this](const SavedDevice& d, QWidget* parent) -> QFrame* {
        auto* card = new QFrame(parent);
        card->setProperty("class", "SubCard");
        auto* row = new QHBoxLayout(card);
        row->setContentsMargins(14, 10, 14, 10);
        row->setSpacing(10);

        auto* ico = new QLabel(card);
        ico->setPixmap(MakeVectorIcon("monitor_outline", QColor(43, 117, 243), 22).pixmap(22, 22));
        ico->setStyleSheet("background:transparent;");
        row->addWidget(ico);

        auto* info = new QVBoxLayout();
        info->setSpacing(2);
        QString title = d.alias.isEmpty()
            ? QStringLiteral("设备 %1").arg(FormatDeviceId(d.device_id))
            : QStringLiteral("%1   (%2)").arg(d.alias, FormatDeviceId(d.device_id));
        auto* t_lbl = new QLabel(title, card);
        t_lbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
        t_lbl->setToolTip(title);
        // A long alias must not widen the card past the viewport and push the buttons out of reach
        t_lbl->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        t_lbl->setStyleSheet("color:#181D26; font-size:14px; font-weight:700; background:transparent;");
        info->addWidget(t_lbl);

        auto* sub_lbl = new QLabel(QStringLiteral("最近连接: %1   ·   已连 %2 次").arg(d.last_connected).arg(d.connect_count), card);
        sub_lbl->setProperty("class", "Muted");
        info->addWidget(sub_lbl);
        row->addLayout(info, 1);

        auto* star_btn = new QPushButton(d.favorite ? QStringLiteral("★") : QStringLiteral("☆"), card);
        star_btn->setProperty("class", "StarBtn");
        star_btn->setProperty("starred", d.favorite);
        connect(star_btn, &QPushButton::clicked, this, [this, id = d.device_id]() { ToggleFavoriteDevice(id); });
        row->addWidget(star_btn);

        auto* more_btn = new QPushButton(card);
        more_btn->setProperty("class", "TopIconBtn");
        more_btn->setFixedSize(30, 30);
        more_btn->setIcon(MakeVectorIcon("more", QColor(78, 84, 90), 16));
        more_btn->setIconSize(QSize(16, 16));
        more_btn->setToolTip(QStringLiteral("更多操作"));
        connect(more_btn, &QPushButton::clicked, this, [this, dev_id = d.device_id, more_btn]() {
            // The cards can be rebuilt while the menu is open, destroying this button and its captures
            MainWindow* self = this;
            const QString id = dev_id;
            QPointer<QPushButton> btn(more_btn);
            QMenu menu(self);
            QAction* copy_act = menu.addAction(QStringLiteral("复制设备 ID"));
            QAction* rename_act = menu.addAction(QStringLiteral("重命名设备备注"));
            menu.addSeparator();
            QAction* del_act = menu.addAction(QStringLiteral("从列表删除"));
            QAction* chosen = menu.exec(more_btn->mapToGlobal(QPoint(0, more_btn->height() + 4)));
            if (chosen == copy_act) self->CopyWithFeedback(id, btn);
            else if (chosen == rename_act) self->RenameDevice(id);
            else if (chosen == del_act) self->DeleteDevice(id);
        });
        row->addWidget(more_btn);

        auto* go_btn = new QPushButton(QStringLiteral("进入桌面"), card);
        go_btn->setProperty("class", "PrimaryBtn");
        connect(go_btn, &QPushButton::clicked, this, [this, id = d.device_id, pwd = d.password, al = d.alias]() {
            onQuickConnectDevice(id, pwd, al, false);
        });
        row->addWidget(go_btn);

        return card;
    };

    int fav_count = 0;
    for (const auto& d : saved_devices_) {
        if (d.favorite) {
            fav_cards_layout_->addWidget(make_card(d, fav_cards_layout_->parentWidget()));
            fav_count++;
        }
        history_cards_layout_->addWidget(make_card(d, history_cards_layout_->parentWidget()));
    }

    if (fav_count == 0) {
        auto* empty = new QLabel(QStringLiteral("暂无收藏设备。在「开始协助」连接设备后点击 ★ 即可加入收藏。"));
        empty->setAlignment(Qt::AlignCenter);
        empty->setStyleSheet("padding:28px; color:#8C95A4; background:transparent;");
        fav_cards_layout_->addWidget(empty);
    }
    fav_cards_layout_->addStretch(1);

    if (saved_devices_.isEmpty()) {
        auto* empty = new QLabel(QStringLiteral("暂无连接历史，输入目标控制码发起首次 P2P 连接吧。"));
        empty->setAlignment(Qt::AlignCenter);
        empty->setStyleSheet("padding:28px; color:#8C95A4; background:transparent;");
        history_cards_layout_->addWidget(empty);
    }
    history_cards_layout_->addStretch(1);
}

// Finds out how this computer is reached from outside and tells the server. Runs at the start, after waking up, when
// the network changes and again after a failure; nobody has to ask for it.
void MainWindow::onProbeAndRegister() {
    // Probing reads from the UDP socket that a session would be using, and would steal its packets
    if (HostBusy() || probe_thread_) {
        probe_wanted_ = true;
        return;
    }
    probe_wanted_ = false;
    lan_ips_ = CurrentLanIps();
    onAppendLog(QStringLiteral("[STUN] 正在向 %1:%2 / %3 探测公网映射与 NAT 类型...").arg(server_host_).arg(stun1_port_).arg(stun2_port_));
    auto result = std::make_shared<NatProbeResult>();
    probe_thread_ = QThread::create([this, result, host = server_host_.toStdString(), p1 = stun1_port_, p2 = stun2_port_]() {
        *result = host_transport_.ProbeNat(host, p1, p2, 900);
    });
    connect(probe_thread_, &QThread::finished, this, [this, result]() {
        probe_thread_->deleteLater();
        probe_thread_ = nullptr;
        if (!really_quit_) onProbed(*result);
    });
    probe_thread_->start();
}

void MainWindow::onProbed(const NatProbeResult& result) {
    nat_info_ = result;
    const QString nat_text = QString::fromStdString(nat_info_.nat_type);
    if (nat_info_.ok) {
        probe_failures_ = 0;
        onAppendLog(QStringLiteral("[STUN] 成功! 公网映射=%1:%2 (端口2=%3) NAT=%4 局域网=%5")
            .arg(QString::fromStdString(nat_info_.public_ip))
            .arg(nat_info_.public_port1).arg(nat_info_.public_port2).arg(nat_text, lan_ips_.join(", ")));
    } else {
        // Again after 15 s, 30 s, 1 min ... at most 8 min
        next_probe_ms_ = QDateTime::currentMSecsSinceEpoch() + (15000LL << std::min(probe_failures_++, 5));
        onAppendLog(QStringLiteral("[STUN] 未收到回复（服务端 UDP %1/%2），稍后自动重试").arg(stun1_port_).arg(stun2_port_));
    }
    const QString pub_ip = QString::fromStdString(nat_info_.public_ip);
    if (std::exchange(probe_again_, false) && signal_client_.IsConnected()) { // same network, only this was missing
        signal_client_.UpdateEndpoint(lan_ips_, host_transport_.LocalPort(), pub_ip, nat_info_.public_port1, nat_text, password_);
    } else {
        signal_client_.ConnectToServer(server_host_, signal_port_, device_id_, password_,
                                       lan_ips_, host_transport_.LocalPort(), pub_ip, nat_info_.public_port1, nat_text);
    }
    RefreshNetworkStatus();
}

QStringList MainWindow::CurrentLanIps() {
    QStringList out;
    for (const auto& ip : UdpP2PTransport::EnumerateLanIPv4s()) out.append(QString::fromStdString(ip));
    return out;
}

// Another Wi-Fi, a cable, a VPN: the addresses other computers were told are wrong from then on
void MainWindow::WatchNetwork() {
    if (probe_thread_ || HostBusy()) return;
    QStringList now = CurrentLanIps(), known = lan_ips_;
    now.sort();
    known.sort();
    if (now != known) {
        // Two looks in a row must agree, addresses come and go while a network is being set up
        const bool settled = now == seen_lan_ips_;
        seen_lan_ips_ = now;
        if (!settled || now.isEmpty()) return;
        onAppendLog(QStringLiteral("[网络] 网络已变化，自动重新探测"));
        probe_failures_ = 0;
        onProbeAndRegister();
    } else if (probe_wanted_) {
        onProbeAndRegister();
    } else if (!nat_info_.ok && next_probe_ms_ != 0 && QDateTime::currentMSecsSinceEpoch() >= next_probe_ms_) {
        probe_again_ = true;
        onProbeAndRegister();
    }
}

void MainWindow::RefreshNetworkStatus() {
    QString s;
    if (!signal_client_.IsConnected()) s = QStringLiteral("未连接到服务器，正在自动重试…");
    else if (!nat_info_.ok) s = QStringLiteral("已连接。当前网络可能不支持直连，远程时会改用服务器中转；会自动重新检测");
    else if (nat_info_.nat_type == "cone") s = QStringLiteral("已连接，支持与其他设备直连");
    else s = QStringLiteral("已连接。当前网络限制较多，与部分设备会改用服务器中转");
#ifdef _WIN32
    if (firewall_blocked_) s += QStringLiteral("%1Windows 防火墙尚未放行，直连可能失败，下次启动时会再次请求放行").arg(s.endsWith(QChar(0x2026)) ? QString() : QStringLiteral("。"));
#endif
    endpoint_detail_lbl_->setText(s);
}

void MainWindow::QueryDeviceStatus() {
    if (saved_devices_.isEmpty() || !signal_client_.IsConnected()) return;
    QStringList ids;
    for (const auto& d : saved_devices_) ids << d.device_id;
    signal_client_.QueryStatus(ids);
}

MainWindow::DeviceState MainWindow::StateOf(const QString& dev_id) const {
    if (video_window_ && video_window_->TargetId() == dev_id && video_window_->IsLinkConnected()) return DeviceState::Online;
    return device_states_.value(dev_id, DeviceState::Unknown);
}

void MainWindow::onDeviceStatus(const QStringList& online, const QStringList& updating) {
    QHash<QString, DeviceState> now;
    for (const auto& d : saved_devices_) {
        now[d.device_id] = updating.contains(d.device_id) ? DeviceState::Updating
                         : online.contains(d.device_id)   ? DeviceState::Online
                                                          : DeviceState::Offline;
    }
    const bool changed = now != device_states_;
    device_states_ = now;
    if (video_window_ && !video_window_->IsWaitingForUpdate() &&
        video_window_->Viewer()->GetStats().transport.peer_silent_ms >= 5000) {
        // Silent and signed off: a crash, a reboot, or an update by a version that does not announce it. While the
        // server still sees the computer it is only the direct connection that is troubled, which recovers itself.
        const DeviceState st = device_states_.value(video_window_->TargetId(), DeviceState::Unknown);
        if (st == DeviceState::Offline || st == DeviceState::Updating) video_window_->EnterUpdateWait(st == DeviceState::Updating);
    }
    if (changed) {
        RebuildDeviceViews();
        RefreshSelectedDeviceHero();
    }
}

void MainWindow::onSignalStateChanged(bool connected) {
    if (!connected) device_states_.clear(); // no longer known
    RefreshNetworkStatus();
    RebuildDeviceViews();
    RefreshSelectedDeviceHero();
    UpdateTrayStatus();
}

void MainWindow::onRegistered(bool ok, const QString& obs_ip, quint16 relay_port, const QString& error) {
    if (ok) {
        onAppendLog(QStringLiteral("[信令] 注册成功! 观测IP=%1, Relay端口=%2").arg(obs_ip).arg(relay_port));
        QueryDeviceStatus();
    } else {
        onAppendLog(QStringLiteral("[信令] 注册失败: %1").arg(error));
    }
    UpdateTrayStatus();
}

void MainWindow::onQuickConnectDevice(const QString& dev_id, const QString& pwd, const QString& alias,
                                      bool view_only, PendingToolAction pending_act,
                                      const QString& launch_target, const QString& launch_args) {
    target_id_edit_->setText(dev_id);
    target_pwd_edit_->setText(pwd);
    pending_viewer_alias_ = alias;
    pending_viewer_view_only_ = view_only;
    pending_viewer_action_ = pending_act;
    pending_viewer_launch_target_ = launch_target;
    pending_viewer_launch_args_ = launch_args;
    onConnectClicked();
}

void MainWindow::onConnectClicked() {
    QString tid = target_id_edit_->text().remove(' ').remove('-').trimmed();
    QString tpwd = target_pwd_edit_->text().trimmed();
    if (tid.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("提示"), QStringLiteral("请输入目标控制码（设备 ID）"));
        return;
    }
    if (!signal_client_.IsConnected()) {
        QMessageBox::warning(this, QStringLiteral("提示"), QStringLiteral("信令服务器未连接，请先检查「设置」"));
        return;
    }

    if (video_window_ && video_window_->IsWaitingForUpdate()) {
        // Another session is wanted instead; closing ends the waiting, which clears what this request was given
        const QString alias = pending_viewer_alias_;
        const bool view_only = pending_viewer_view_only_;
        video_window_->close();
        pending_viewer_alias_ = alias;
        pending_viewer_view_only_ = view_only;
    }
    RequestViewerSession(tid, tpwd);
    UpsertDeviceRecord(tid, tpwd, pending_viewer_alias_, fav_after_connect_chk_->isChecked());
}

void MainWindow::StopUpdateReconnect() {
    update_reconnect_.Cancel();
    pending_viewer_session_id_.clear(); // a late answer must not open a window
    pending_viewer_alias_.clear();
    pending_viewer_view_only_ = false;
}

void MainWindow::RequestViewerSession(const QString& tid, const QString& tpwd) {
    pending_viewer_pwd_ = tpwd;
    auto vnat = viewer_transport_.ProbeNat(server_host_.toStdString(), stun1_port_, stun2_port_, 700);
    pending_viewer_session_id_ = QUuid::createUuid().toString(QUuid::WithoutBraces).left(12);
    pending_viewer_fps_ = init_fps_combo_->currentData().toInt();
    pending_viewer_bitrate_ = init_quality_combo_->currentData().toInt();
    if (pending_viewer_alias_.isEmpty()) {
        pending_viewer_alias_ = LookupAlias(tid);
    }

    onAppendLog(QStringLiteral("[主控] 发起连接 target=%1 session=%2 viewer_pub=%3:%4 (%5)")
        .arg(tid, pending_viewer_session_id_, QString::fromStdString(vnat.public_ip))
        .arg(vnat.public_port1).arg(QString::fromStdString(vnat.nat_type)));

    signal_client_.RequestConnect(
        pending_viewer_session_id_, tid, tpwd,
        lan_ips_, viewer_transport_.LocalPort(),
        QString::fromStdString(vnat.public_ip), vnat.public_port1,
        QString::fromStdString(vnat.nat_type), pending_viewer_fps_, pending_viewer_bitrate_);
}

void MainWindow::onConnectAck(const ConnectAckInfo& info) {
    if (!info.session_id.isEmpty() && info.session_id != pending_viewer_session_id_) {
        // Answer to a request that was given up or repeated meanwhile
        if (info.ok) signal_client_.SendDisconnect(info.session_id, info.peer_id);
        return;
    }
    if (update_reconnect_.Active()) {
        update_reconnect_.OnAnswer(info.ok, info.error);
        if (!info.ok) return;
    }
    if (!info.ok) {
        pending_viewer_alias_.clear();
        pending_viewer_view_only_ = false;
        pending_viewer_action_ = PendingToolAction::None;
        pending_viewer_launch_target_.clear();
        pending_viewer_launch_args_.clear();
        onAppendLog(QStringLiteral("[主控] 连接被拒绝: %1").arg(info.error));
        QString why = info.error;
        if (why.contains(QStringLiteral("updating"))) {
            why = QStringLiteral("对方正在更新 OpenRemote，通常一分钟内完成。\n设备状态变回「在线」后即可连接。");
        } else if (why.contains(QStringLiteral("offline")) || why.contains(QStringLiteral("不在线"))) {
            why = QStringLiteral("对方不在线。\n请确认它已开机联网并启动 OpenRemote；如果刚刚更新过，请稍等片刻再试。");
        } else if (why.contains(QStringLiteral("password"))) {
            why = QStringLiteral("访问密码错误");
        }
        QueryDeviceStatus();
        QMessageBox::warning(this, QStringLiteral("连接失败"), why);
        return;
    }

    onAppendLog(QStringLiteral("[主控] 撮合成功! peer=%1 pub=%2:%3 nat=%4 relay_token=%5")
        .arg(info.peer_id, QString::fromStdString(info.candidates.pub_ip))
        .arg(info.candidates.pub_port)
        .arg(QString::fromStdString(info.candidates.nat_type))
        .arg(info.candidates.relay_token));

    // After an update the new window takes the exact place of the old one, which goes only once it is covered
    QPointer<VideoWindow> updated;
    if (video_window_ && video_window_->IsWaitingForUpdate()) {
        updated = video_window_;
        disconnect(updated, nullptr, this, nullptr);
        video_window_ = nullptr;
    } else if (video_window_) {
        video_window_->close();
        video_window_ = nullptr;
    }

    QString alias = pending_viewer_alias_.isEmpty() ? LookupAlias(info.peer_id) : pending_viewer_alias_;
    bool view_only = pending_viewer_view_only_;
    PendingToolAction pend_act = pending_viewer_action_;
    QString pend_lt = pending_viewer_launch_target_;
    QString pend_la = pending_viewer_launch_args_;
    pending_viewer_alias_.clear();
    pending_viewer_view_only_ = false;
    pending_viewer_action_ = PendingToolAction::None;
    pending_viewer_launch_target_.clear();
    pending_viewer_launch_args_.clear();

    video_window_ = new VideoWindow(
        info.session_id, info.peer_id, alias,
        QString::fromStdString(nat_info_.public_ip),
        &viewer_transport_, info.candidates,
        pending_viewer_bitrate_, pending_viewer_fps_,
        auto_clip_chk_->isChecked(), view_only);
    video_window_->setAttribute(Qt::WA_DeleteOnClose);
    video_window_->SetKeyMap(key_map_chk_->isChecked());
    if (pend_act != PendingToolAction::None) {
        video_window_->SetPendingAction(pend_act, pend_lt, pend_la);
    }
    connect(video_window_, &VideoWindow::launchResult, this, [this](bool ok, const QString& msg) {
        onAppendLog(QStringLiteral("[快速启动] %1: %2").arg(ok ? QStringLiteral("成功") : QStringLiteral("失败"), msg));
    });
    connect(video_window_, &VideoWindow::coverCaptured, this, [this](const QString& tid, const QByteArray& jpeg) {
        SaveDeviceCover(tid, jpeg);
    });
    connect(video_window_, &VideoWindow::qualityChanged, this, [this](int bitrate_kbps, int fps) {
        int qi = init_quality_combo_->findData(bitrate_kbps);
        if (qi >= 0) {
            QSignalBlocker b(init_quality_combo_);
            init_quality_combo_->setCurrentIndex(qi);
        }
        int fi = init_fps_combo_->findData(fps);
        if (fi >= 0) {
            QSignalBlocker b(init_fps_combo_);
            init_fps_combo_->setCurrentIndex(fi);
        }
        SaveSettings();
    });
    connect(video_window_, &VideoWindow::hostRestarting, this, [this]() {
        onAppendLog(QStringLiteral("[主控] 远端正在更新或已离线，等待它重新上线..."));
        update_reconnect_.Begin();
        QueryDeviceStatus();
        RebuildDeviceViews(); // no longer "online" because of this window
        RefreshSelectedDeviceHero();
    });
    connect(video_window_, &VideoWindow::hostSilent, this, &MainWindow::QueryDeviceStatus);
    connect(video_window_, &VideoWindow::reconnectRequested, this, [this]() { update_reconnect_.Begin(true); });
    connect(video_window_, &VideoWindow::sessionClosed, this, [this](const QString& sid, const QString& tid) {
        if (video_window_ && video_window_->IsWaitingForUpdate()) StopUpdateReconnect();
        signal_client_.SendDisconnect(sid, tid);
        video_window_ = nullptr;
        RebuildDeviceViews();
        RefreshSelectedDeviceHero();
        onAppendLog(QStringLiteral("[主控] 会话已关闭: %1").arg(sid));
    });
    if (updated) {
        const bool full = updated->isFullScreen() || updated->isMaximized();
        video_window_->setGeometry(full ? updated->normalGeometry() : updated->geometry());
        if (full) video_window_->setWindowState(updated->windowState() & ~Qt::WindowMinimized);
    }
    video_window_->show();
    if (updated) {
        onAppendLog(QStringLiteral("[主控] 远端已重新上线，已自动重新连接"));
        updated->close();
    }
    selected_device_id_ = info.peer_id;
    RebuildDeviceViews();
    RefreshSelectedDeviceHero();
    onSwitchPage(0);
    QueryDeviceStatus();
}

void MainWindow::onLocalClipboardChanged() {
    if (!HostActive() || !auto_clip_chk_->isChecked()) return;
    if (ignore_next_host_clip_) {
        ignore_next_host_clip_ = false;
        return;
    }
    QString txt = QApplication::clipboard()->text();
    if (txt.isEmpty() || txt == last_host_clip_) return;
    last_host_clip_ = txt;
    if (!remote_host_.SendClipboard(txt.toUtf8().toStdString())) onAppendLog(QStringLiteral("[剪贴板] 文字超过 4 MB，没有同步到控制端"));
}

void MainWindow::onIncomingCall(const IncomingCallInfo& info) {
    if (!allow_control_chk_->isChecked()) {
        onAppendLog(QStringLiteral("[被控] 已拒绝来自 %1 的远控请求").arg(info.peer_id));
        signal_client_.SendDisconnect(info.session_id, info.peer_id,
                                      QStringLiteral("被控端已关闭「允许被远控」开关"));
        return;
    }

    if (HostBusy()) { // the session before has to be gone first
        pending_call_ = std::make_unique<IncomingCallInfo>(info);
        EndHostSession(false);
        return;
    }
    if (probe_thread_) probe_thread_->wait(); // it is using the socket this session needs, for less than a second

    onAppendLog(QStringLiteral("[被控] 收到远控呼叫 from=%1 pub=%2:%3 nat=%4 relay_token=%5")
        .arg(info.peer_id, QString::fromStdString(info.candidates.pub_ip))
        .arg(info.candidates.pub_port)
        .arg(QString::fromStdString(info.candidates.nat_type))
        .arg(info.candidates.relay_token));

    HostSessionConfig cfg;
    cfg.target_fps = static_cast<uint32_t>(info.fps);
    cfg.target_bitrate_kbps = static_cast<uint32_t>(info.bitrate_kbps);
    cfg.fec_enabled = fec_chk_->isChecked();
    cfg.allow_input = allow_input_chk_->isChecked();
    cfg.initial_privacy_screen = default_privacy_chk_->isChecked();
    // Honor caller's quality preset (Blu-ray 4K / 2K / 1080P / 720P), capped by local max_res_combo_
    uint32_t req_w = 3840, req_h = 2160;
    if (cfg.target_bitrate_kbps <= 4500) { req_w = 1280; req_h = 720; }
    else if (cfg.target_bitrate_kbps <= 9000) { req_w = 1920; req_h = 1080; }
    else if (cfg.target_bitrate_kbps <= 18000) { req_w = 2560; req_h = 1440; }

    int max_h = max_res_combo_->currentData().toInt();
    if (max_h == 1080) {
        cfg.max_width = std::min<uint32_t>(req_w, 1920);
        cfg.max_height = std::min<uint32_t>(req_h, 1080);
    } else if (max_h == 1440) {
        cfg.max_width = std::min<uint32_t>(req_w, 2560);
        cfg.max_height = std::min<uint32_t>(req_h, 1440);
    } else {
        cfg.max_width = req_w;
        cfg.max_height = req_h;
    }

    // Extract actual OS desktop wallpaper (not open windows!) to send as cover image
#ifdef __APPLE__
    cfg.wallpaper_jpeg = CaptureMacDesktopWallpaperJpeg(kWallpaperMax.width(), kWallpaperMax.height(), kWallpaperBytes);
#elif defined(_WIN32)
    cfg.wallpaper_jpeg = CaptureWallpaperJpeg();
#endif

    // Wake sleeping display & hold display-awake assertion for the duration of the remote session
    power_mgr_.WakeDisplay();
    power_mgr_.SetKeepDisplayAwake(true);
    cfg.wake_display = [this]() { power_mgr_.WakeDisplay(); };

    session_locked_ = false;
    active_host_session_id_ = info.session_id;
    active_host_peer_id_ = info.peer_id;

    auto clip_cb = [this](const std::string& utf8_text) {
        QString qtext = QString::fromUtf8(utf8_text.data(), static_cast<qsizetype>(utf8_text.size()));
        QMetaObject::invokeMethod(this, [this, qtext]() {
            if (!auto_clip_chk_->isChecked() || qtext.isEmpty() || qtext == last_host_clip_) return;
            last_host_clip_ = qtext;
            ignore_next_host_clip_ = true;
            QApplication::clipboard()->setText(qtext);
        }, Qt::QueuedConnection);
    };
    // Only fails if the network session cannot start; capture problems are retried inside the session
    bool ok = remote_host_.Start(&host_transport_, info.candidates, cfg, clip_cb);

    if (ok) {
        selected_device_id_ = kSelfDeviceKey;
        RebuildDeviceViews();
        RefreshSelectedDeviceHero();
        UpdateTrayStatus();
#ifdef __APPLE__
        if (!HasMacScreenRecordingPermission()) {
            onAppendLog(QStringLiteral("[被控] 缺少「屏幕录制」权限，请在系统设置中重新勾选 OpenRemote 并重启"));
        }
#endif
        onAppendLog(QStringLiteral("[被控] 推流引擎已启动（硬件光标同步 + 多屏 + 隐私屏 + 自动剪贴板）"));
    } else {
        power_mgr_.SetKeepDisplayAwake(false);
        QString reason = QStringLiteral("被控端网络会话启动失败，请重试");
        onAppendLog(QStringLiteral("[被控] 推流引擎启动失败：%1").arg(reason));
        signal_client_.SendDisconnect(info.session_id, info.peer_id, reason);
    }
}

#ifdef _WIN32
void MainWindow::RefreshSecureService() {
    const SecureServiceState st = QuerySecureService();
    secure_service_chk_->setChecked(st == SecureServiceState::Running);
    QString hint;
    switch (st) {
    case SecureServiceState::Running: hint = QStringLiteral("已开启，锁屏和管理员权限弹窗时也能继续操作"); break;
    case SecureServiceState::Stopped: hint = QStringLiteral("系统服务没有运行，重新开启即可修复"); break;
    case SecureServiceState::OtherVersion: hint = QStringLiteral("系统服务需要更新，请重新开启"); break;
    case SecureServiceState::OtherPath: hint = QStringLiteral("系统服务属于另一个位置的 OpenRemote，重新开启可改为当前程序"); break;
    default: hint = QStringLiteral("开启后，本机锁屏和出现管理员权限弹窗时也能继续远程操作"); break;
    }
    secure_service_hint_->setText(hint);
}

// Needs an administrator's consent, so it happens in the service program itself
void MainWindow::ChangeSecureService(bool install) {
    if (install) {
        QMessageBox ask(QMessageBox::Question, QStringLiteral("开启锁屏远控"),
                        QStringLiteral("将安装 OpenRemote 系统服务。开启后，远程连接期间可以查看和操作锁屏界面、管理员权限弹窗，并可发送 Ctrl+Alt+Del。\n\n"
                                       "请注意：能连上本机的人也能操作这些界面；本机上的恶意程序若冒充 OpenRemote，也可能借此获得管理员权限。请只在你信任的电脑上开启。"),
                        QMessageBox::NoButton, this);
        auto* yes = ask.addButton(QStringLiteral("安装"), QMessageBox::AcceptRole);
        ask.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        ask.exec();
        if (ask.clickedButton() != yes) {
            RefreshSecureService();
            return;
        }
    }
    const std::wstring exe = QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + QStringLiteral("/openremote_service.exe")).toStdWString();
    const std::wstring args = install ? QStringLiteral("--install \"%1\"").arg(QDir::toNativeSeparators(QCoreApplication::applicationFilePath())).toStdWString()
                                      : std::wstring(L"--uninstall");
    secure_service_chk_->setEnabled(false);
    secure_service_hint_->setText(QStringLiteral("正在处理，如出现管理员权限弹窗请确认…"));
    auto code = std::make_shared<DWORD>(1);
    auto* wait = QThread::create([code, exe, args]() {
        SHELLEXECUTEINFOW ei{};
        ei.cbSize = sizeof(ei);
        ei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
        ei.lpVerb = L"runas";
        ei.lpFile = exe.c_str();
        ei.lpParameters = args.c_str();
        ei.nShow = SW_HIDE;
        if (ShellExecuteExW(&ei) && ei.hProcess) {
            WaitForSingleObject(ei.hProcess, 60000);
            GetExitCodeProcess(ei.hProcess, code.get());
            CloseHandle(ei.hProcess);
            Sleep(500); // the service is starting
        }
    });
    connect(wait, &QThread::finished, this, [this, code, install]() {
        secure_service_chk_->setEnabled(true);
        RefreshSecureService();
        onAppendLog(*code != 0 ? QStringLiteral("[服务] 操作未完成（代码 %1）").arg(*code)
                    : install  ? QStringLiteral("[服务] 锁屏远控已开启") : QStringLiteral("[服务] 锁屏远控已关闭，系统服务已卸载"));
    });
    connect(wait, &QThread::finished, wait, &QObject::deleteLater);
    wait->start();
}
#endif

bool MainWindow::WantsLock() const {
    return lock_on_end_chk_->isChecked() && !session_locked_ &&
           remote_host_.GetStats().transport.peer_heard; // not for a call that never got through
}

void MainWindow::LogLock(bool ok) {
    onAppendLog(ok ? QStringLiteral("[被控] 远程连接已断开，已锁定屏幕") : QStringLiteral("[被控] 远程连接已断开，但锁定屏幕失败"));
}

// Locking the screen and stopping the capture ask other processes and wait for threads. Whatever takes long there must
// not stop the main thread: it keeps this computer online.
void MainWindow::EndHostSession(bool may_lock) {
    if (!HostActive()) return;
    const bool lock = may_lock && WantsLock();
    if (lock) session_locked_ = true;
    auto locked = std::make_shared<bool>(false);
    host_stop_clock_.start();
    host_stop_thread_ = QThread::create([this, lock, locked]() {
#ifdef _WIN32
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
#endif
        if (lock) *locked = PowerManager::LockScreen(); // first, or the desktop shows between privacy screen and lock
        remote_host_.Stop();
#ifdef _WIN32
        if (SUCCEEDED(com)) CoUninitialize();
#endif
    });
    connect(host_stop_thread_, &QThread::finished, this, [this, lock, locked]() {
        host_stop_thread_->deleteLater();
        host_stop_thread_ = nullptr;
        if (really_quit_) return;
        if (lock) LogLock(*locked);
        if (pending_call_) {
            const auto call = std::move(pending_call_);
            onIncomingCall(*call);
        }
        if (!HostActive()) power_mgr_.SetKeepDisplayAwake(false);
    });
    host_stop_thread_->start();
    active_host_session_id_.clear();
    active_host_peer_id_.clear();
    RebuildDeviceViews();
    RefreshSelectedDeviceHero();
    UpdateTrayStatus();
}

void MainWindow::onPeerDisconnected(const QString& session_id, const QString& reason) {
    if (pending_call_ && pending_call_->session_id == session_id) pending_call_.reset(); // gave up waiting
    if (session_id == active_host_session_id_ && HostActive()) {
        EndHostSession(true);
        onAppendLog(QStringLiteral("[被控] 主控端已断开 session=%1").arg(session_id));
    }
    if (video_window_ && video_window_->SessionId() == session_id) {
        if (reason == UpdateRestartReason()) {
            video_window_->EnterUpdateWait();
            return;
        }
        if (video_window_->IsWaitingForUpdate()) return; // that session is over anyway
        video_window_->close();
        if (!reason.isEmpty()) {
            onAppendLog(QStringLiteral("[主控] 被控端返回断开原因: %1").arg(reason));
            QMessageBox::warning(this, QStringLiteral("远程连接失败"), reason);
        }
    }
}

void MainWindow::onKickHostSession() {
    if (HostActive()) {
        signal_client_.SendDisconnect(active_host_session_id_, active_host_peer_id_);
        EndHostSession(true);
        onAppendLog(QStringLiteral("[被控] 已主动断开当前远程控制会话"));
    }
}

void MainWindow::onHostStatsTick() {
    // A viewer that crashed or lost its network never says goodbye
    if (HostActive() && WantsLock() && remote_host_.GetStats().transport.peer_silent_ms >= 30000) {
        session_locked_ = true;
        auto locked = std::make_shared<bool>(false);
        auto* t = QThread::create([locked]() { *locked = PowerManager::LockScreen(); });
        connect(t, &QThread::finished, this, [this, locked]() { LogLock(*locked); });
        connect(t, &QThread::finished, t, &QObject::deleteLater);
        t->start();
    }
    if (host_stop_thread_ && host_stop_clock_.elapsed() > 25000) self_heal::Restart("a session does not end"); // no new one could start
    if (HostActive() && selected_device_id_ == kSelfDeviceKey) {
        RefreshSelectedDeviceHero();
    }
}

void MainWindow::onAppendLog(const QString& msg) {
    QString ts = QDateTime::currentDateTime().toString("HH:mm:ss.zzz");
    log_edit_->appendPlainText(QStringLiteral("[%1] %2").arg(ts, msg));
}

} // namespace openremote
