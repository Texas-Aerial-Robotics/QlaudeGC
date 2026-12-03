#include "TarHealthMonitor.h"

#include <QtCore/QDateTime>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QProcess>
#include <QtCore/QSettings>
#include <QtCore/QTime>
#include <QtNetwork/QTcpSocket>

#include "QGCLoggingCategory.h"
#include "TarRosbagRecorder.h"
#include "TarSsh.h"

QGC_LOGGING_CATEGORY(TarHealthLog, "Custom.TarHealth")

using namespace TarHealthLogic;

namespace {

constexpr const char *kSettingsGroup = "TarHealth";
constexpr const char *kShellResource = ":/tar/health/health_monitor.sh";
constexpr const char *kPythonResource = ":/tar/health/health_monitor.py";
constexpr const char *kPythonMarker = "@QGC_HEALTH_MONITOR_PY@";
constexpr const char *kSlamRestartResource = ":/tar/health/slam_restart.sh";
constexpr int kSlamRestartTimeoutMs = 70000;
constexpr quint16 kSshPort = 22;

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

QString levelProblem(const QString &what, const Verdict &v)
{
    return QStringLiteral("%1: %2").arg(what, v.text);
}

double number(const QJsonValue &value, double fallback = -1)
{
    return value.isDouble() ? value.toDouble() : fallback;
}

} // namespace

TarHealthMonitor::Defaults TarHealthMonitor::defaults(const QString &vehicleId)
{
    if (vehicleId == QLatin1String("ugv")) {
        // Rover (rates measured on 2026-ravc-rover-jetson, domain 2): Livox lidar + IMU -> FAST-LIO (/Odometry)
        // -> PX4 bridge (/fmu/in/vehicle_visual_odometry), PX4 status back over uXRCE, lidar map and Nav2 costmap.
        // FAST-LIO's registered clouds are left out (large); anything else shows up under "Discovered topics".
        return {QStringLiteral("# <topic> <expected Hz> [tolerance %] [info] [presence]\n"
                               "/livox/lidar 10 30\n"
                               "/livox/imu 200 20\n"
                               "/Odometry 10 30\n"
                               "/fmu/in/vehicle_visual_odometry 10 30\n"
                               "/fmu/out/vehicle_status_v1 2 50\n"
                               "/field/grid 2 50\n"
                               "/ugv/global_costmap/costmap 1 50\n"
                               "/dice_coords 0 0 info\n"),
                QStringLiteral("livox fastlio px4bridge uxrce_agent lidar-map lidar-watchdog tar-link nfc-reader "
                               "mavlink-router"),
                true};
    }
    // Drone (raytheon-2027-drone CLAUDE.md). /fmu/out/vehicle_status and vehicle_local_position do not decode
    // with this px4_msgs, so they are not used. /dice_coords only publishes above 1 m: informational.
    return {QStringLiteral("# <topic> <expected Hz> [tolerance %] [info] [presence]\n"
                           "/unilidar/cloud 4 40\n"
                           "/unilidar/imu 250 20\n"
                           "/l2c/imu 250 20\n"
                           "/aft_mapped_to_init 84 30\n"
                           "/fmu/in/vehicle_visual_odometry 26 30\n"
                           "/fmu/out/vehicle_odometry 80 30\n"
                           "/fmu/out/sensor_combined 80 30\n"
                           "/fmu/out/vehicle_attitude 80 30\n"
                           "/fmu/out/vehicle_control_mode 2 50\n"
                           "/yolo/detections 20 50\n"
                           "/dice_coords 0 0 info\n"),
            QStringLiteral("unilidar l2-imu-corrector point-lio pointlio-px4-bridge slam-reset slam-watchdog uxrce_agent "
                           "camera-relay yolo-stream dice-coords dice-bridge mavlink-router"),
            false};
}

TarHealthMonitor::TarHealthMonitor(const TarFieldVehicle &vehicle, TarFieldNetwork *network, TarRosbagRecorder *recorder,
                                   QObject *parent)
    : QObject(parent)
    , _vehicle(vehicle)
    , _network(network)
    , _recorder(recorder)
{
    const Defaults d = defaults(_vehicle.id);
    QSettings settings;
    _enabled = settings.value(_settingsKey("enabled"), true).toBool();
    _topicsText = settings.value(_settingsKey("topics"), d.topics).toString();
    _servicesText = settings.value(_settingsKey("services"), d.services).toString();
    _measureDiscovered = settings.value(_settingsKey("measureDiscovered"), d.measureDiscovered).toBool();
    _specs = parseTopicSpecs(_topicsText, &_topicsErrors);
    _lastHost = host();
    _pingVerdict = classifyPing(false, 0, -1, false);

    if (_network) {
        (void) connect(_network, &TarFieldNetwork::changed, this, &TarHealthMonitor::_networkChanged);
    }
    _tickTimer.setInterval(kTickMs);
    (void) connect(&_tickTimer, &QTimer::timeout, this, &TarHealthMonitor::_tick);
    _tickTimer.start();
    _rebuild();
    // First ping/ssh once the network has been detected.
    QTimer::singleShot(1500, this, &TarHealthMonitor::_tick);
}

