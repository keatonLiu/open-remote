#include "remote_tools.h"
#include "theme.h"
#include "ui_effects.h"

#include <algorithm>
#include <cstring>

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMessageBox>
#include <QMimeData>
#include <QScrollBar>
#include <QSettings>
#include <QSplitter>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTextCursor>
#include <QTimer>
#include <QVBoxLayout>

namespace openremote {

static Bytes BytesOf(const QByteArray& b) {
    return {reinterpret_cast<const uint8_t*>(b.constData()), static_cast<size_t>(b.size())};
}

namespace {

QString HumanSize(quint64 b) {
    if (b < 1024ull) return QStringLiteral("%1 B").arg(b);
    if (b < 1024ull * 1024ull) return QStringLiteral("%1 KB").arg(b / 1024.0, 0, 'f', 1);
    if (b < 1024ull * 1024ull * 1024ull) return QStringLiteral("%1 MB").arg(b / (1024.0 * 1024.0), 0, 'f', 2);
    return QStringLiteral("%1 GB").arg(b / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
}

QColor AnsiColorFromCode(int idx, bool bright) {
    static const QColor kNormal[8] = {
        QColor(0x1E, 0x29, 0x3B), QColor(0xF8, 0x71, 0x71),
        QColor(0x4A, 0xDE, 0x80), QColor(0xFA, 0xCC, 0x15),
        QColor(0x60, 0xA5, 0xFA), QColor(0xC0, 0x84, 0xFC),
        QColor(0x22, 0xD3, 0xEE), QColor(0xE2, 0xE8, 0xF0),
    };
    static const QColor kBright[8] = {
        QColor(0x64, 0x74, 0x8B), QColor(0xFC, 0xA5, 0xA5),
        QColor(0x86, 0xEF, 0xAC), QColor(0xFD, 0xE0, 0x47),
        QColor(0x93, 0xC5, 0xFD), QColor(0xD8, 0xB4, 0xFE),
        QColor(0x67, 0xE8, 0xF9), QColor(0xFF, 0xFF, 0xFF),
    };
    idx = std::clamp(idx, 0, 7);
    return bright ? kBright[idx] : kNormal[idx];
}

void StyleTableWidget(QTableWidget* tbl) {
    tbl->setSelectionBehavior(QAbstractItemView::SelectRows);
    tbl->setSelectionMode(QAbstractItemView::SingleSelection);
    tbl->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tbl->setAlternatingRowColors(true);
    tbl->setShowGrid(false);
    tbl->verticalHeader()->setVisible(false);
    tbl->verticalHeader()->setDefaultSectionSize(30);
    tbl->horizontalHeader()->setHighlightSections(false);
    tbl->horizontalHeader()->setStretchLastSection(true);
    tbl->setStyleSheet(
        "QTableWidget { background:#FFFFFF; alternate-background-color:#F8FAFD; "
        "border:1px solid #E2E8F0; border-radius:8px; color:#1F2329; outline:none; }"
        "QTableWidget::item { padding:4px 8px; border:none; }"
        "QTableWidget::item:selected { background:#E6F0FF; color:#1D63DB; }"
        "QHeaderView::section { background:#F4F6FA; color:#5B6472; border:none; "
        "border-bottom:1px solid #E2E8F0; padding:6px 8px; font-weight:600; font-size:12px; }");
}

} // namespace

// ============================================================================
// 1. FileTransferDialog
// ============================================================================

FileTransferDialog::FileTransferDialog(RemoteViewer* viewer, const QString& device_name, QWidget* parent)
    : QDialog(parent), viewer_(viewer)
{
    setWindowTitle(QStringLiteral("文件传输 · %1").arg(device_name));
    setWindowIcon(CreateAppIcon());
    resize(980, 620);
    setMinimumSize(780, 480);
    setStyleSheet("QDialog { background-color:#F6F8FC; }");

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 14);
    root->setSpacing(12);

    // Header
    auto* hdr = new QHBoxLayout();
    auto* title = new QLabel(QStringLiteral("文件传输 · 本地 ↔ %1").arg(device_name), this);
    title->setStyleSheet("color:#111827; font-size:16px; font-weight:700; background:transparent;");
    hdr->addWidget(title);
    hdr->addStretch(1);
    auto* tip = new QLabel(QStringLiteral("P2P 加密直传通道 · 双击文件夹进入"), this);
    tip->setStyleSheet("color:#6B7280; font-size:12px; background:transparent;");
    hdr->addWidget(tip);
    root->addLayout(hdr);

    // Main dual-pane area
    auto* mid = new QHBoxLayout();
    mid->setSpacing(10);

    // ---- Left Pane: Local ----
    auto* local_card = new QFrame(this);
    local_card->setProperty("class", "Card");
    auto* l_lay = new QVBoxLayout(local_card);
    l_lay->setContentsMargins(12, 10, 12, 10);
    l_lay->setSpacing(8);

    auto* l_hdr = new QHBoxLayout();
    auto* l_lbl = new QLabel(QStringLiteral("本地设备"), local_card);
    l_lbl->setStyleSheet("color:#181D26; font-size:13px; font-weight:700; background:transparent;");
    l_hdr->addWidget(l_lbl);
    l_hdr->addStretch(1);

    local_root_combo_ = new QComboBox(local_card);
    local_root_combo_->setFixedWidth(115);
    for (const auto& info : QDir::drives()) {
        local_root_combo_->addItem(QDir::toNativeSeparators(info.absoluteFilePath()), info.absoluteFilePath());
    }
    QString home = QDir::homePath();
    if (local_root_combo_->findData(home) < 0) {
        local_root_combo_->addItem(QStringLiteral("主目录"), home);
    }
    QString desktop = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    if (!desktop.isEmpty()) {
        local_root_combo_->addItem(QStringLiteral("桌面"), desktop);
    }
    connect(local_root_combo_, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        RefreshLocal(local_root_combo_->itemData(idx).toString());
    });
    l_hdr->addWidget(local_root_combo_);

    auto* l_up = new QPushButton(QStringLiteral("上级"), local_card);
    l_up->setProperty("class", "SecondaryBtn");
    connect(l_up, &QPushButton::clicked, this, [this]() {
        QDir d(local_path_);
        if (d.cdUp()) RefreshLocal(d.absolutePath());
    });
    l_hdr->addWidget(l_up);

    auto* l_mkdir = new QPushButton(QStringLiteral("新建"), local_card);
    l_mkdir->setProperty("class", "SecondaryBtn");
    connect(l_mkdir, &QPushButton::clicked, this, &FileTransferDialog::CreateLocalFolder);
    l_hdr->addWidget(l_mkdir);

    auto* l_ref = new QPushButton(QStringLiteral("刷新"), local_card);
    l_ref->setProperty("class", "SecondaryBtn");
    connect(l_ref, &QPushButton::clicked, this, [this]() { RefreshLocal(local_path_); });
    l_hdr->addWidget(l_ref);
    l_lay->addLayout(l_hdr);

    local_path_edit_ = new QLineEdit(local_card);
    connect(local_path_edit_, &QLineEdit::returnPressed, this, [this]() {
        RefreshLocal(local_path_edit_->text().trimmed());
    });
    l_lay->addWidget(local_path_edit_);

