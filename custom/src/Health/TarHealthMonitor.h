#pragma once

#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QLoggingCategory>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtCore/QVariantList>
#include <QtCore/QVariantMap>

#include "TarFieldNetwork.h"
#include "TarHealthLogic.h"

class QProcess;
class QTcpSocket;
class TarRosbagRecorder;

Q_DECLARE_LOGGING_CATEGORY(TarHealthLog)

/// Health of one TAR vehicle: ping from the ground station plus one persistent ssh session running
/// res/health/health_monitor.{sh,py} on the companion, which reports topic rates, Wi-Fi, systemd services, disk,
/// CPU and temperature as one JSON line every 2 s.
///
/// Pings run all the time (every 2 s), so "unreachable" and "reachable but ssh/ROS broken" look different. The ssh
/// session is only started while pings get answers; it is restarted with backoff (2 s doubling to 60 s) when it
/// fails, when no report arrives for 25 s, when the network or a setting changes. QGC writes a newline to the
/// session every 2 s; the monitor exits when its stdin closes or that heartbeat stops for 20 s.
/// The ssh key, ROS domain, setup scripts and bag folder are the bag recorder's settings for the same vehicle.
class TarHealthMonitor : public QObject
{
    Q_OBJECT

    Q_PROPERTY(QString  vehicleId           READ vehicleId          CONSTANT)
    Q_PROPERTY(QString  label               READ label              CONSTANT)
    Q_PROPERTY(QString  host                READ host               NOTIFY hostChanged)
    Q_PROPERTY(QString  address             READ address            NOTIFY hostChanged)
    /// The vehicle's TarRosbagRecorder: ssh key, ROS_DOMAIN_ID, setup scripts and bag folder are shared with it.
    Q_PROPERTY(QObject *recorder            READ recorderObject     CONSTANT)

    // Settings (persisted per vehicle under TarHealth/<id>/)
    Q_PROPERTY(bool     enabled             READ enabled            WRITE setEnabled            NOTIFY settingsChanged)
    Q_PROPERTY(QString  topicsText          READ topicsText         WRITE setTopicsText         NOTIFY settingsChanged)
    Q_PROPERTY(QString  servicesText        READ servicesText       WRITE setServicesText       NOTIFY settingsChanged)
    Q_PROPERTY(bool     measureDiscovered   READ measureDiscovered  WRITE setMeasureDiscovered  NOTIFY settingsChanged)
    Q_PROPERTY(QStringList topicsErrors     READ topicsErrors       NOTIFY settingsChanged)

    // State
    Q_PROPERTY(int      level               READ level              NOTIFY updated)   ///< TarHealthLogic::Level
    Q_PROPERTY(QString  summary             READ summary            NOTIFY updated)
    Q_PROPERTY(QStringList problems         READ problems           NOTIFY updated)
    Q_PROPERTY(bool     reachable           READ reachable          NOTIFY updated)
    Q_PROPERTY(int      pingLevel           READ pingLevel          NOTIFY updated)
    Q_PROPERTY(QString  pingText            READ pingText           NOTIFY updated)
    /// Last kPingGraphSamples pings for the graph: wall-clock ms and round trip in ms (-1 = lost), oldest first.
    Q_PROPERTY(QList<qreal> pingTimes       READ pingTimes          NOTIFY pingHistoryChanged)
    Q_PROPERTY(QList<qreal> pingRtts        READ pingRtts           NOTIFY pingHistoryChanged)
    Q_PROPERTY(double   pingWarnMs          READ pingWarnMs         CONSTANT)
    Q_PROPERTY(QString  sshState            READ sshState           NOTIFY updated)   ///< off, waiting, connecting, running, retry
    Q_PROPERTY(int      sshLevel            READ sshLevel           NOTIFY updated)
    Q_PROPERTY(QString  sshText             READ sshText            NOTIFY updated)
    Q_PROPERTY(int      rosLevel            READ rosLevel           NOTIFY updated)
    Q_PROPERTY(QString  rosText             READ rosText            NOTIFY updated)
    Q_PROPERTY(bool     fresh               READ fresh              NOTIFY updated)   ///< a report arrived in the last 8 s
    Q_PROPERTY(double   lastReportMs        READ lastReportMs       NOTIFY updated)
    Q_PROPERTY(int      armed               READ armed              NOTIFY updated)   ///< -1 unknown, 0, 1
    Q_PROPERTY(QVariantList topics          READ topics             NOTIFY updated)
    Q_PROPERTY(QVariantList services        READ services           NOTIFY updated)
    Q_PROPERTY(QVariantList wifi            READ wifi               NOTIFY updated)
    Q_PROPERTY(QVariantList discovered      READ discovered         NOTIFY updated)
    Q_PROPERTY(QVariantMap  system          READ system             NOTIFY updated)
    Q_PROPERTY(QStringList log              READ log                NOTIFY logChanged)