TarHealthMonitor::~TarHealthMonitor()
{
    shutdown();
}

void TarHealthMonitor::shutdown()
{
    _tickTimer.stop();
    for (QProcess *p : {_process, _pingProcess, _slamProcess}) {
        if (p) {
            p->disconnect(this);
            p->kill();
            (void) p->waitForFinished(1000);
        }
    }
    _process = nullptr;
    _pingProcess = nullptr;
    _slamProcess = nullptr;
    if (_tcpProbe) {
        _tcpProbe->disconnect(this);
        _tcpProbe->abort();
        _tcpProbe = nullptr;
    }
}

QString TarHealthMonitor::_settingsKey(const char *key) const
{
    return QStringLiteral("%1/%2/%3").arg(QLatin1String(kSettingsGroup), _vehicle.id, QLatin1String(key));
}

QString TarHealthMonitor::host() const
{
    return _network ? _network->host(_vehicle) : QString();
}

QString TarHealthMonitor::address() const
{
    const QString h = host();
    return h.mid(h.indexOf(QLatin1Char('@')) + 1);
}

QObject *TarHealthMonitor::recorderObject() const
{
    return _recorder.data();
}

void TarHealthMonitor::setEnabled(bool value)
{
    if (value == _enabled) {
        return;
    }
    _enabled = value;
    QSettings().setValue(_settingsKey("enabled"), value);
    emit settingsChanged();
    if (!_enabled) {
        _stopSession(tr("Monitoring turned off"), false);
    }
    _nextStartMs = 0;
    _rebuild();
}

void TarHealthMonitor::setTopicsText(const QString &value)
{
    if (value == _topicsText) {
        return;
    }
    _topicsText = value;
    _topicsErrors.clear();
    _specs = parseTopicSpecs(_topicsText, &_topicsErrors);
    QSettings().setValue(_settingsKey("topics"), value);
    emit settingsChanged();
    _rebuild();   // the session restarts with the new list on the next tick (_sessionKey changed)
}

void TarHealthMonitor::setServicesText(const QString &value)
{
    const QString simplified = value.simplified();
    if (simplified == _servicesText) {
        return;
    }
    _servicesText = simplified;
    QSettings().setValue(_settingsKey("services"), simplified);
    emit settingsChanged();
    _rebuild();
}

void TarHealthMonitor::setMeasureDiscovered(bool value)
{
    if (value == _measureDiscovered) {
        return;
    }
    _measureDiscovered = value;
    QSettings().setValue(_settingsKey("measureDiscovered"), value);
    emit settingsChanged();
}

void TarHealthMonitor::restoreDefaults()
{
    const Defaults d = defaults(_vehicle.id);
    setEnabled(true);
    setTopicsText(d.topics);
    setServicesText(d.services);
    setMeasureDiscovered(d.measureDiscovered);
}

void TarHealthMonitor::restart()
{
    _backoffS = kMinBackoffS;
    _nextStartMs = 0;
    _stopSession(tr("Restart requested"), false);
    _tick();
}

TarHealthMonitor::SlamDefaults TarHealthMonitor::slamDefaults(const QString &vehicleId)
{
    if (vehicleId == QLatin1String("ugv")) {
        // Rover: the same units its lidar watchdog restarts; the bridge's state file carries PX4's arming state.
        return {QStringLiteral("FAST-LIO"), QString(), QStringLiteral("fastlio.service px4bridge.service"),
                QStringLiteral("/tmp/fastlio_px4_bridge.state")};
    }
    if (vehicleId == QLatin1String("uav")) {
        // Drone: slam-reset.service restarts point-lio.service and refuses while armed.
        return {QStringLiteral("Point-LIO"), QStringLiteral("/slam/reset"), QString(), QString()};
    }
    return {};
}