    local_table_ = new QTableWidget(0, 3, local_card);
    local_table_->setHorizontalHeaderLabels({QStringLiteral("名称"), QStringLiteral("大小"), QStringLiteral("修改时间")});
    local_table_->setColumnWidth(0, 210);
    local_table_->setColumnWidth(1, 78);
    StyleTableWidget(local_table_);
    connect(local_table_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        auto* it = local_table_->item(row, 0);
        if (!it) return;
        if (it->data(Qt::UserRole + 1).toBool()) {
            RefreshLocal(it->data(Qt::UserRole).toString());
        }
    });
    l_lay->addWidget(local_table_, 1);
    mid->addWidget(local_card, 1);

    // ---- Center Action Column ----
    auto* center_col = new QVBoxLayout();
    center_col->setSpacing(10);
    center_col->addStretch(1);

    upload_btn_ = new QPushButton(QStringLiteral("上传 →"), this);
    upload_btn_->setProperty("class", "PrimaryBtn");
    upload_btn_->setFixedWidth(92);
    connect(upload_btn_, &QPushButton::clicked, this, &FileTransferDialog::StartUpload);
    center_col->addWidget(upload_btn_);

    download_btn_ = new QPushButton(QStringLiteral("← 下载"), this);
    download_btn_->setProperty("class", "PrimaryBtn");
    download_btn_->setFixedWidth(92);
    connect(download_btn_, &QPushButton::clicked, this, &FileTransferDialog::StartDownload);
    center_col->addWidget(download_btn_);

    center_col->addStretch(1);
    mid->addLayout(center_col);

    // ---- Right Pane: Remote ----
    auto* remote_card = new QFrame(this);
    remote_card->setProperty("class", "Card");
    auto* r_lay = new QVBoxLayout(remote_card);
    r_lay->setContentsMargins(12, 10, 12, 10);
    r_lay->setSpacing(8);

    auto* r_hdr = new QHBoxLayout();
    auto* r_lbl = new QLabel(QStringLiteral("远端设备 (%1)").arg(device_name), remote_card);
    r_lbl->setStyleSheet("color:#181D26; font-size:13px; font-weight:700; background:transparent;");
    r_hdr->addWidget(r_lbl);
    r_hdr->addStretch(1);

    remote_root_combo_ = new QComboBox(remote_card);
    remote_root_combo_->setFixedWidth(105);
    connect(remote_root_combo_, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        RefreshRemote(remote_root_combo_->itemData(idx).toString());
    });
    r_hdr->addWidget(remote_root_combo_);

    auto* r_up = new QPushButton(QStringLiteral("上级"), remote_card);
    r_up->setProperty("class", "SecondaryBtn");
    connect(r_up, &QPushButton::clicked, this, [this]() {
        RefreshRemote(ParentRemotePath(remote_path_));
    });
    r_hdr->addWidget(r_up);

    auto* r_mkdir = new QPushButton(QStringLiteral("新建"), remote_card);
    r_mkdir->setProperty("class", "SecondaryBtn");
    connect(r_mkdir, &QPushButton::clicked, this, &FileTransferDialog::CreateRemoteFolder);
    r_hdr->addWidget(r_mkdir);

    auto* r_ren = new QPushButton(QStringLiteral("重命名"), remote_card);
    r_ren->setProperty("class", "SecondaryBtn");
    connect(r_ren, &QPushButton::clicked, this, &FileTransferDialog::RenameRemoteSelected);
    r_hdr->addWidget(r_ren);

    auto* r_del = new QPushButton(QStringLiteral("删除"), remote_card);
    r_del->setProperty("class", "DangerBtn");
    connect(r_del, &QPushButton::clicked, this, &FileTransferDialog::DeleteRemoteSelected);
    r_hdr->addWidget(r_del);

    auto* r_ref = new QPushButton(QStringLiteral("刷新"), remote_card);
    r_ref->setProperty("class", "SecondaryBtn");
    connect(r_ref, &QPushButton::clicked, this, [this]() { RefreshRemote(remote_path_); });
    r_hdr->addWidget(r_ref);
    r_lay->addLayout(r_hdr);

    remote_path_edit_ = new QLineEdit(remote_card);
    connect(remote_path_edit_, &QLineEdit::returnPressed, this, [this]() {
        RefreshRemote(remote_path_edit_->text().trimmed());
    });
    r_lay->addWidget(remote_path_edit_);

    remote_table_ = new QTableWidget(0, 3, remote_card);
    remote_table_->setHorizontalHeaderLabels({QStringLiteral("名称"), QStringLiteral("大小"), QStringLiteral("修改时间")});
    remote_table_->setColumnWidth(0, 210);
    remote_table_->setColumnWidth(1, 78);
    StyleTableWidget(remote_table_);
    connect(remote_table_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (row < 0 || row >= remote_items_.size()) return;
        const auto& it = remote_items_[row];
        if (it.is_dir) {
            RefreshRemote(JoinRemotePath(remote_path_, it.name));
        }
    });
    r_lay->addWidget(remote_table_, 1);
    mid->addWidget(remote_card, 1);

    root->addLayout(mid, 1);

    // ---- Bottom Transfer Status Bar ----
    auto* foot = new QFrame(this);
    foot->setProperty("class", "Card");
    auto* f_lay = new QHBoxLayout(foot);
    f_lay->setContentsMargins(14, 10, 14, 10);
    f_lay->setSpacing(12);

    status_lbl_ = new QLabel(QStringLiteral("就绪 — 请选择文件进行上传或下载"), foot);
    status_lbl_->setStyleSheet("color:#374151; font-size:12px; background:transparent;");
    f_lay->addWidget(status_lbl_, 1);

    progress_bar_ = new QProgressBar(foot);
    progress_bar_->setRange(0, 100);
    progress_bar_->setValue(0);
    progress_bar_->setFixedWidth(220);
    progress_bar_->setFixedHeight(14);
    progress_bar_->setTextVisible(false);
    progress_bar_->setStyleSheet(
        "QProgressBar { background:#E5EBF3; border:none; border-radius:7px; }"
        "QProgressBar::chunk { background:#2B75F3; border-radius:7px; }");
    f_lay->addWidget(progress_bar_);

    speed_lbl_ = new QLabel(QStringLiteral("--"), foot);
    speed_lbl_->setFixedWidth(96);
    speed_lbl_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    speed_lbl_->setStyleSheet("color:#1D63DB; font-size:12px; font-weight:600; background:transparent;");
    f_lay->addWidget(speed_lbl_);

    root->addWidget(foot);

    ApplyNativeWindowChrome(this);
    RefreshLocal(desktop.isEmpty() ? home : desktop);
    RefreshRemote();
}

FileTransferDialog::~FileTransferDialog() {
    cancel_upload_.store(true);
    if (upload_thread_.joinable()) upload_thread_.join();
    if (dl_file_ && dl_file_->isOpen()) dl_file_->close();
}

void FileTransferDialog::closeEvent(QCloseEvent* event) {
    cancel_upload_.store(true);
    QDialog::closeEvent(event);
}

QString FileTransferDialog::FormatBytes(quint64 bytes) {
    return HumanSize(bytes);
}

QString FileTransferDialog::JoinRemotePath(const QString& base, const QString& name) const {
    if (base.isEmpty()) return name;
    QChar sep = base.contains('\\') ? QLatin1Char('\\') : QLatin1Char('/');
    if (base.endsWith('/') || base.endsWith('\\')) return base + name;
    return base + sep + name;
}

QString FileTransferDialog::ParentRemotePath(const QString& path) const {
    if (path.isEmpty() || path == "/") return path;
    QString p = path;
    while (p.size() > 1 && (p.endsWith('/') || p.endsWith('\\'))) {
        if (p.size() == 3 && p[1] == ':') return p; // e.g. C:\ root
        p.chop(1);
    }
    int idx = std::max(p.lastIndexOf('/'), p.lastIndexOf('\\'));
    if (idx < 0) return p;
    if (idx == 0) return QStringLiteral("/");
    if (idx == 2 && p[1] == ':') return p.left(3);
    return p.left(idx);
}