    // SLAM restart (Point-LIO on the drone, FAST-LIO on the rover): a one-shot ssh command, separate from the
    // monitor session. Refused while the vehicle is armed: a restart clears the map and resets the pose.
    Q_PROPERTY(QString  slamName            READ slamName           CONSTANT)
    Q_PROPERTY(bool     slamRestartAllowed  READ slamRestartAllowed NOTIFY updated)
    Q_PROPERTY(bool     slamRestartBusy     READ slamRestartBusy    NOTIFY slamRestartChanged)
    Q_PROPERTY(bool     slamRestartFailed   READ slamRestartFailed  NOTIFY slamRestartChanged)
    Q_PROPERTY(QString  slamRestartMessage  READ slamRestartMessage NOTIFY slamRestartChanged)

public:
    TarHealthMonitor(const TarFieldVehicle &vehicle, TarFieldNetwork *network, TarRosbagRecorder *recorder,
                     QObject *parent = nullptr);
    ~TarHealthMonitor() override;

    /// Ends the ssh session now (restarted on the next tick unless disabled).
    Q_INVOKABLE void restart();
    Q_INVOKABLE void restoreDefaults();
    /// Restarts the vehicle's SLAM over ssh. Does nothing but report a message while the vehicle is armed.
    Q_INVOKABLE void restartSlam();
    /// Kills the ssh session and stops all timers (application exit).
    void shutdown();

    /// One paragraph for logs / the assistant.
    QString statusText() const;

    QString vehicleId() const { return _vehicle.id; }
    QString label() const { return _vehicle.label; }
    QString host() const;
    QString address() const;
    QObject *recorderObject() const;

    bool enabled() const { return _enabled; }
    void setEnabled(bool value);
    QString topicsText() const { return _topicsText; }
    void setTopicsText(const QString &value);
    QString servicesText() const { return _servicesText; }
    void setServicesText(const QString &value);
    bool measureDiscovered() const { return _measureDiscovered; }
    void setMeasureDiscovered(bool value);
    QStringList topicsErrors() const { return _topicsErrors; }

    int level() const { return _level; }
    QString summary() const { return _summary; }
    QStringList problems() const { return _problems; }
    bool reachable() const { return _pingOkRecently(); }
    int pingLevel() const { return _pingVerdict.level; }
    QString pingText() const { return _pingVerdict.text; }
    QList<qreal> pingTimes() const { return _pingTimes; }
    QList<qreal> pingRtts() const { return _pingRtts; }
    static double pingWarnMs() { return TarHealthLogic::kRttWarnMs; }
    QString sshState() const { return _sshState; }
    int sshLevel() const { return _sshLevel; }
    QString sshText() const { return _sshText; }
    int rosLevel() const { return _rosLevel; }
    QString rosText() const { return _rosText; }
    bool fresh() const;
    double lastReportMs() const { return _lastReportMs; }
    int armed() const { return _armed; }
    QVariantList topics() const { return _topics; }
    QVariantList services() const { return _services; }
    QVariantList wifi() const { return _wifi; }
    QVariantList discovered() const { return _discovered; }
    QVariantMap system() const { return _system; }
    QStringList log() const { return _log; }

    QString slamName() const { return slamDefaults(_vehicle.id).name; }
    bool slamRestartAllowed() const { return _armed != 1 && !_slamProcess && !slamName().isEmpty(); }
    bool slamRestartBusy() const { return _slamProcess != nullptr; }
    bool slamRestartFailed() const { return _slamFailed; }
    QString slamRestartMessage() const { return _slamMessage; }