void TarHealthMonitor::restartSlam()
{
    const SlamDefaults d = slamDefaults(_vehicle.id);
    if (d.name.isEmpty() || _slamProcess) {
        return;
    }
    if (_armed == 1) {
        _slamFinished(true, tr("Refused: %1 is armed. Disarm before restarting %2.").arg(_vehicle.label, d.name));
        return;
    }
    const QString h = host();
    if (h.isEmpty()) {
        _slamFinished(true, tr("No address for %1 on this network").arg(_vehicle.label));
        return;
    }

    QString script;
    script += QStringLiteral("QGC_DOMAIN=%1\n").arg(TarSsh::quote(_recorder ? _recorder->domainId() : QString()));
    script += QStringLiteral("QGC_SETUP=%1\n").arg(TarSsh::quote(_recorder ? _recorder->setupScript() : QString()));
    script += QStringLiteral("QGC_SLAM_SERVICE=%1\n").arg(TarSsh::quote(d.service));
    script += QStringLiteral("QGC_SLAM_UNITS=%1\n").arg(TarSsh::quote(d.units));
    script += QStringLiteral("QGC_SLAM_STATE=%1\n").arg(TarSsh::quote(d.stateFile));
    script += TarSsh::readScript(QString::fromLatin1(kSlamRestartResource));

    _slamProcess = new QProcess(this);
    _slamProcess->setProgram(TarSsh::sshProgram());
    _slamProcess->setArguments(TarSsh::bashArguments(h, _recorder ? _recorder->sshKey() : QString()));
    QProcess *process = _slamProcess;
    (void) connect(process, &QProcess::finished, this, [this, process](int exitCode, QProcess::ExitStatus) {
        if (process != _slamProcess) {
            return;
        }
        const QStringList lines = QString::fromUtf8(process->readAllStandardOutput()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (const QString &line : lines) {
            if (line.startsWith(QLatin1String("OK="))) {
                _slamFinished(false, line.mid(3).trimmed());
                return;
            }
            if (line.startsWith(QLatin1String("ERROR="))) {
                _slamFinished(true, line.mid(6).trimmed());
                return;
            }
        }
        const QString err = QString::fromUtf8(process->readAllStandardError()).trimmed();
        _slamFinished(true, tr("ssh exited with code %1: %2").arg(exitCode).arg(err.isEmpty() ? tr("no output") : err.split(QLatin1Char('\n')).constLast()));
    });
    (void) connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart && process == _slamProcess) {
            _slamFinished(true, tr("Could not run ssh (%1)").arg(TarSsh::sshProgram()));
        }
    });
    QTimer::singleShot(kSlamRestartTimeoutMs, process, [this, process]() {
        if (process == _slamProcess) {
            _slamFinished(true, tr("No answer within %1 s").arg(kSlamRestartTimeoutMs / 1000));
        }
    });
    _slamFailed = false;
    _slamMessage = tr("Restarting %1...").arg(d.name);
    _appendLog(tr("Restarting %1 on %2").arg(d.name, h));
    emit slamRestartChanged();
    emit updated();
    process->start();
    (void) process->write(script.toUtf8());
    process->closeWriteChannel();
}

void TarHealthMonitor::_slamFinished(bool failed, const QString &message)
{
    if (_slamProcess) {
        QProcess *process = _slamProcess;
        _slamProcess = nullptr;
        if (process->state() != QProcess::NotRunning) {
            process->kill();
        }
        process->deleteLater();
    }
    _slamFailed = failed;
    _slamMessage = message;
    _appendLog(tr("%1 restart %2: %3").arg(slamName(), failed ? tr("failed") : tr("done"), message));
    emit slamRestartChanged();
    emit updated();
}

void TarHealthMonitor::_networkChanged()
{
    const QString h = host();
    if (h == _lastHost) {
        return;
    }
    _appendLog(tr("Network changed: now using %1").arg(h));
    _lastHost = h;
    _pingHistory.clear();
    _pingTimes.clear();
    _pingRtts.clear();
    emit pingHistoryChanged();
    _lastPingOkMs = 0;
    _lastRttMs = -1;
    _pingVerdict = classifyPing(false, 0, -1, false);
    _backoffS = kMinBackoffS;
    _nextStartMs = 0;
    emit hostChanged();
    _stopSession(tr("Address changed"), false);
    _tick();
}

QString TarHealthMonitor::_sessionKey() const
{
    QStringList parts{host(), _topicsText, _servicesText, _measureDiscovered ? QStringLiteral("1") : QStringLiteral("0")};
    if (_recorder) {
        parts << _recorder->sshKey() << _recorder->domainId() << _recorder->setupScript() << _recorder->bagFolder();
    }
    return parts.join(QChar(0x1f));
}

bool TarHealthMonitor::_pingOkRecently() const
{
    return _lastPingOkMs > 0 && nowMs() - _lastPingOkMs <= kReachableWindowMs;
}

bool TarHealthMonitor::fresh() const
{
    return _process && _lastReportMs > 0 && _lastReportMs >= _sessionStartMs && nowMs() - _lastReportMs <= kFreshMs;
}

void TarHealthMonitor::_tick()
{
    if (!_tickTimer.isActive()) {
        return;   // shut down
    }
    _ping();

    const qint64 now = nowMs();
    if (_process) {
        if (!_enabled) {
            _stopSession(tr("Monitoring turned off"), false);
        } else if (_sessionKey() != _activeSessionKey) {
            _stopSession(tr("Settings changed; restarting the monitor"), false);
        } else {
            // Heartbeat: the monitor exits if these stop (ssh session gone without closing).
            (void) _process->write("\n");
            const qint64 since = qMax(static_cast<qint64>(_lastReportMs), _sessionStartMs);
            if (now - since > kNoDataRestartMs) {
                _stopSession(tr("No report for %1 s; restarting").arg(kNoDataRestartMs / 1000), true);
            }
        }
    }

    if (!_process && _enabled && !host().isEmpty()) {
        if (_pingOkRecently()) {
            if (now >= _nextStartMs) {
                _startSession();
            } else {
                _setSsh(QStringLiteral("retry"), _sshLevel, _sshText);
            }
        } else if (_sshState != QStringLiteral("retry") || now >= _nextStartMs) {
            _setSsh(QStringLiteral("waiting"), Unknown, tr("waiting for ping replies"));
        }
    } else if (!_enabled) {
        _setSsh(QStringLiteral("off"), Unknown, tr("monitoring off"));
    }
    _rebuild();
}