void FileTransferDialog::RefreshLocal(const QString& path) {
    QDir d(path.isEmpty() ? QDir::homePath() : path);
    if (!d.exists()) return;
    local_path_ = QDir::toNativeSeparators(d.absolutePath());
    local_path_edit_->setText(local_path_);
    PopulateLocalTable();
}

void FileTransferDialog::PopulateLocalTable() {
    QDir d(local_path_);
    QFileInfoList list = d.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot,
                                         QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
    local_table_->setRowCount(list.size());
    for (int i = 0; i < list.size(); ++i) {
        const auto& fi = list[i];
        QString disp = fi.isDir() ? (QStringLiteral("📁 ") + fi.fileName()) : (QStringLiteral("📄 ") + fi.fileName());
        auto* n_it = new QTableWidgetItem(disp);
        n_it->setData(Qt::UserRole, fi.absoluteFilePath());
        n_it->setData(Qt::UserRole + 1, fi.isDir());
        n_it->setData(Qt::UserRole + 2, fi.fileName());
        local_table_->setItem(i, 0, n_it);

        auto* s_it = new QTableWidgetItem(fi.isDir() ? QStringLiteral("文件夹") : FormatBytes(static_cast<quint64>(fi.size())));
        s_it->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        local_table_->setItem(i, 1, s_it);

        auto* t_it = new QTableWidgetItem(fi.lastModified().toString("yyyy-MM-dd HH:mm"));
        local_table_->setItem(i, 2, t_it);
    }
}

void FileTransferDialog::RefreshRemote(const QString& path) {
    if (!viewer_ || !viewer_->IsRunning()) return;
    uint32_t sid = next_stream_id_.fetch_add(1);
    viewer_->SendServiceString(SVC_FS, FS_LIST_REQ, sid, path.toUtf8().toStdString());
    status_lbl_->setText(QStringLiteral("正在读取远端目录..."));
}

void FileTransferDialog::PopulateRemoteTable() {
    remote_table_->setRowCount(remote_items_.size());
    for (int i = 0; i < remote_items_.size(); ++i) {
        const auto& it = remote_items_[i];
        QString disp = it.is_dir ? (QStringLiteral("📁 ") + it.name) : (QStringLiteral("📄 ") + it.name);
        remote_table_->setItem(i, 0, new QTableWidgetItem(disp));

        auto* s_it = new QTableWidgetItem(it.is_dir ? QStringLiteral("文件夹") : FormatBytes(it.size));
        s_it->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        remote_table_->setItem(i, 1, s_it);

        QString mtime = it.mtime > 0
            ? QDateTime::fromSecsSinceEpoch(it.mtime).toString("yyyy-MM-dd HH:mm")
            : QStringLiteral("--");
        remote_table_->setItem(i, 2, new QTableWidgetItem(mtime));
    }
}

void FileTransferDialog::CreateLocalFolder() {
    bool ok = false;
    QString name = QInputDialog::getText(this, QStringLiteral("新建本地文件夹"),
                                         QStringLiteral("文件夹名称:"), QLineEdit::Normal, {}, &ok);
    if (!ok || name.trimmed().isEmpty()) return;
    QDir(local_path_).mkpath(name.trimmed());
    RefreshLocal(local_path_);
}

void FileTransferDialog::CreateRemoteFolder() {
    if (!viewer_ || remote_path_.isEmpty()) return;
    bool ok = false;
    QString name = QInputDialog::getText(this, QStringLiteral("新建远端文件夹"),
                                         QStringLiteral("文件夹名称:"), QLineEdit::Normal, {}, &ok);
    if (!ok || name.trimmed().isEmpty()) return;
    QString full = JoinRemotePath(remote_path_, name.trimmed());
    viewer_->SendServiceString(SVC_FS, FS_MKDIR, next_stream_id_.fetch_add(1), full.toUtf8().toStdString());
}

void FileTransferDialog::RenameRemoteSelected() {
    if (!viewer_) return;
    int row = remote_table_->currentRow();
    if (row < 0 || row >= remote_items_.size()) return;
    QString old_name = remote_items_[row].name;
    bool ok = false;
    QString new_name = QInputDialog::getText(this, QStringLiteral("重命名远端项目"),
                                             QStringLiteral("新名称:"), QLineEdit::Normal, old_name, &ok);
    if (!ok || new_name.trimmed().isEmpty() || new_name.trimmed() == old_name) return;
    QString payload = JoinRemotePath(remote_path_, old_name) + QLatin1Char('\n') +
                      JoinRemotePath(remote_path_, new_name.trimmed());
    viewer_->SendServiceString(SVC_FS, FS_RENAME, next_stream_id_.fetch_add(1), payload.toUtf8().toStdString());
}

void FileTransferDialog::DeleteRemoteSelected() {
    if (!viewer_) return;
    int row = remote_table_->currentRow();
    if (row < 0 || row >= remote_items_.size()) return;
    QString name = remote_items_[row].name;
    if (QMessageBox::question(this, QStringLiteral("确认删除"),
            QStringLiteral("确定永久删除远端「%1」吗？").arg(name)) != QMessageBox::Yes) {
        return;
    }
    QString full = JoinRemotePath(remote_path_, name);
    viewer_->SendServiceString(SVC_FS, FS_DELETE, next_stream_id_.fetch_add(1), full.toUtf8().toStdString());
}

void FileTransferDialog::StartUpload() {
    if (!viewer_ || !viewer_->IsRunning()) return;
    if (active_upload_id_ != 0 || active_dl_id_ != 0) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("当前已有正在进行的传输任务，请稍候。"));
        return;
    }
    int row = local_table_->currentRow();
    if (row < 0) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先在左侧选择一个本地文件。"));
        return;
    }
    auto* it = local_table_->item(row, 0);
    if (!it || it->data(Qt::UserRole + 1).toBool()) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("目前支持上传单个文件，请选择文件而非文件夹。"));
        return;
    }
    QString src_path = it->data(Qt::UserRole).toString();
    QString fname = it->data(Qt::UserRole + 2).toString();
    QString dst_path = JoinRemotePath(remote_path_, fname);

    QFileInfo fi(src_path);
    quint64 total = static_cast<quint64>(fi.size());
    uint32_t sid = next_stream_id_.fetch_add(1);
    active_upload_id_ = sid;
    cancel_upload_.store(false);
    upload_btn_->setEnabled(false);
    download_btn_->setEnabled(false);
    progress_bar_->setValue(0);
    status_lbl_->setText(QStringLiteral("正在上传: %1 (%2)").arg(fname, FormatBytes(total)));
    speed_lbl_->setText(QStringLiteral("0.0 MB/s"));
    xfer_clock_.restart();

    if (upload_thread_.joinable()) upload_thread_.join();
    viewer_->SendServiceString(SVC_FS, FS_PUT_START, sid, dst_path.toUtf8().toStdString());

    upload_thread_ = std::thread([this, sid, src_path, fname, total]() {
        QFile f(src_path);
        if (!f.open(QIODevice::ReadOnly)) {
            QMetaObject::invokeMethod(this, [this]() {
                active_upload_id_ = 0;
                upload_btn_->setEnabled(true);
                download_btn_->setEnabled(true);
                status_lbl_->setText(QStringLiteral("上传失败：无法打开本地文件"));
            }, Qt::QueuedConnection);
            return;
        }
        QByteArray buf;
        buf.resize(16384);
        quint64 sent = 0;
        qint64 last_ui_ms = 0;
        while (!cancel_upload_.load() && viewer_ && viewer_->IsRunning() && !f.atEnd()) {
            while (!cancel_upload_.load() && viewer_ && viewer_->ServiceInFlightCount() > 24) {
                std::this_thread::sleep_for(std::chrono::milliseconds(4));
            }
            qint64 got = f.read(buf.data(), buf.size());
            if (got <= 0) break;
            viewer_->SendServiceMessage(SVC_FS, FS_CHUNK, sid, BytesOf(buf).first(static_cast<size_t>(got)));
            sent += static_cast<quint64>(got);
            qint64 now_ms = xfer_clock_.elapsed();
            if (now_ms - last_ui_ms >= 80 || sent == total) {
                last_ui_ms = now_ms;
                int pct = total > 0 ? static_cast<int>((sent * 100ull) / total) : 100;
                double mbps = (now_ms > 0) ? (sent / (1024.0 * 1024.0)) / (now_ms / 1000.0) : 0.0;
                QMetaObject::invokeMethod(this, [this, pct, mbps, sent, total, fname]() {
                    progress_bar_->setValue(std::clamp(pct, 0, 100));
                    speed_lbl_->setText(QStringLiteral("%1 MB/s").arg(mbps, 0, 'f', 2));
                    status_lbl_->setText(QStringLiteral("正在上传 %1 (%2 / %3)")
                        .arg(fname, FormatBytes(sent), FormatBytes(total)));
                }, Qt::QueuedConnection);
            }
        }
        if (f.error() != QFileDevice::NoError) {
            QMetaObject::invokeMethod(this, [this, sid]() {
                FailTransfer(sid, QStringLiteral("读取本地文件时出错，远端的文件不完整"));
            }, Qt::QueuedConnection);
        }
        f.close();
        if (!cancel_upload_.load() && viewer_ && viewer_->IsRunning()) {
            viewer_->SendServiceString(SVC_FS, FS_DONE, sid, "ok");
        }
    });
}