    struct Defaults {
        QString topics;
        QString services;
        bool measureDiscovered = false;
    };
    static Defaults defaults(const QString &vehicleId);

    /// How SLAM is restarted on a vehicle: a std_srvs/Trigger service, or systemd units (see slam_restart.sh).
    struct SlamDefaults {
        QString name;       ///< for the button, e.g. "Point-LIO"; empty = no SLAM restart for this vehicle
        QString service;
        QString units;
        QString stateFile;
    };
    static SlamDefaults slamDefaults(const QString &vehicleId);

signals:
    void hostChanged();
    void settingsChanged();
    void updated();
    void pingHistoryChanged();
    void logChanged();
    void slamRestartChanged();

private:
    void _tick();
    void _ping();
    void _pingDone(bool ok, double rttMs);
    void _startSession();
    void _stopSession(const QString &why, bool failure);
    void _sessionFinished(int exitCode, bool crashed);
    void _readOutput();
    void _applyReport(const QJsonObject &report);
    void _rebuild();
    void _networkChanged();
    void _appendLog(const QString &message);
    void _slamFinished(bool failed, const QString &message);
    void _setSsh(const QString &state, TarHealthLogic::Level level, const QString &text);
    QString _script() const;
    QString _sessionKey() const;
    QString _settingsKey(const char *key) const;
    bool _pingOkRecently() const;

    static constexpr int kTickMs = 2000;
    static constexpr int kPingTimeoutMs = 1000;
    static constexpr int kPingHistory = 15;
    static constexpr int kPingGraphSamples = 900;   ///< 30 min at one ping per tick
    static constexpr qint64 kReachableWindowMs = 10000;
    static constexpr qint64 kFreshMs = 8000;
    static constexpr qint64 kNoDataRestartMs = 25000;
    static constexpr qint64 kHealthySessionMs = 30000;
    static constexpr int kMinBackoffS = 2;
    static constexpr int kMaxBackoffS = 60;
    static constexpr int kHeartbeatTimeoutS = 20;
    static constexpr int kReportPeriodS = 2;
    static constexpr int kMaxLogLines = 200;

    const TarFieldVehicle _vehicle;
    QPointer<TarFieldNetwork> _network;
    QPointer<TarRosbagRecorder> _recorder;
    QString _lastHost;

    bool _enabled = true;
    QString _topicsText;
    QString _servicesText;
    bool _measureDiscovered = false;
    QStringList _topicsErrors;
    QList<TarHealthLogic::TopicSpec> _specs;

    QTimer _tickTimer;

    // Ping
    QProcess *_pingProcess = nullptr;
    QTcpSocket *_tcpProbe = nullptr;
    QElapsedTimer _tcpProbeTimer;
    bool _useTcpProbe = false;
    QList<bool> _pingHistory;
    QList<qreal> _pingTimes;
    QList<qreal> _pingRtts;
    double _lastRttMs = -1;
    qint64 _lastPingOkMs = 0;
    TarHealthLogic::Verdict _pingVerdict;

    // ssh session
    QProcess *_process = nullptr;
    QByteArray _buffer;
    QString _stderrTail;
    QString _activeSessionKey;
    qint64 _sessionStartMs = 0;
    qint64 _nextStartMs = 0;
    int _backoffS = kMinBackoffS;
    bool _stopping = false;      ///< killed on purpose (settings/address change): restart right away
    QString _stopReason;
    QString _sshState = QStringLiteral("waiting");
    TarHealthLogic::Level _sshLevel = TarHealthLogic::Unknown;
    QString _sshText;

    // SLAM restart
    QProcess *_slamProcess = nullptr;
    bool _slamFailed = false;
    QString _slamMessage;

    // Last report
    QJsonObject _report;
    double _lastReportMs = 0;
    TarHealthLogic::Level _rosLevel = TarHealthLogic::Unknown;
    QString _rosText;
    int _armed = -1;

    // Derived (for QML)
    TarHealthLogic::Level _level = TarHealthLogic::Unknown;
    QString _summary;
    QStringList _problems;
    QVariantList _topics;
    QVariantList _services;
    QVariantList _wifi;
    QVariantList _discovered;
    QVariantMap _system;
    QStringList _log;
};