// ---------------------------------------------------------------------------------------------------------
// Ping
// ---------------------------------------------------------------------------------------------------------

void TarHealthMonitor::_ping()
{
    const QString ip = address();
    if (ip.isEmpty() || _pingProcess || _tcpProbe) {
        return;
    }
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    if (!_useTcpProbe) {
        _pingProcess = new QProcess(this);
        _pingProcess->setProgram(QStringLiteral("ping"));
#if defined(Q_OS_WIN)
        _pingProcess->setArguments({QStringLiteral("-n"), QStringLiteral("1"), QStringLiteral("-w"),
                                    QString::number(kPingTimeoutMs), ip});
#else
        _pingProcess->setArguments({QStringLiteral("-c"), QStringLiteral("1"), QStringLiteral("-W"),
                                    QString::number(kPingTimeoutMs / 1000), ip});
#endif
        (void) connect(_pingProcess, &QProcess::finished, this, [this]() {
            QProcess *p = _pingProcess;
            _pingProcess = nullptr;
            const QString out = QString::fromLocal8Bit(p->readAllStandardOutput());
            p->deleteLater();
            double rtt = -1;
            const bool ok = parsePingOutput(out, &rtt);
            _pingDone(ok, rtt);
        });
        (void) connect(_pingProcess, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart && _pingProcess) {
                _appendLog(tr("ping not available; probing ssh port %1 instead").arg(kSshPort));
                _pingProcess->deleteLater();
                _pingProcess = nullptr;
                _useTcpProbe = true;
            }
        });
        _pingProcess->start();
        return;
    }
#endif
    // Fallback: a TCP connect to the ssh port. A refused connection still proves the host is up.
    _tcpProbe = new QTcpSocket(this);
    _tcpProbeTimer.start();
    auto finish = [this](bool ok) {
        if (!_tcpProbe) {
            return;
        }
        QTcpSocket *s = _tcpProbe;
        _tcpProbe = nullptr;
        s->disconnect(this);
        s->abort();
        s->deleteLater();
        _pingDone(ok, ok ? static_cast<double>(_tcpProbeTimer.elapsed()) : -1);
    };
    (void) connect(_tcpProbe, &QTcpSocket::connected, this, [finish]() { finish(true); });
    (void) connect(_tcpProbe, &QTcpSocket::errorOccurred, this, [finish](QAbstractSocket::SocketError error) {
        finish(error == QAbstractSocket::ConnectionRefusedError);
    });
    QTimer::singleShot(kPingTimeoutMs + 500, _tcpProbe, [finish]() { finish(false); });
    _tcpProbe->connectToHost(ip, kSshPort);
}

void TarHealthMonitor::_pingDone(bool ok, double rttMs)
{
    const bool wasReachable = _pingOkRecently();
    _pingHistory.append(ok);
    while (_pingHistory.size() > kPingHistory) {
        _pingHistory.removeFirst();
    }
    _pingTimes.append(static_cast<qreal>(nowMs()));
    _pingRtts.append(ok ? qMax(rttMs, 0.0) : -1.0);
    while (_pingTimes.size() > kPingGraphSamples) {
        _pingTimes.removeFirst();
        _pingRtts.removeFirst();
    }
    emit pingHistoryChanged();
    if (ok) {
        _lastPingOkMs = nowMs();
        _lastRttMs = rttMs;
    }
    const auto lost = static_cast<double>(_pingHistory.count(false));
    const double lossPct = 100.0 * lost / static_cast<double>(_pingHistory.size());
    _pingVerdict = classifyPing(true, lossPct, ok ? rttMs : _lastRttMs, ok);
    if (ok && !wasReachable) {
        _appendLog(tr("%1 answers pings (%2)").arg(address(), _pingVerdict.text));
        // Reachable again: connect now instead of waiting out a backoff from the unreachable period.
        _backoffS = kMinBackoffS;
        _nextStartMs = 0;
    } else if (!ok && wasReachable && !_pingOkRecently()) {
        _appendLog(tr("%1 stopped answering pings").arg(address()));
    }
    _rebuild();
}

// ---------------------------------------------------------------------------------------------------------
// ssh session
// ---------------------------------------------------------------------------------------------------------