void FileTransferDialog::StartDownload() {
    if (!viewer_ || !viewer_->IsRunning()) return;
    if (active_upload_id_ != 0 || active_dl_id_ != 0) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("当前已有正在进行的传输任务，请稍候。"));
        return;
    }
    int row = remote_table_->currentRow();
    if (row < 0 || row >= remote_items_.size()) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先在右侧选择一个远端文件。"));
        return;
    }
    const auto& it = remote_items_[row];
    if (it.is_dir) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("目前支持下载单个文件，请选择文件而非文件夹。"));
        return;
    }

    QString dst_local = QDir(local_path_).filePath(it.name);
    auto f = std::make_unique<QFile>(dst_local);
    if (!f->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, QStringLiteral("下载失败"), QStringLiteral("无法写入本地文件：%1").arg(dst_local));
        return;
    }

    uint32_t sid = next_stream_id_.fetch_add(1);
    active_dl_id_ = sid;
    dl_file_ = std::move(f);
    dl_total_bytes_ = it.size;
    dl_received_bytes_ = 0;
    dl_file_name_ = it.name;
    upload_btn_->setEnabled(false);
    download_btn_->setEnabled(false);
    progress_bar_->setValue(0);
    status_lbl_->setText(QStringLiteral("正在下载: %1").arg(it.name));
    speed_lbl_->setText(QStringLiteral("0.0 MB/s"));
    xfer_clock_.restart();

    QString remote_full = JoinRemotePath(remote_path_, it.name);
    viewer_->SendServiceString(SVC_FS, FS_GET_REQ, sid, remote_full.toUtf8().toStdString());
}

void FileTransferDialog::HandleServiceMessage(uint8_t op, uint32_t stream_id, const QByteArray& payload) {
    if (op == FS_LIST_RESP) {
        QJsonDocument doc = QJsonDocument::fromJson(payload);
        if (!doc.isObject()) return;
        QJsonObject obj = doc.object();
        remote_path_ = obj.value("path").toString();
        remote_path_edit_->setText(remote_path_);

        QStringList roots;
        for (const auto& rv : obj.value("roots").toArray()) roots << rv.toString();
        if (roots != remote_roots_) {
            remote_roots_ = roots;
            QSignalBlocker b(remote_root_combo_);
            remote_root_combo_->clear();
            for (const auto& r : remote_roots_) remote_root_combo_->addItem(r, r);
        }

        remote_items_.clear();
        for (const auto& iv : obj.value("items").toArray()) {
            QJsonObject io = iv.toObject();
            RemoteItem ri;
            ri.name = io.value("n").toString();
            ri.is_dir = io.value("d").toBool();
            ri.size = static_cast<quint64>(io.value("s").toDouble(0));
            ri.mtime = static_cast<qint64>(io.value("t").toDouble(0));
            remote_items_.push_back(ri);
        }
        PopulateRemoteTable();
        status_lbl_->setText(QStringLiteral("远端目录已加载：%1（共 %2 项）")
            .arg(remote_path_).arg(remote_items_.size()));
        return;
    }

    if (op == FS_GET_META && stream_id == active_dl_id_) {
        dl_total_bytes_ = payload.toULongLong();
        return;
    }

    if (op == FS_CHUNK && stream_id == active_dl_id_) {
        if (dl_file_ && dl_file_->isOpen()) {
            if (dl_file_->write(payload) != payload.size()) return FailTransfer(stream_id, QStringLiteral("无法写入本地文件，磁盘可能已满"));
            dl_received_bytes_ += static_cast<quint64>(payload.size());
            int pct = dl_total_bytes_ > 0 ? static_cast<int>((dl_received_bytes_ * 100ull) / dl_total_bytes_) : 100;
            qint64 ms = std::max<qint64>(1, xfer_clock_.elapsed());
            double mbps = (dl_received_bytes_ / (1024.0 * 1024.0)) / (ms / 1000.0);
            progress_bar_->setValue(std::clamp(pct, 0, 100));
            speed_lbl_->setText(QStringLiteral("%1 MB/s").arg(mbps, 0, 'f', 2));
            status_lbl_->setText(QStringLiteral("正在下载 %1 (%2 / %3)")
                .arg(dl_file_name_, FormatBytes(dl_received_bytes_), FormatBytes(dl_total_bytes_)));
        }
        return;
    }

    if (op == FS_DONE) {
        if (stream_id == active_dl_id_) {
            // A full disk may show only when the rest is written
            if (dl_file_ && !dl_file_->flush()) return FailTransfer(stream_id, QStringLiteral("无法写入本地文件，磁盘可能已满"));
            dl_file_.reset();
            active_dl_id_ = 0;
            upload_btn_->setEnabled(true);
            download_btn_->setEnabled(true);
            progress_bar_->setValue(100);
            status_lbl_->setText(QStringLiteral("✓ 下载完成：%1").arg(dl_file_name_));
            RefreshLocal(local_path_);
            return;
        }
        if (stream_id == active_upload_id_) {
            active_upload_id_ = 0;
            upload_btn_->setEnabled(true);
            download_btn_->setEnabled(true);
            progress_bar_->setValue(100);
            status_lbl_->setText(QStringLiteral("✓ 上传完成"));
            RefreshRemote(remote_path_);
            return;
        }
        // Other ops (mkdir / rename / delete)
        RefreshRemote(remote_path_);
        return;
    }

    if (op == FS_ERROR) FailTransfer(stream_id, QString::fromUtf8(payload));
}

void FileTransferDialog::FailTransfer(uint32_t stream_id, const QString& why) {
    if (stream_id == active_dl_id_) {
        dl_file_.reset();
        active_dl_id_ = 0;
    }
    if (stream_id == active_upload_id_) {
        cancel_upload_.store(true);
        active_upload_id_ = 0;
    }
    upload_btn_->setEnabled(true);
    download_btn_->setEnabled(true);
    status_lbl_->setText(QStringLiteral("操作失败: %1").arg(why));
}

