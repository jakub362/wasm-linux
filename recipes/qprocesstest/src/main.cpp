// QProcess on Wasm Linux (no fork()): start(), a child process modifier
// (what KPtyProcess and KProcessRunner use) and startDetached().
#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QProcess>
#include <csignal>
#include <cstdlib>
#include <unistd.h>

static void onAbort(int)
{
    static const char msg[] = "qprocesstest: SIGABRT\n";
    ::write(2, msg, sizeof msg - 1);
    if (::getenv("QPT_TRAP"))
        __builtin_trap(); // Wasm stack trace in the runtime log (WL_KEEP_NAMES=1)
    ::_exit(99);
}

int main(int argc, char **argv)
{
    ::signal(SIGABRT, onAbort);
    QCoreApplication app(argc, argv);

    QProcess p;
    p.start(QStringLiteral("/bin/echo"), {QStringLiteral("plain start ok")});
    qInfo() << "1 start:" << p.waitForStarted(20000) << p.error() << "pid" << p.processId();
    ::sleep(2);
    qInfo() << "1 after sleep, state" << p.state();
    qInfo() << "1 finished:" << p.waitForFinished(20000);
    qInfo() << "1 output:" << p.readAllStandardOutput().trimmed() << "exit" << p.exitCode();

    QProcess m;
    m.setChildProcessModifier([] { ::setsid(); });
    m.start(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), QStringLiteral("echo modifier ok")});
    qInfo() << "2 modifier start:" << m.waitForStarted(20000) << m.error();
    m.waitForFinished(20000);
    qInfo() << "2 output:" << m.readAllStandardOutput().trimmed() << "exit" << m.exitCode();

    qint64 pid = 0;
    const bool d = QProcess::startDetached(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), QStringLiteral("echo detached ok > /tmp/qprocesstest.txt")},
                                           QString(), &pid);
    qInfo() << "3 startDetached:" << d << pid;
    ::sleep(3);
    QFile f(QStringLiteral("/tmp/qprocesstest.txt"));
    qInfo() << "3 output:" << (f.open(QIODevice::ReadOnly) ? f.readAll().trimmed() : QByteArray("(no file)"));
    qInfo() << "done";
    return 0;
}
