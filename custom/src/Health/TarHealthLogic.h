#pragma once

#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QString>
#include <QtCore/QStringList>

/// Pure parts of the vehicle health view: the expected-topic list format, parsing of the monitor's JSON report
/// and the green/amber/red rules. QtCore only, so it is unit tested on its own (custom/test/TarHealthLogicTest.cc).
namespace TarHealthLogic {

/// Health of one row and of a whole vehicle. Info rows (e.g. /dice_coords) never count as problems.
enum Level {
    Ok = 0,
    Warn = 1,
    Error = 2,
    Unknown = 3,   ///< no data (vehicle off, still measuring)
    Info = 4,
};

/// Worse of two levels for the vehicle summary: Error > Warn > Ok. Unknown and Info never win.
Level worst(Level a, Level b);

/// One line of the expected-topic list: "<topic> <expected Hz> [tolerance %] [info] [presence]".
/// Tolerance defaults to kDefaultTolerancePct. "info" rows are shown but never amber/red; "presence" rows only
/// check that a publisher exists (no subscription). Lines starting with # are comments.
struct TopicSpec {
    QString name;
    double expectedHz = 0;
    double tolerancePct = 20;
    bool info = false;
    bool presenceOnly = false;

    /// Lowest rate that still counts as healthy.
    double minHz() const { return expectedHz * (1.0 - tolerancePct / 100.0); }
};

constexpr double kDefaultTolerancePct = 20;

/// Parses the list; malformed lines are skipped and described in *errors (when given).
QList<TopicSpec> parseTopicSpecs(const QString &text, QStringList *errors = nullptr);

/// One topic as reported by the monitor (health_monitor.py "topics" / "disc" entries).
struct TopicSample {
    bool reported = false;   ///< the monitor sent this topic at all
    QString type;            ///< empty: no one on the graph knows this topic
    int publishers = 0;
    bool hasHz = false;      ///< false while the first measurement window is still filling
    double hz = 0;
    double lastAgeS = -1;    ///< seconds since the last message, -1 = never received
    bool saturated = false;  ///< receive queue overflowed: the rate is a lower bound
    bool presenceOnly = false;
    QString error;           ///< e.g. message type not importable on the vehicle
};

TopicSample parseTopicSample(const QJsonObject &object);

struct Verdict {
    Level level = Unknown;
    QString text;
};

Verdict classifyTopic(const TopicSpec &spec, const TopicSample &sample);

/// One systemd unit (health_monitor.py "svc" entries).
struct ServiceSample {
    QString name;
    QString loadState;
    QString activeState;
    QString subState;
    int restarts = 0;
    double activeForS = -1;   ///< seconds since it last became active, -1 = unknown
    QString error;
};

ServiceSample parseServiceSample(const QJsonObject &object);
Verdict classifyService(const ServiceSample &sample);

/// A service that came up less than this long ago after restarting is flagged (crash loop with Restart=always).
constexpr double kRecentRestartS = 60;

/// Parses Windows (`ping -n 1`) or Linux (`ping -c 1`) output. Returns true when a reply came back.
/// "time<1ms" gives 0.5.
bool parsePingOutput(const QString &output, double *rttMs);

Verdict classifyPing(bool everTried, double lossPct, double rttMs, bool lastOk);
Verdict classifyDisk(double freeBytes, double totalBytes);
Verdict classifyTemperature(double celsius);
Verdict classifySignal(double dbm);
Verdict classifyCpu(double percent);
Verdict classifyMemory(double availableBytes, double totalBytes);

/// Thresholds (see the README table).
constexpr double kDiskErrorBytes = 1.0e9;
constexpr double kDiskWarnBytes = 5.0e9;
constexpr double kTempWarnC = 80;
constexpr double kTempErrorC = 95;
constexpr double kSignalWarnDbm = -75;
constexpr double kSignalErrorDbm = -85;
constexpr double kLossWarnPct = 20;
constexpr double kRttWarnMs = 250;
constexpr double kCpuWarnPct = 95;
constexpr double kMemWarnFraction = 0.10;

QString formatBytes(double bytes);
QString formatHz(double hz);
QString formatDuration(double seconds);

} // namespace TarHealthLogic