// ============================================================================
// 2. RemoteTerminalDialog (ConPTY / macOS PTY)
// ============================================================================

TerminalViewEdit::TerminalViewEdit(QWidget* parent) : QPlainTextEdit(parent) {
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setPointSize(10);
#ifdef _WIN32
    mono.setFamily(QStringLiteral("Cascadia Mono, Consolas, Courier New"));
#else
    mono.setFamily(QStringLiteral("SF Mono, Menlo, Monaco"));
#endif
    setFont(mono);
    setMaximumBlockCount(4000);
    setUndoRedoEnabled(false);
    setWordWrapMode(QTextOption::WrapAnywhere);
    setStyleSheet(
        "QPlainTextEdit { background-color:#0F141F; color:#E2E8F0; border:none; "
        "padding:10px 12px; selection-background-color:#2B75F3; selection-color:#FFFFFF; }");
    cur_fmt_.setForeground(default_fg_);
    setCurrentCharFormat(cur_fmt_);
}

void TerminalViewEdit::ClearTerminal() {
    clear();
    cur_fmt_ = QTextCharFormat();
    cur_fmt_.setForeground(default_fg_);
    setCurrentCharFormat(cur_fmt_);
}

void TerminalViewEdit::ApplySgrParams(const QString& params) {
    QStringList parts = params.isEmpty() ? QStringList{QStringLiteral("0")} : params.split(';');
    for (int i = 0; i < parts.size(); ++i) {
        int code = parts[i].toInt();
        if (code == 0) {
            cur_fmt_ = QTextCharFormat();
            cur_fmt_.setForeground(default_fg_);
        } else if (code == 1) {
            cur_fmt_.setFontWeight(QFont::Bold);
        } else if (code == 22) {
            cur_fmt_.setFontWeight(QFont::Normal);
        } else if (code >= 30 && code <= 37) {
            cur_fmt_.setForeground(AnsiColorFromCode(code - 30, false));
        } else if (code == 39) {
            cur_fmt_.setForeground(default_fg_);
        } else if (code >= 90 && code <= 97) {
            cur_fmt_.setForeground(AnsiColorFromCode(code - 90, true));
        } else if (code == 38 && i + 2 < parts.size() && parts[i + 1].toInt() == 5) {
            // Basic 256-color fallback mapping
            int c = parts[i + 2].toInt();
            if (c < 16) cur_fmt_.setForeground(AnsiColorFromCode(c % 8, c >= 8));
            i += 2;
        }
    }
}

void TerminalViewEdit::HandleCsi(QChar final_ch, const QString& params) {
    if (final_ch == QLatin1Char('m')) {
        ApplySgrParams(params);
    } else if (final_ch == QLatin1Char('J')) {
        int mode = params.toInt();
        if (mode == 2 || mode == 3) {
            clear();
        }
    } else if (final_ch == QLatin1Char('K')) {
        // Erase to end of line
        QTextCursor cur = textCursor();
        cur.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        cur.removeSelectedText();
        setTextCursor(cur);
    } else if (final_ch == QLatin1Char('G')) {
        // Move cursor to column 1
        QTextCursor cur = textCursor();
        cur.movePosition(QTextCursor::StartOfBlock);
        setTextCursor(cur);
    }
}

void TerminalViewEdit::FeedOutput(const QByteArray& bytes) {
    if (bytes.isEmpty()) return;
    utf8_pending_.append(bytes);

    // Trim incomplete trailing UTF-8 sequence so CJK/emoji never garble across packet boundaries
    int valid_len = utf8_pending_.size();
    for (int back = 1; back <= 3 && back <= valid_len; ++back) {
        unsigned char b = static_cast<unsigned char>(utf8_pending_[valid_len - back]);
        if ((b & 0x80) == 0) break;
        if ((b & 0xC0) == 0xC0) {
            int expected = ((b & 0xE0) == 0xC0) ? 2 : ((b & 0xF0) == 0xE0) ? 3 : 4;
            if (back < expected) valid_len -= back;
            break;
        }
    }
    if (valid_len <= 0) return;

    QString text = QString::fromUtf8(utf8_pending_.constData(), valid_len);
    utf8_pending_.remove(0, valid_len);

    QTextCursor cur = textCursor();
    cur.movePosition(QTextCursor::End);
    QString chunk;
    auto flush_chunk = [&]() {
        if (!chunk.isEmpty()) {
            cur.setCharFormat(cur_fmt_);
            cur.insertText(chunk);
            chunk.clear();
        }
    };

    for (int i = 0; i < text.size(); ++i) {
        QChar ch = text[i];
        ushort u = ch.unicode();

        if (ansi_state_ == AnsiState::Normal) {
            if (u == 0x1B) {
                flush_chunk();
                ansi_state_ = AnsiState::Esc;
                esc_buf_.clear();
            } else if (u == '\r') {
                flush_chunk();
                // If followed by \n, treat as normal newline; otherwise rewind to start of current line
                if (i + 1 < text.size() && text[i + 1] == QLatin1Char('\n')) {
                    continue;
                }
                cur.movePosition(QTextCursor::StartOfBlock);
                cur.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
                cur.removeSelectedText();
            } else if (u == '\b') {
                flush_chunk();
                if (!cur.atBlockStart()) cur.deletePreviousChar();
            } else if (u == 0x07) {
                // BEL: ignore
            } else {
                chunk.append(ch);
            }
        } else if (ansi_state_ == AnsiState::Esc) {
            if (ch == QLatin1Char('[')) {
                ansi_state_ = AnsiState::Csi;
                esc_buf_.clear();
            } else if (ch == QLatin1Char(']')) {
                ansi_state_ = AnsiState::Osc;
                esc_buf_.clear();
            } else {
                ansi_state_ = AnsiState::Normal;
            }
        } else if (ansi_state_ == AnsiState::Csi) {
            if (u >= 0x40 && u <= 0x7E) {
                HandleCsi(ch, esc_buf_);
                cur = textCursor();
                ansi_state_ = AnsiState::Normal;
                esc_buf_.clear();
            } else {
                esc_buf_.append(ch);
            }
        } else if (ansi_state_ == AnsiState::Osc) {
            if (u == 0x07) {
                ansi_state_ = AnsiState::Normal;
                esc_buf_.clear();
            } else if (u == 0x1B && i + 1 < text.size() && text[i + 1] == QLatin1Char('\\')) {
                ++i;
                ansi_state_ = AnsiState::Normal;
                esc_buf_.clear();
            }
        }
    }
    flush_chunk();
    setTextCursor(cur);
    ensureCursorVisible();
}