QString TarHealthMonitor::_script() const
{
    QString body = TarSsh::readScript(QString::fromLatin1(kShellResource));
    body.replace(QLatin1String(kPythonMarker), TarSsh::readScript(QString::fromLatin1(kPythonResource)));

    QStringList topics;
    QStringList rates;
    for (const TopicSpec &spec : _specs) {
        topics << QStringLiteral("%1 %2").arg(spec.name, spec.presenceOnly ? QStringLiteral("presence") : QStringLiteral("hz"));
        rates << QStringLiteral("%1 %2").arg(spec.name).arg(spec.expectedHz);
    }
    const QString domain = _recorder ? _recorder->domainId() : QString();
    const QString setup = _recorder ? _recorder->setupScript() : QString();
    const QString disk = _recorder ? _recorder->bagFolder() : QStringLiteral("~");

    QString header;
    header += QStringLiteral("QGC_DOMAIN=%1\n").arg(TarSsh::quote(domain));
    header += QStringLiteral("QGC_SETUP=%1\n").arg(TarSsh::quote(setup));
    header += QStringLiteral("QGC_TOPICS=%1\n").arg(TarSsh::quote(topics.join(QLatin1Char('\n'))));
    header += QStringLiteral("QGC_TOPICS_HZ=%1\n").arg(TarSsh::quote(rates.join(QLatin1Char('\n'))));
    header += QStringLiteral("QGC_SERVICES=%1\n").arg(TarSsh::quote(_servicesText));
    header += QStringLiteral("QGC_DISK=%1\n").arg(TarSsh::quote(disk));
    header += QStringLiteral("QGC_DISCOVER_HZ=%1\n").arg(_measureDiscovered ? QStringLiteral("1") : QStringLiteral("0"));
    header += QStringLiteral("QGC_PERIOD=%1\n").arg(kReportPeriodS);
    header += QStringLiteral("QGC_HEARTBEAT=%1\n").arg(kHeartbeatTimeoutS);
    return header + body;
}

void TarHealthMonitor::_startSession()
{
    const QString h = host();
    _buffer.clear();
    _stderrTail.clear();
    _report = QJsonObject();
    _lastReportMs = 0;
    _sessionStartMs = nowMs();
    _activeSessionKey = _sessionKey();
    _stopping = false;
    _stopReason.clear();

    _process = new QProcess(this);
    _process->setProgram(TarSsh::sshProgram());
    _process->setArguments(TarSsh::bashArguments(h, _recorder ? _recorder->sshKey() : QString()));
    (void) connect(_process, &QProcess::readyReadStandardOutput, this, &TarHealthMonitor::_readOutput);
    (void) connect(_process, &QProcess::readyReadStandardError, this, [this]() {
        if (_process) {
            _stderrTail = (_stderrTail + QString::fromUtf8(_process->readAllStandardError())).right(2000);
        }
    });
    (void) connect(_process, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
        _sessionFinished(exitCode, status == QProcess::CrashExit);
    });
    (void) connect(_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            _sessionFinished(-1, true);
        }
    });
    _process->start();
    // stdin stays open: the monitor runs until it closes (and reads the heartbeat from it).
    (void) _process->write(_script().toUtf8());
    _setSsh(QStringLiteral("connecting"), Unknown, tr("connecting to %1").arg(h));
    qCDebug(TarHealthLog) << _vehicle.label << "starting monitor on" << h;
}

void TarHealthMonitor::_stopSession(const QString &why, bool failure)
{
    if (!_process || !_stopReason.isEmpty()) {
        return;   // nothing running, or already being stopped (kill() is asynchronous)
    }
    _appendLog(why);
    _stopping = !failure;
    _stopReason = why;
    _process->kill();   // ssh.exe goes away, the session closes, the monitor sees EOF on stdin and exits
}

void TarHealthMonitor::_sessionFinished(int exitCode, bool crashed)
{
    if (!_process) {
        return;
    }
    QProcess *p = _process;
    _buffer += p->readAllStandardOutput();
    _readOutput();
    _process = nullptr;
    _stderrTail += QString::fromUtf8(p->readAllStandardError());
    const bool failedToStart = p->error() == QProcess::FailedToStart;
    p->deleteLater();

    const qint64 now = nowMs();
    const bool deliberate = _stopping;
    _stopping = false;
    const bool hadData = _lastReportMs >= _sessionStartMs && _lastReportMs > 0;
    const bool healthy = hadData && now - _sessionStartMs >= kHealthySessionMs;

    if (deliberate) {
        _nextStartMs = 0;
        _backoffS = kMinBackoffS;
        _setSsh(QStringLiteral("waiting"), Unknown, _stopReason);
        _stopReason.clear();
        _rebuild();
        return;
    }

    // Last meaningful stderr line (ssh prints "Warning: Permanently added ..." on a first connection).
    QString detail;
    const QStringList lines = _stderrTail.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (qsizetype i = lines.size() - 1; i >= 0; i--) {
        const QString line = lines.at(i).trimmed();
        if (!line.isEmpty() && !line.startsWith(QLatin1String("Warning: Permanently added"))) {
            detail = line;
            break;
        }
    }
    const QString fatal = _report.value(QStringLiteral("fatal")).toString();
    if (failedToStart) {
        detail = tr("could not run ssh (%1); install the Windows OpenSSH client").arg(TarSsh::sshProgram());
    } else if (!fatal.isEmpty()) {
        detail = fatal;
    } else if (!_stopReason.isEmpty()) {
        detail = _stopReason;
    } else if (detail.isEmpty()) {
        detail = crashed ? tr("ssh ended") : tr("exit code %1").arg(exitCode);
    }
    _stopReason.clear();

    if (healthy) {
        _backoffS = kMinBackoffS;
    }
    _nextStartMs = now + static_cast<qint64>(_backoffS) * 1000;
    const QString text = tr("%1; retrying in %2 s").arg(detail).arg(_backoffS);
    _backoffS = qMin(_backoffS * 2, kMaxBackoffS);
    // Reachable but the session fails: that is a problem in its own right (key, sshd, python, ROS env...).
    _setSsh(QStringLiteral("retry"), _pingOkRecently() ? Error : Unknown, text);
    _appendLog(tr("Monitor session ended: %1").arg(text));
    _rebuild();
}

