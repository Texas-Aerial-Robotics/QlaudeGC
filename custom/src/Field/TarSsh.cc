#include "TarSsh.h"

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QStandardPaths>

namespace TarSsh {

namespace {

QString windowsOpenSsh(const QString &exe, const QString &fallback)
{
#ifdef Q_OS_WIN
    // Prefer the Windows OpenSSH client over any ssh found first on PATH (e.g. Git's).
    const QString system = QStringLiteral("C:/Windows/System32/OpenSSH/") + exe;
    if (QFileInfo::exists(system)) {
        return system;
    }
#else
    Q_UNUSED(exe)
#endif
    const QString found = QStandardPaths::findExecutable(fallback);
    return found.isEmpty() ? fallback : found;
}

} // namespace

QString sshProgram()
{
    return windowsOpenSsh(QStringLiteral("ssh.exe"), QStringLiteral("ssh"));
}

QString scpProgram()
{
    return windowsOpenSsh(QStringLiteral("scp.exe"), QStringLiteral("scp"));
}

QString quote(const QString &value)
{
    QString quoted = value;
    quoted.replace(QLatin1Char('\''), QStringLiteral("'\''"));
    return QLatin1Char('\'') + quoted + QLatin1Char('\'');
}

QStringList bashArguments(const QString &host, const QString &sshKey)
{
    QStringList args{
        QStringLiteral("-o"), QStringLiteral("BatchMode=yes"),
        QStringLiteral("-o"), QStringLiteral("ConnectTimeout=8"),
        QStringLiteral("-o"), QStringLiteral("StrictHostKeyChecking=accept-new"),
        QStringLiteral("-o"), QStringLiteral("ServerAliveInterval=5"),
        QStringLiteral("-o"), QStringLiteral("ServerAliveCountMax=3"),
    };
    if (!sshKey.isEmpty()) {
        args << QStringLiteral("-i") << sshKey;
    }
    args << host << QStringLiteral("bash -s");
    return args;
}

QString readScript(const QString &resource)
{
    QFile file(resource);
    QString body;
    if (file.open(QIODevice::ReadOnly)) {
        body = QString::fromUtf8(file.readAll());
    }
    body.remove(QLatin1Char('\r'));
    return body;
}

} // namespace TarSsh
