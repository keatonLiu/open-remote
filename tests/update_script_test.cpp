// Runs the scripts of the updater for real, in a folder with a name that is hard to get right
//   update_script_test
//   update_script_test --write <pid> <msi> <exe> <log> <script>     (for tests/msi_test.ps1)
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>

#include <cstdio>

#include "update_script.h"

using namespace openremote;

static int failed = 0;
static void Check(const char* what, bool ok) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    fflush(stdout);
    if (!ok) ++failed;
}

static bool Put(const QString& path, const QByteArray& text) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(text) == text.size();
}

static QByteArray Get(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

static void Run(const QStringList& args) {
    QProcess p;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove(QStringLiteral("PSModulePath")); // as in the program
    p.setProcessEnvironment(env);
    p.start(QStringLiteral("powershell.exe"), QStringList{"-NoProfile", "-ExecutionPolicy", "Bypass"} + args);
    p.waitForFinished(60000);
    const QByteArray out = p.readAllStandardOutput() + p.readAllStandardError();
    if (!out.trimmed().isEmpty()) printf("      %s\n", out.trimmed().constData());
}

static bool Appears(const QString& file) {
    QElapsedTimer t;
    for (t.start(); t.elapsed() < 10000; QThread::msleep(50)) if (QFile::exists(file)) return true;
    return false;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const QStringList a = app.arguments();
    if (a.size() == 7 && a[1] == "--write") return UpdateScript::Write(a[6], UpdateScript::ForInstaller(a[2].toLongLong(), a[3], a[4], a[5])) ? 0 : 1;

    QTemporaryDir tmp;
    const QString root = tmp.path() + QStringLiteral("/小明's [电脑] $x"), dir = root + "/app", stage = root + "/stage", zip = root + "/new.zip", ps = root + "/run.ps1";
    // Stands in for the program: notes that and where it was started
    const QString exe = dir + "/start.cmd", mark = dir + "/started.txt";
    const QByteArray program = "@cd > started.txt\r\n@exit\r\n";
    Put(exe, "old");
    Put(dir + "/kept.txt", "mine");
    Put(dir + "/platforms/a.txt", "old");
    Put(root + "/new/start.cmd", program);
    Put(root + "/new/platforms/a.txt", "new");
    Put(root + "/new/added/b.txt", "new");
    const auto quoted = [](QString s) { return "'" + QDir::toNativeSeparators(s).replace("'", "''") + "'"; };
    Run({"-Command", QStringLiteral("Get-ChildItem -LiteralPath %1 | Compress-Archive -DestinationPath %2").arg(quoted(root + "/new"), quoted(root + "/plain.zip"))});
    if (!QFile::exists(root + "/plain.zip")) { // Compress-Archive does not take every name itself
        Run({"-Command", QStringLiteral("Add-Type -A System.IO.Compression.FileSystem; [IO.Compression.ZipFile]::CreateFromDirectory(%1, %2)").arg(quoted(root + "/new"), quoted(root + "/plain.zip"))});
    }
    QFile::rename(root + "/plain.zip", zip);
    Check("made an archive to update from", QFile::exists(zip));

    Check("wrote the script", UpdateScript::Write(ps, UpdateScript::ForArchive(4294967000, zip, stage, exe)));
    Run({"-File", ps});
    Check("archive: files replaced and added", Get(exe) == program && Get(dir + "/platforms/a.txt") == "new" && Get(dir + "/added/b.txt") == "new");
    Check("archive: others kept", Get(dir + "/kept.txt") == "mine");
    Check("archive: started again, in its folder", Appears(mark) && QString::fromLocal8Bit(Get(mark)).contains("app"));
    Check("archive: nothing left over", !QFile::exists(stage));

    QThread::msleep(300);
    QFile::remove(mark);
    UpdateScript::Write(ps, UpdateScript::ForInstaller(4294967000, root + "/missing.msi", exe, root + "/install.log"));
    Run({"-File", ps});
    Check("installer: the program is started even if it fails", Appears(mark));
    QThread::msleep(300);

    Check("a copy somewhere else is no installed one", !IsInstalledCopy(exe));
    printf(failed ? "%d failed\n" : "all ok\n", failed);
    return failed ? 1 : 0;
}
