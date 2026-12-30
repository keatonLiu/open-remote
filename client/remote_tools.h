#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>

#include <QByteArray>
#include <QComboBox>
#include <QDialog>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTextCharFormat>

#include "protocol.h"
#include "remote_viewer.h"

namespace openremote {

// ============================================================================
// 1. Dual-Pane Local <-> Remote File Transfer Dialog (SVC_FS)
// ============================================================================
class FileTransferDialog : public QDialog {
    Q_OBJECT
public:
    FileTransferDialog(RemoteViewer* viewer, const QString& device_name, QWidget* parent = nullptr);
    ~FileTransferDialog() override;

    void HandleServiceMessage(uint8_t op, uint32_t stream_id, const QByteArray& payload);
    void RefreshRemote(const QString& path = {});

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    struct RemoteItem {
        QString name;
        bool is_dir = false;
        quint64 size = 0;
        qint64 mtime = 0;
    };

    void RefreshLocal(const QString& path = {});
    void PopulateLocalTable();
    void PopulateRemoteTable();
    void StartUpload();
    void FailTransfer(uint32_t stream_id, const QString& why);
    void StartDownload();
    void CreateLocalFolder();
    void CreateRemoteFolder();
    void DeleteRemoteSelected();
    void RenameRemoteSelected();
    QString JoinRemotePath(const QString& base, const QString& name) const;
    QString ParentRemotePath(const QString& path) const;
    static QString FormatBytes(quint64 bytes);

    RemoteViewer* viewer_ = nullptr;
    QString local_path_;
    QString remote_path_;
    QStringList remote_roots_;
    QList<RemoteItem> remote_items_;

    // Local pane
    QComboBox* local_root_combo_ = nullptr;
    QLineEdit* local_path_edit_ = nullptr;
    QTableWidget* local_table_ = nullptr;

    // Remote pane
    QComboBox* remote_root_combo_ = nullptr;
    QLineEdit* remote_path_edit_ = nullptr;
    QTableWidget* remote_table_ = nullptr;

    // Center transfer actions & bottom status bar
    QPushButton* upload_btn_ = nullptr;
    QPushButton* download_btn_ = nullptr;
    QLabel* status_lbl_ = nullptr;
    QProgressBar* progress_bar_ = nullptr;
    QLabel* speed_lbl_ = nullptr;

    // Transfer state
    std::atomic<uint32_t> next_stream_id_{100};
    std::atomic<bool> cancel_upload_{false};
    std::thread upload_thread_;
    uint32_t active_upload_id_ = 0;

    uint32_t active_dl_id_ = 0;
    std::unique_ptr<QFile> dl_file_;
    quint64 dl_total_bytes_ = 0;
    quint64 dl_received_bytes_ = 0;
    QString dl_file_name_;
    QElapsedTimer xfer_clock_;
};

// ============================================================================
// 2. Interactive Remote PTY Terminal Dialog (SVC_TERM)
// ============================================================================
class TerminalViewEdit : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit TerminalViewEdit(QWidget* parent = nullptr);

    void FeedOutput(const QByteArray& bytes);
    void ClearTerminal();

signals:
    void inputBytesReady(const QByteArray& bytes);
    void terminalResized(uint16_t cols, uint16_t rows);

protected:
    void keyPressEvent(QKeyEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void insertFromMimeData(const QMimeData* source) override;

private:
    enum class AnsiState { Normal, Esc, Csi, Osc };

    void ApplySgrParams(const QString& params);
    void HandleCsi(QChar final_ch, const QString& params);
    void EmitResizeIfChanged();

    AnsiState ansi_state_ = AnsiState::Normal;
    QString esc_buf_;
    QByteArray utf8_pending_;
    QTextCharFormat cur_fmt_;
    QColor default_fg_{0xE2, 0xE8, 0xF0};
    uint16_t last_cols_ = 0;
    uint16_t last_rows_ = 0;
};

class RemoteTerminalDialog : public QDialog {
    Q_OBJECT
public:
    RemoteTerminalDialog(RemoteViewer* viewer, const QString& device_name, QWidget* parent = nullptr);
    ~RemoteTerminalDialog() override;

    void HandleServiceMessage(uint8_t op, uint32_t stream_id, const QByteArray& payload);
    void OpenShellSession();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    RemoteViewer* viewer_ = nullptr;
    uint32_t term_id_ = 1;
    bool session_open_ = false;
    TerminalViewEdit* term_edit_ = nullptr;
    QLabel* state_lbl_ = nullptr;
};

// ============================================================================
// 3. Multiplexed TCP Port Mapping Dialog (SVC_TUNNEL)
// ============================================================================
class PortMappingDialog : public QDialog {
    Q_OBJECT
public:
    PortMappingDialog(RemoteViewer* viewer, const QString& target_id,
                      const QString& device_name, QWidget* parent = nullptr);
    ~PortMappingDialog() override;

    void HandleServiceMessage(uint8_t op, uint32_t stream_id, const QByteArray& payload);

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    struct Rule {
        QString name;
        quint16 local_port = 0;
        QString remote_host = QStringLiteral("127.0.0.1");
        quint16 remote_port = 0;
        bool active = false;
        QTcpServer* server = nullptr;
        int active_conns = 0;
        quint64 tx_bytes = 0;
        quint64 rx_bytes = 0;
        QString error_text;
    };

    struct ConnState {
        int rule_index = -1;
        QTcpSocket* sock = nullptr;
        bool remote_ready = false;
        QByteArray pending_tx;
    };

    void LoadRules();
    void SaveRules();
    void RebuildTable();
    void RefreshTableStats();
    void ToggleRule(int idx, bool enable);
    void RemoveRule(int idx);
    void StopAllRules();
    void OnNewLocalConnection(int rule_idx, QTcpSocket* sock);
    void CloseConnection(uint32_t stream_id, bool notify_remote);
    static QString FormatBytes(quint64 bytes);

    RemoteViewer* viewer_ = nullptr;
    QString target_id_;
    QList<Rule> rules_;
    QHash<uint32_t, ConnState> conns_;
    uint32_t next_conn_id_ = 1000;

    QLineEdit* name_edit_ = nullptr;
    QSpinBox* local_port_spin_ = nullptr;
    QLineEdit* remote_host_edit_ = nullptr;
    QSpinBox* remote_port_spin_ = nullptr;
    QTableWidget* table_ = nullptr;
    QLabel* summary_lbl_ = nullptr;
};

} // namespace openremote
