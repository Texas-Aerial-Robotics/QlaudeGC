#pragma once

#include <QtCore/QString>
#include <QtCore/QStringList>

/// ssh helpers shared by the ROS bag recorder and the vehicle health monitor: the Windows OpenSSH client,
/// key auth only (BatchMode, never a password prompt), new host keys accepted, and scripts sent as `bash -s`.
namespace TarSsh {

/// Windows OpenSSH ssh.exe when present (uses %USERPROFILE%\.ssh), else ssh on PATH.
QString sshProgram();
/// Same for scp.
QString scpProgram();
/// Single-quotes a value for a POSIX shell.
QString quote(const QString &value);
/// Options + optional "-i key" + host + "bash -s": the script is then written to the process's stdin.
QStringList bashArguments(const QString &host, const QString &sshKey);
/// Reads a script from the resources with CRLF line endings removed (bash would read the \r).
QString readScript(const QString &resource);

} // namespace TarSsh