void TerminalViewEdit::keyPressEvent(QKeyEvent* e) {
    // Allow Ctrl+Shift+C copy and Ctrl+Shift+V paste
    if ((e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) == (Qt::ControlModifier | Qt::ShiftModifier)) {
        if (e->key() == Qt::Key_C) {
            copy();
            return;
        }
        if (e->key() == Qt::Key_V) {
            QString clip = QApplication::clipboard()->text();
            if (!clip.isEmpty()) emit inputBytesReady(clip.toUtf8());
            return;
        }
    }

    QByteArray out;
    bool ctrl = (e->modifiers() & Qt::ControlModifier) != 0;
    if (ctrl && e->key() >= Qt::Key_A && e->key() <= Qt::Key_Z) {
        char c = static_cast<char>(e->key() - Qt::Key_A + 1);
        out.append(c);
    } else {
        switch (e->key()) {
        case Qt::Key_Return:
        case Qt::Key_Enter:     out = "\r"; break;
        case Qt::Key_Backspace: out = "\x7f"; break;
        case Qt::Key_Tab:       out = "\t"; break;
        case Qt::Key_Escape:    out = "\x1b"; break;
        case Qt::Key_Up:        out = "\x1b[A"; break;
        case Qt::Key_Down:      out = "\x1b[B"; break;
        case Qt::Key_Right:     out = "\x1b[C"; break;
        case Qt::Key_Left:      out = "\x1b[D"; break;
        case Qt::Key_Home:      out = "\x1b[H"; break;
        case Qt::Key_End:       out = "\x1b[F"; break;
        case Qt::Key_Delete:    out = "\x1b[3~"; break;
        case Qt::Key_PageUp:    out = "\x1b[5~"; break;
        case Qt::Key_PageDown:  out = "\x1b[6~"; break;
        default:
            if (!e->text().isEmpty()) out = e->text().toUtf8();
            break;
        }
    }
    if (!out.isEmpty()) {
        emit inputBytesReady(out);
    }
    e->accept();
}

void TerminalViewEdit::mousePressEvent(QMouseEvent* e) {
    if (e->button() == Qt::RightButton) {
        QString clip = QApplication::clipboard()->text();
        if (!clip.isEmpty()) emit inputBytesReady(clip.toUtf8());
        e->accept();
        return;
    }
    QPlainTextEdit::mousePressEvent(e);
}

void TerminalViewEdit::insertFromMimeData(const QMimeData* source) {
    if (source && source->hasText()) {
        emit inputBytesReady(source->text().toUtf8());
    }
}

void TerminalViewEdit::resizeEvent(QResizeEvent* e) {
    QPlainTextEdit::resizeEvent(e);
    EmitResizeIfChanged();
}

void TerminalViewEdit::EmitResizeIfChanged() {
    QFontMetrics fm(font());
    int cw = std::max(6, fm.horizontalAdvance(QLatin1Char('M')));
    int ch = std::max(12, fm.height());
    uint16_t cols = static_cast<uint16_t>(std::clamp((viewport()->width() - 20) / cw, 30, 260));
    uint16_t rows = static_cast<uint16_t>(std::clamp((viewport()->height() - 16) / ch, 10, 100));
    if (cols != last_cols_ || rows != last_rows_) {
        last_cols_ = cols;
        last_rows_ = rows;
        emit terminalResized(cols, rows);
    }
}

RemoteTerminalDialog::RemoteTerminalDialog(RemoteViewer* viewer, const QString& device_name, QWidget* parent)
    : QDialog(parent), viewer_(viewer)
{
    setWindowTitle(QStringLiteral("远程终端 · %1").arg(device_name));
    setWindowIcon(CreateAppIcon());
    resize(860, 540);
    setMinimumSize(620, 380);
    setStyleSheet("QDialog { background-color:#0F141F; }");

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Top dark toolbar
    auto* bar = new QFrame(this);
    bar->setFixedHeight(42);
    bar->setStyleSheet("QFrame { background:#182030; border-bottom:1px solid #263146; }");
    auto* bl = new QHBoxLayout(bar);
    bl->setContentsMargins(14, 0, 14, 0);
    bl->setSpacing(8);

    auto* title = new QLabel(QStringLiteral(">_ 远程终端 · %1").arg(device_name), bar);
    title->setStyleSheet("color:#F1F5F9; font-size:13px; font-weight:700; background:transparent;");
    bl->addWidget(title);

    state_lbl_ = new QLabel(QStringLiteral("● 连接中"), bar);
    state_lbl_->setStyleSheet("color:#4ADE80; font-size:12px; background:transparent;");
    bl->addWidget(state_lbl_);
    bl->addStretch(1);

    auto make_dark_btn = [bar](const QString& txt) {
        auto* b = new QPushButton(txt, bar);
        b->setCursor(Qt::PointingHandCursor);
        b->setStyleSheet(
            "QPushButton { background:#232E42; color:#E2E8F0; border:1px solid #334155; "
            "border-radius:6px; padding:4px 10px; font-size:12px; }"
            "QPushButton:hover { background:#2E3C56; border-color:#60A5FA; color:#FFFFFF; }");
        return b;
    };

    auto* paste_btn = make_dark_btn(QStringLiteral("粘贴"));
    connect(paste_btn, &QPushButton::clicked, this, [this]() {
        QString txt = QApplication::clipboard()->text();
        if (!txt.isEmpty() && viewer_ && session_open_) {
            viewer_->SendServiceString(SVC_TERM, TERM_DATA, term_id_, txt.toUtf8().toStdString());
        }
        term_edit_->setFocus();
    });
    bl->addWidget(paste_btn);

    auto* clear_btn = make_dark_btn(QStringLiteral("清屏"));
    connect(clear_btn, &QPushButton::clicked, this, [this]() {
        term_edit_->ClearTerminal();
        term_edit_->setFocus();
    });
    bl->addWidget(clear_btn);

    auto* reconn_btn = make_dark_btn(QStringLiteral("重连会话"));
    connect(reconn_btn, &QPushButton::clicked, this, [this]() {
        OpenShellSession();
        term_edit_->setFocus();
    });
    bl->addWidget(reconn_btn);

    root->addWidget(bar);

    term_edit_ = new TerminalViewEdit(this);
    connect(term_edit_, &TerminalViewEdit::inputBytesReady, this, [this](const QByteArray& b) {
        if (viewer_ && session_open_) {
            viewer_->SendServiceMessage(SVC_TERM, TERM_DATA, term_id_, BytesOf(b));
        }
    });
    connect(term_edit_, &TerminalViewEdit::terminalResized, this, [this](uint16_t cols, uint16_t rows) {
        if (viewer_ && session_open_) {
            viewer_->SendServiceMessage(SVC_TERM, TERM_RESIZE, term_id_, BytesOf(TermSizePayload{.cols = cols, .rows = rows}));
        }
    });
    root->addWidget(term_edit_, 1);

    ApplyNativeWindowChrome(this);
    QTimer::singleShot(120, this, &RemoteTerminalDialog::OpenShellSession);
}

RemoteTerminalDialog::~RemoteTerminalDialog() {
    if (viewer_ && session_open_) {
        viewer_->SendServiceString(SVC_TERM, TERM_CLOSE, term_id_, "");
        session_open_ = false;
    }
}

void RemoteTerminalDialog::closeEvent(QCloseEvent* event) {
    if (viewer_ && session_open_) {
        viewer_->SendServiceString(SVC_TERM, TERM_CLOSE, term_id_, "");
        session_open_ = false;
    }
    QDialog::closeEvent(event);
}

void RemoteTerminalDialog::OpenShellSession() {
    if (!viewer_ || !viewer_->IsRunning()) return;
    if (session_open_) {
        viewer_->SendServiceString(SVC_TERM, TERM_CLOSE, term_id_, "");
    }
    term_id_++;
    session_open_ = true;
    term_edit_->ClearTerminal();
    state_lbl_->setText(QStringLiteral("● 已连接"));
    state_lbl_->setStyleSheet("color:#4ADE80; font-size:12px; background:transparent;");
    viewer_->SendServiceMessage(SVC_TERM, TERM_OPEN, term_id_, BytesOf(TermSizePayload{.cols = 100, .rows = 30}));
    term_edit_->setFocus();
}

