#pragma once

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QString>

namespace openremote {

// Set by the installer (windows/OpenRemote.wxs). A copy that was only unpacked somewhere is updated in place instead.
inline bool IsInstalledCopy(const QString& exe) {
    const QString dir = QSettings(QStringLiteral("HKEY_CURRENT_USER\\Software\\OpenRemote\\Installer"), QSettings::NativeFormat)
                            .value(QStringLiteral("InstallDir")).toString();
    return !dir.isEmpty() && QDir::cleanPath(QDir::fromNativeSeparators(dir)).compare(QFileInfo(exe).absolutePath(), Qt::CaseInsensitive) == 0;
}

// PowerShell that puts a downloaded version in place once process `pid` is gone, and starts the program again in any case:
// nobody may be there to do it.
class UpdateScript {
public:
    static QString ForInstaller(qint64 pid, const QString& msi, const QString& exe, const QString& log) {
        return Begin(pid) +
               QStringLiteral("$p = Start-Process msiexec.exe -PassThru -ArgumentList %1\n"
                              "$p.WaitForExit()\n")
                   .arg(Quoted(QStringLiteral("/i \"%1\" /qb!- /norestart NOSTART=1 /l*v \"%2\"").arg(Native(msi), Native(log)))) +
               Start(exe);
    }

    static QString ForArchive(qint64 pid, const QString& zip, const QString& stage, const QString& exe) {
        const QString at = Quoted(Native(stage));
        return Begin(pid) +
               QStringLiteral("Start-Sleep -Milliseconds 600\n") +
               QStringLiteral("Remove-Item -Recurse -Force -LiteralPath %1\n").arg(at) +
               QStringLiteral("Expand-Archive -LiteralPath %1 -DestinationPath %2 -Force\n").arg(Quoted(Native(zip)), at) +
               QStringLiteral("Get-ChildItem -LiteralPath %1 | Copy-Item -Destination %2 -Recurse -Force\n").arg(at, Quoted(Native(QFileInfo(exe).absolutePath()))) +
               Start(exe) +
               QStringLiteral("Remove-Item -Recurse -Force -LiteralPath %1\n").arg(at);
    }

    static bool Write(const QString& path, const QString& script) {
        QFile f(path);
        // Windows PowerShell takes a file without this mark for the local code page, and paths often have a Chinese name
        return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(QByteArray("\xEF\xBB\xBF") + script.toUtf8()) > 3;
    }

private:
    static QString Native(const QString& path) { return QDir::toNativeSeparators(path); }
    static QString Quoted(QString s) { return QStringLiteral("'") + s.replace(QLatin1Char('\''), QStringLiteral("''")) + QStringLiteral("'"); }
    static QString Begin(qint64 pid) {
        return QStringLiteral("$ErrorActionPreference = 'SilentlyContinue'\nWait-Process -Id %1 -Timeout 20\n").arg(pid);
    }
    static QString Start(const QString& exe) { // Start-Process would take [ ] in the folder for a pattern
        return QStringLiteral("$i = New-Object Diagnostics.ProcessStartInfo %1\n$i.WorkingDirectory = %2\n[void][Diagnostics.Process]::Start($i)\n").arg(Quoted(Native(exe)), Quoted(Native(QFileInfo(exe).absolutePath())));
    }
};

} // namespace openremote