void TarHealthMonitor::_readOutput()
{
    if (_process) {
        _buffer += _process->readAllStandardOutput();
    }
    qsizetype nl = -1;
    while ((nl = _buffer.indexOf('\n')) >= 0) {
        const QByteArray line = _buffer.left(nl).trimmed();
        _buffer.remove(0, nl + 1);
        if (!line.startsWith('{')) {
            continue;   // anything a login script printed
        }
        QJsonParseError error{};
        const QJsonDocument doc = QJsonDocument::fromJson(line, &error);
        if (error.error != QJsonParseError::NoError || !doc.isObject()) {
            qCDebug(TarHealthLog) << _vehicle.label << "bad report line:" << error.errorString();
            continue;
        }
        _applyReport(doc.object());
    }
    if (_buffer.size() > 1024 * 1024) {
        _buffer.clear();   // no newline in 1 MB: not our monitor
    }
}

void TarHealthMonitor::_applyReport(const QJsonObject &report)
{
    QJsonObject merged = report;
    // The discovered-topic list comes every 10 s (or every report when measuring them); keep the last one.
    if (!merged.contains(QStringLiteral("disc")) && _report.contains(QStringLiteral("disc"))) {
        merged.insert(QStringLiteral("disc"), _report.value(QStringLiteral("disc")));
    }
    _report = merged;
    _lastReportMs = static_cast<double>(nowMs());

    const QString fatal = report.value(QStringLiteral("fatal")).toString();
    if (!fatal.isEmpty()) {
        _rosLevel = Error;
        _rosText = fatal;
        _setSsh(QStringLiteral("running"), Error, fatal);
        _rebuild();
        return;
    }

    const QJsonObject ros = report.value(QStringLiteral("ros")).toObject();
    const QString distro = report.value(QStringLiteral("distro")).toString();
    const QString domain = report.value(QStringLiteral("domain")).toString();
    QStringList missing;
    for (const QJsonValue &v : report.value(QStringLiteral("missing")).toArray()) {
        missing << v.toString();
    }
    if (!ros.value(QStringLiteral("ok")).toBool()) {
        _rosLevel = Error;
        _rosText = distro.isEmpty() ? tr("no ROS 2 found in /opt/ros (%1)").arg(ros.value(QStringLiteral("err")).toString())
                                    : tr("ROS 2 %1 failed: %2").arg(distro, ros.value(QStringLiteral("err")).toString());
    } else if (!missing.isEmpty()) {
        _rosLevel = Warn;
        _rosText = tr("ROS 2 %1, domain %2; setup script not found: %3").arg(distro, domain.isEmpty() ? tr("default") : domain,
                                                                          missing.join(QLatin1Char(' ')));
    } else {
        _rosLevel = Ok;
        _rosText = tr("ROS 2 %1, domain %2").arg(distro, domain.isEmpty() ? tr("default") : domain);
    }
    const QJsonValue armed = report.value(QStringLiteral("armed"));
    _armed = armed.isBool() ? (armed.toBool() ? 1 : 0) : -1;

    if (_sshState != QStringLiteral("running")) {
        _appendLog(tr("Monitor running on %1 (%2)").arg(report.value(QStringLiteral("host")).toString(), _rosText));
    }
    _setSsh(QStringLiteral("running"), Ok, tr("monitor running on %1").arg(report.value(QStringLiteral("host")).toString()));
    _rebuild();
}

void TarHealthMonitor::_setSsh(const QString &state, Level level, const QString &text)
{
    _sshState = state;
    _sshLevel = level;
    _sshText = text;
}

// ---------------------------------------------------------------------------------------------------------
// Derived state for QML
// ---------------------------------------------------------------------------------------------------------