void RemoteTerminalDialog::HandleServiceMessage(uint8_t op, uint32_t stream_id, const QByteArray& payload) {
    if (stream_id != term_id_) return;
    if (op == TERM_DATA) {
        term_edit_->FeedOutput(payload);
    } else if (op == TERM_CLOSE) {
        session_open_ = false;
        state_lbl_->setText(QStringLiteral("● 会话已结束"));
        state_lbl_->setStyleSheet("color:#F87171; font-size:12px; background:transparent;");
        term_edit_->FeedOutput("\r\n[远端终端会话已关闭，可点击右上角「重连会话」重新打开]\r\n");
    }
}

// ============================================================================
// 3. PortMappingDialog (TCP Tunneling over SVC_TUNNEL)
// ============================================================================

PortMappingDialog::PortMappingDialog(RemoteViewer* viewer, const QString& target_id,
                                     const QString& device_name, QWidget* parent)
    : QDialog(parent), viewer_(viewer), target_id_(target_id)
{
    setWindowTitle(QStringLiteral("端口映射 · %1").arg(device_name));
    setWindowIcon(CreateAppIcon());
    resize(820, 500);
    setMinimumSize(680, 400);
    setStyleSheet("QDialog { background-color:#F6F8FC; }");

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(18, 16, 18, 16);
    root->setSpacing(12);

    auto* hdr = new QHBoxLayout();
    auto* title = new QLabel(QStringLiteral("TCP 端口映射 · 127.0.0.1 → %1").arg(device_name), this);
    title->setStyleSheet("color:#111827; font-size:16px; font-weight:700; background:transparent;");
    hdr->addWidget(title);
    hdr->addStretch(1);
    summary_lbl_ = new QLabel(QStringLiteral("支持将远端 Web/SSH/数据库端口安全映射至本机 localhost"), this);
    summary_lbl_->setStyleSheet("color:#6B7280; font-size:12px; background:transparent;");
    hdr->addWidget(summary_lbl_);
    root->addLayout(hdr);

    // Add rule form card
    auto* add_card = new QFrame(this);
    add_card->setProperty("class", "Card");
    auto* al = new QHBoxLayout(add_card);
    al->setContentsMargins(14, 12, 14, 12);
    al->setSpacing(8);

    name_edit_ = new QLineEdit(add_card);
    name_edit_->setPlaceholderText(QStringLiteral("规则名称 (如 Web/SSH)"));
    name_edit_->setFixedWidth(150);
    al->addWidget(name_edit_);

    al->addWidget(new QLabel(QStringLiteral("本地端口:"), add_card));
    local_port_spin_ = new QSpinBox(add_card);
    local_port_spin_->setRange(1024, 65535);
    local_port_spin_->setValue(8080);
    local_port_spin_->setFixedWidth(84);
    al->addWidget(local_port_spin_);

    al->addWidget(new QLabel(QStringLiteral("→ 远端:"), add_card));
    remote_host_edit_ = new QLineEdit(QStringLiteral("127.0.0.1"), add_card);
    remote_host_edit_->setFixedWidth(120);
    al->addWidget(remote_host_edit_);

    al->addWidget(new QLabel(QStringLiteral(":"), add_card));
    remote_port_spin_ = new QSpinBox(add_card);
    remote_port_spin_->setRange(1, 65535);
    remote_port_spin_->setValue(8080);
    remote_port_spin_->setFixedWidth(84);
    al->addWidget(remote_port_spin_);

    auto* add_btn = new QPushButton(QStringLiteral("+ 添加映射"), add_card);
    add_btn->setProperty("class", "PrimaryBtn");
    connect(add_btn, &QPushButton::clicked, this, [this]() {
        Rule r;
        r.name = name_edit_->text().trimmed();
        if (r.name.isEmpty()) r.name = QStringLiteral("映射 %1").arg(local_port_spin_->value());
        r.local_port = static_cast<quint16>(local_port_spin_->value());
        r.remote_host = remote_host_edit_->text().trimmed();
        if (r.remote_host.isEmpty()) r.remote_host = QStringLiteral("127.0.0.1");
        r.remote_port = static_cast<quint16>(remote_port_spin_->value());
        rules_.push_back(r);
        name_edit_->clear();
        SaveRules();
        RebuildTable();
        ToggleRule(rules_.size() - 1, true);
    });
    al->addWidget(add_btn);
    al->addStretch(1);
    root->addWidget(add_card);

    // Rules table
    table_ = new QTableWidget(0, 6, this);
    table_->setHorizontalHeaderLabels({
        QStringLiteral("名称"), QStringLiteral("本地监听"), QStringLiteral("远端目标"),
        QStringLiteral("状态"), QStringLiteral("连接 / 流量"), QStringLiteral("操作")
    });
    table_->setColumnWidth(0, 120);
    table_->setColumnWidth(1, 130);
    table_->setColumnWidth(2, 145);
    table_->setColumnWidth(3, 110);
    table_->setColumnWidth(4, 145);
    StyleTableWidget(table_);
    table_->verticalHeader()->setDefaultSectionSize(38);
    root->addWidget(table_, 1);

    ApplyNativeWindowChrome(this);
    LoadRules();
    RebuildTable();
}

PortMappingDialog::~PortMappingDialog() {
    StopAllRules();
}

void PortMappingDialog::closeEvent(QCloseEvent* event) {
    // Keep active port mappings running if hidden, or stop when closed cleanly
    StopAllRules();
    QDialog::closeEvent(event);
}

QString PortMappingDialog::FormatBytes(quint64 bytes) {
    return HumanSize(bytes);
}

void PortMappingDialog::LoadRules() {
    rules_.clear();
    QSettings s("OpenRemote", "PortMappings");
    QByteArray raw = s.value(QStringLiteral("rules_%1").arg(target_id_)).toByteArray();
    QJsonDocument doc = QJsonDocument::fromJson(raw);
    if (doc.isArray()) {
        for (const auto& v : doc.array()) {
            QJsonObject o = v.toObject();
            Rule r;
            r.name = o.value("name").toString();
            r.local_port = static_cast<quint16>(o.value("lp").toInt());
            r.remote_host = o.value("rh").toString("127.0.0.1");
            r.remote_port = static_cast<quint16>(o.value("rp").toInt());
            if (r.local_port > 0 && r.remote_port > 0) rules_.push_back(r);
        }
    }
}