void TarHealthMonitor::_rebuild()
{
    const bool live = fresh();
    QStringList problems;
    Level overall = Ok;
    auto consider = [&](const QString &what, const Verdict &v) {
        if (live && (v.level == Warn || v.level == Error)) {
            overall = worst(overall, v.level);
            problems << levelProblem(what, v);
        }
    };
    auto shown = [&](Level level) { return live ? static_cast<int>(level) : static_cast<int>(Unknown); };

    // Topics, in the order of the expected list.
    QHash<QString, QJsonObject> reported;
    for (const QJsonValue &v : _report.value(QStringLiteral("topics")).toArray()) {
        const QJsonObject o = v.toObject();
        reported.insert(o.value(QStringLiteral("n")).toString(), o);
    }
    QStringList expectedNames;
    _topics.clear();
    for (const TopicSpec &spec : std::as_const(_specs)) {
        expectedNames << spec.name;
        const TopicSample sample = reported.contains(spec.name) ? parseTopicSample(reported.value(spec.name)) : TopicSample{};
        const Verdict v = classifyTopic(spec, sample);
        consider(spec.name, v);
        _topics << QVariantMap{
            {QStringLiteral("name"), spec.name},
            {QStringLiteral("level"), shown(v.level)},
            {QStringLiteral("text"), v.text},
            {QStringLiteral("expected"), spec.presenceOnly ? tr("present") : (spec.expectedHz > 0 ? formatHz(spec.expectedHz) : QString())},
            {QStringLiteral("hz"), sample.hasHz ? sample.hz : -1.0},
            {QStringLiteral("publishers"), sample.reported ? sample.publishers : -1},
            {QStringLiteral("type"), sample.type},
            {QStringLiteral("info"), spec.info},
        };
    }

    // Services, in the order of the settings.
    QHash<QString, QJsonObject> units;
    for (const QJsonValue &v : _report.value(QStringLiteral("svc")).toArray()) {
        const QJsonObject o = v.toObject();
        units.insert(o.value(QStringLiteral("n")).toString(), o);
    }
    _services.clear();
    for (const QString &name : _servicesText.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        QString key = name;
        if (key.endsWith(QLatin1String(".service"))) {
            key.chop(8);
        }
        Verdict v{Unknown, tr("no data")};
        if (units.contains(key)) {
            v = classifyService(parseServiceSample(units.value(key)));
        }
        consider(tr("service %1").arg(key), v);
        _services << QVariantMap{{QStringLiteral("name"), key}, {QStringLiteral("level"), shown(v.level)}, {QStringLiteral("text"), v.text}};
    }

    // Wi-Fi on the vehicle.
    _wifi.clear();
    for (const QJsonValue &v : _report.value(QStringLiteral("wifi")).toArray()) {
        const QJsonObject o = v.toObject();
        const QString ssid = o.value(QStringLiteral("ssid")).toString();
        Verdict signal{Unknown, QString()};
        if (o.value(QStringLiteral("dbm")).isDouble()) {
            signal = classifySignal(o.value(QStringLiteral("dbm")).toDouble());
            consider(tr("Wi-Fi signal"), signal);
        }
        _wifi << QVariantMap{
            {QStringLiteral("iface"), o.value(QStringLiteral("if")).toString()},
            {QStringLiteral("ssid"), ssid.isEmpty() ? tr("not connected") : ssid},
            {QStringLiteral("connected"), !ssid.isEmpty()},
            {QStringLiteral("signal"), signal.text},
            {QStringLiteral("signalLevel"), shown(signal.level)},
            {QStringLiteral("ip"), o.value(QStringLiteral("ip")).toString()},
            {QStringLiteral("rate"), o.value(QStringLiteral("rate")).toString()},
        };
    }

    // System.
    _system.clear();
    const QJsonObject disk = _report.value(QStringLiteral("disk")).toObject();
    if (!disk.isEmpty()) {
        const Verdict v = classifyDisk(number(disk.value(QStringLiteral("free"))), number(disk.value(QStringLiteral("total")), 0));
        consider(tr("disk"), v);
        _system.insert(QStringLiteral("diskText"), v.text);
        _system.insert(QStringLiteral("diskLevel"), shown(v.level));
        _system.insert(QStringLiteral("diskPath"), disk.value(QStringLiteral("path")).toString());
    }
    const QJsonObject cpu = _report.value(QStringLiteral("cpu")).toObject();
    if (!cpu.isEmpty()) {
        const QJsonArray load = cpu.value(QStringLiteral("load")).toArray();
        QString text = cpu.value(QStringLiteral("pct")).isDouble() ? classifyCpu(cpu.value(QStringLiteral("pct")).toDouble()).text : QString();
        if (!load.isEmpty()) {
            text += (text.isEmpty() ? QString() : QStringLiteral(", ")) +
                    tr("load %1 / %2 cores").arg(load.at(0).toDouble(), 0, 'f', 2).arg(cpu.value(QStringLiteral("n")).toInt());
        }
        // CPU is shown amber when pegged but not counted as a problem: the Orin Nano runs near its limit normally.
        _system.insert(QStringLiteral("cpuText"), text);
        _system.insert(QStringLiteral("cpuLevel"), shown(classifyCpu(number(cpu.value(QStringLiteral("pct")), 0)).level));
        if (cpu.value(QStringLiteral("self")).isDouble()) {
            _system.insert(QStringLiteral("monitorCpuText"), tr("%1% of one core").arg(cpu.value(QStringLiteral("self")).toDouble(), 0, 'f', 1));
        }
    }
    const QJsonObject temp = _report.value(QStringLiteral("temp")).toObject();
    if (!temp.isEmpty()) {
        const Verdict v = classifyTemperature(temp.value(QStringLiteral("max")).toDouble());
        consider(tr("temperature"), v);
        _system.insert(QStringLiteral("tempText"), tr("%1 (%2)").arg(v.text, temp.value(QStringLiteral("zone")).toString()));
        _system.insert(QStringLiteral("tempLevel"), shown(v.level));
    }
    const QJsonObject mem = _report.value(QStringLiteral("mem")).toObject();
    if (!mem.isEmpty()) {
        const Verdict v = classifyMemory(number(mem.value(QStringLiteral("avail"))), number(mem.value(QStringLiteral("total")), 0));
        consider(tr("memory"), v);
        _system.insert(QStringLiteral("memText"), v.text);
        _system.insert(QStringLiteral("memLevel"), shown(v.level));
    }
    if (_report.value(QStringLiteral("up")).isDouble()) {
        _system.insert(QStringLiteral("uptimeText"), formatDuration(_report.value(QStringLiteral("up")).toDouble()));
    }
    _system.insert(QStringLiteral("hostname"), _report.value(QStringLiteral("host")).toString());

    // Every topic on the domain (lightweight ones with a rate when measured).
    _discovered.clear();
    for (const QJsonValue &v : _report.value(QStringLiteral("disc")).toArray()) {
        const TopicSample s = parseTopicSample(v.toObject());
        const QString name = v.toObject().value(QStringLiteral("n")).toString();
        _discovered << QVariantMap{
            {QStringLiteral("name"), name},
            {QStringLiteral("type"), s.type},
            {QStringLiteral("publishers"), s.publishers},
            {QStringLiteral("hz"), s.hasHz ? s.hz : -1.0},
            {QStringLiteral("expected"), expectedNames.contains(name)},
        };
    }

    if (live) {
        consider(tr("ROS"), Verdict{_rosLevel, _rosText});
        // Fresh data but no ping replies (ICMP filtered?) is worth a look, not an alarm.
        Verdict ping = _pingVerdict;
        if (ping.level == Error) {
            ping.level = Warn;
        }
        consider(tr("ping"), ping);
    }

    // Overall.
    Level level = overall;
    QString summary;
    if (!_enabled) {
        level = Unknown;
        summary = tr("monitoring off");
    } else if (!live) {
        problems.clear();
        if (_sshLevel == Error) {
            level = Error;
            summary = tr("reachable, but %1").arg(_sshText);
            problems << tr("ssh/monitor: %1").arg(_sshText);
        } else if (!_pingOkRecently()) {
            level = Unknown;
            summary = _pingHistory.isEmpty() ? tr("checking...") : tr("unreachable (no ping reply from %1)").arg(address());
        } else if (_process && _lastReportMs > 0) {
            level = Unknown;
            summary = tr("no report for %1").arg(formatDuration((nowMs() - _lastReportMs) / 1000.0));
        } else {
            level = Unknown;
            summary = _sshText.isEmpty() ? tr("connecting...") : _sshText;
        }
    } else if (problems.isEmpty()) {
        summary = tr("all OK");
    } else if (problems.size() == 1) {
        summary = problems.constFirst();
    } else {
        summary = tr("%1 problems: %2").arg(problems.size()).arg(problems.constFirst());
    }
    const bool levelChanged = level != _level;
    if (levelChanged && _level != Unknown && level != Unknown) {
        _appendLog(tr("Health %1: %2").arg(level == Ok ? tr("OK") : (level == Warn ? tr("warning") : tr("PROBLEM")), summary));
    }
    _level = level;
    _summary = summary;
    _problems = problems;
    emit updated();
}

QString TarHealthMonitor::statusText() const
{
    QString text = tr("%1 health (%2): %3.").arg(_vehicle.label, host(), _summary);
    if (!_problems.isEmpty()) {
        text += QLatin1Char(' ') + _problems.join(QStringLiteral("; "));
    }
    return text;
}

void TarHealthMonitor::_appendLog(const QString &message)
{
    qCDebug(TarHealthLog) << _vehicle.label << message;
    _log << QStringLiteral("%1  %2").arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")), message);
    if (_log.size() > kMaxLogLines) {
        _log = _log.mid(_log.size() - kMaxLogLines);
    }
    emit logChanged();
}