void PortMappingDialog::SaveRules() {
    QJsonArray arr;
    for (const auto& r : rules_) {
        QJsonObject o;
        o["name"] = r.name;
        o["lp"] = static_cast<int>(r.local_port);
        o["rh"] = r.remote_host;
        o["rp"] = static_cast<int>(r.remote_port);
        arr.append(o);
    }
    QSettings s("OpenRemote", "PortMappings");
    s.setValue(QStringLiteral("rules_%1").arg(target_id_), QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

void PortMappingDialog::RebuildTable() {
    table_->setRowCount(rules_.size());
    for (int i = 0; i < rules_.size(); ++i) {
        const auto& r = rules_[i];
        table_->setItem(i, 0, new QTableWidgetItem(r.name));
        table_->setItem(i, 1, new QTableWidgetItem(QStringLiteral("127.0.0.1:%1").arg(r.local_port)));
        table_->setItem(i, 2, new QTableWidgetItem(QStringLiteral("%1:%2").arg(r.remote_host).arg(r.remote_port)));

        QString st = r.active
            ? QStringLiteral("● 监听中")
            : (r.error_text.isEmpty() ? QStringLiteral("○ 已停止") : QStringLiteral("✕ %1").arg(r.error_text));
        auto* st_item = new QTableWidgetItem(st);
        st_item->setForeground(r.active ? QColor(0x16, 0xA3, 0x4A)
                                        : (r.error_text.isEmpty() ? QColor(0x6B, 0x72, 0x80) : QColor(0xDC, 0x26, 0x26)));
        table_->setItem(i, 3, st_item);

        table_->setItem(i, 4, new QTableWidgetItem(
            QStringLiteral("%1 连接 · ↑%2 ↓%3").arg(r.active_conns).arg(FormatBytes(r.tx_bytes), FormatBytes(r.rx_bytes))));

        auto* act_w = new QWidget(table_);
        act_w->setStyleSheet("background:transparent;");
        auto* al = new QHBoxLayout(act_w);
        al->setContentsMargins(4, 2, 4, 2);
        al->setSpacing(6);

        auto* tog = new QPushButton(r.active ? QStringLiteral("停止") : QStringLiteral("启动"), act_w);
        tog->setProperty("class", r.active ? "SecondaryBtn" : "PrimaryBtn");
        connect(tog, &QPushButton::clicked, this, [this, i]() {
            if (i < rules_.size()) ToggleRule(i, !rules_[i].active);
        });
        al->addWidget(tog);

        auto* del = new QPushButton(QStringLiteral("删除"), act_w);
        del->setProperty("class", "DangerBtn");
        connect(del, &QPushButton::clicked, this, [this, i]() { RemoveRule(i); });
        al->addWidget(del);
        al->addStretch(1);
        table_->setCellWidget(i, 5, act_w);
    }
}

void PortMappingDialog::RefreshTableStats() {
    for (int i = 0; i < rules_.size() && i < table_->rowCount(); ++i) {
        const auto& r = rules_[i];
        if (auto* it = table_->item(i, 4)) {
            it->setText(QStringLiteral("%1 连接 · ↑%2 ↓%3")
                .arg(r.active_conns).arg(FormatBytes(r.tx_bytes), FormatBytes(r.rx_bytes)));
        }
    }
}

void PortMappingDialog::ToggleRule(int idx, bool enable) {
    if (idx < 0 || idx >= rules_.size()) return;
    auto& r = rules_[idx];
    if (enable) {
        if (r.active) return;
        auto* srv = new QTcpServer(this);
        if (!srv->listen(QHostAddress::LocalHost, r.local_port)) {
            r.error_text = srv->errorString();
            srv->deleteLater();
            RebuildTable();
            return;
        }
        r.error_text.clear();
        r.server = srv;
        r.active = true;
        connect(srv, &QTcpServer::newConnection, this, [this, srv]() {
            int cur_idx = -1;
            for (int k = 0; k < rules_.size(); ++k) {
                if (rules_[k].server == srv) { cur_idx = k; break; }
            }
            while (srv->hasPendingConnections()) {
                QTcpSocket* s = srv->nextPendingConnection();
                if (cur_idx >= 0) OnNewLocalConnection(cur_idx, s);
                else s->deleteLater();
            }
        });
    } else {
        if (r.server) {
            r.server->close();
            r.server->deleteLater();
            r.server = nullptr;
        }
        r.active = false;
        QList<uint32_t> to_close;
        for (auto it = conns_.begin(); it != conns_.end(); ++it) {
            if (it.value().rule_index == idx) to_close.push_back(it.key());
        }
        for (uint32_t sid : to_close) CloseConnection(sid, true);
    }
    RebuildTable();
}

void PortMappingDialog::RemoveRule(int idx) {
    if (idx < 0 || idx >= rules_.size()) return;
    ToggleRule(idx, false);
    rules_.removeAt(idx);
    // Adjust rule indices on remaining active connections
    for (auto it = conns_.begin(); it != conns_.end(); ++it) {
        if (it.value().rule_index > idx) it.value().rule_index--;
    }
    SaveRules();
    RebuildTable();
}

void PortMappingDialog::StopAllRules() {
    for (int i = 0; i < rules_.size(); ++i) {
        if (rules_[i].server) {
            rules_[i].server->close();
            rules_[i].server->deleteLater();
            rules_[i].server = nullptr;
        }
        rules_[i].active = false;
    }
    QList<uint32_t> keys = conns_.keys();
    for (uint32_t sid : keys) CloseConnection(sid, true);
}

void PortMappingDialog::OnNewLocalConnection(int rule_idx, QTcpSocket* sock) {
    if (!viewer_ || !viewer_->IsRunning() || rule_idx < 0 || rule_idx >= rules_.size()) {
        sock->close();
        sock->deleteLater();
        return;
    }
    uint32_t sid = next_conn_id_++;
    ConnState cs;
    cs.rule_index = rule_idx;
    cs.sock = sock;
    conns_.insert(sid, cs);
    rules_[rule_idx].active_conns++;
    RefreshTableStats();

    connect(sock, &QTcpSocket::readyRead, this, [this, sid]() {
        auto it = conns_.find(sid);
        if (it == conns_.end() || !it->sock) return;
        QByteArray data = it->sock->readAll();
        if (data.isEmpty()) return;
        if (!it->remote_ready) {
            it->pending_tx.append(data);
        } else if (viewer_ && viewer_->IsRunning()) {
            viewer_->SendServiceMessage(SVC_TUNNEL, TUN_DATA, sid, BytesOf(data));
            if (it->rule_index >= 0 && it->rule_index < rules_.size()) {
                rules_[it->rule_index].tx_bytes += static_cast<quint64>(data.size());
                RefreshTableStats();
            }
        }
    });
    connect(sock, &QTcpSocket::disconnected, this, [this, sid]() {
        CloseConnection(sid, true);
    });

    QString target = QStringLiteral("%1:%2").arg(rules_[rule_idx].remote_host).arg(rules_[rule_idx].remote_port);
    viewer_->SendServiceString(SVC_TUNNEL, TUN_OPEN, sid, target.toUtf8().toStdString());
}

void PortMappingDialog::CloseConnection(uint32_t stream_id, bool notify_remote) {
    auto it = conns_.find(stream_id);
    if (it == conns_.end()) return;
    int ridx = it->rule_index;
    QTcpSocket* sock = it->sock;
    conns_.erase(it);

    if (ridx >= 0 && ridx < rules_.size()) {
        rules_[ridx].active_conns = std::max(0, rules_[ridx].active_conns - 1);
        RefreshTableStats();
    }
    if (sock) {
        sock->disconnect(this);
        sock->close();
        sock->deleteLater();
    }
    if (notify_remote && viewer_ && viewer_->IsRunning()) {
        viewer_->SendServiceString(SVC_TUNNEL, TUN_CLOSE, stream_id, "");
    }
}

void PortMappingDialog::HandleServiceMessage(uint8_t op, uint32_t stream_id, const QByteArray& payload) {
    auto it = conns_.find(stream_id);
    if (it == conns_.end()) return;

    if (op == TUN_OPEN_ACK) {
        if (payload.startsWith("1")) {
            it->remote_ready = true;
            if (!it->pending_tx.isEmpty() && viewer_ && viewer_->IsRunning()) {
                QByteArray tx = it->pending_tx;
                it->pending_tx.clear();
                viewer_->SendServiceMessage(SVC_TUNNEL, TUN_DATA, stream_id, BytesOf(tx));
                if (it->rule_index >= 0 && it->rule_index < rules_.size()) {
                    rules_[it->rule_index].tx_bytes += static_cast<quint64>(tx.size());
                    RefreshTableStats();
                }
            }
        } else {
            CloseConnection(stream_id, false);
        }
        return;
    }

    if (op == TUN_DATA) {
        if (it->sock) {
            it->sock->write(payload);
            if (it->rule_index >= 0 && it->rule_index < rules_.size()) {
                rules_[it->rule_index].rx_bytes += static_cast<quint64>(payload.size());
                RefreshTableStats();
            }
        }
        return;
    }

    if (op == TUN_CLOSE) {
        CloseConnection(stream_id, false);
    }
}

} // namespace openremote
