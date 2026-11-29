#include "TarHealthLogic.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QJsonValue>
#include <QtCore/QRegularExpression>

namespace TarHealthLogic {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("TarHealth", text);
}

int rank(Level level)
{
    switch (level) {
    case Error:
        return 3;
    case Warn:
        return 2;
    case Ok:
        return 1;
    case Unknown:
    case Info:
        break;
    }
    return 0;
}

} // namespace

Level worst(Level a, Level b)
{
    return rank(b) > rank(a) ? b : a;
}

QList<TopicSpec> parseTopicSpecs(const QString &text, QStringList *errors)
{
    QList<TopicSpec> out;
    QStringList seen;
    static const QRegularExpression ws(QStringLiteral("\\s+"));
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (qsizetype i = 0; i < lines.size(); i++) {
        const QString line = lines.at(i).section(QLatin1Char('#'), 0, 0).trimmed();
        if (line.isEmpty()) {
            continue;
        }
        const QStringList parts = line.split(ws, Qt::SkipEmptyParts);
        auto fail = [&](const QString &why) {
            if (errors) {
                errors->append(tr("Line %1 (%2): %3").arg(i + 1).arg(lines.at(i).trimmed(), why));
            }
        };
        TopicSpec spec;
        spec.name = parts.at(0);
        if (!spec.name.startsWith(QLatin1Char('/'))) {
            fail(tr("topic must start with /"));
            continue;
        }
        if (seen.contains(spec.name)) {
            fail(tr("duplicate topic"));
            continue;
        }
        spec.tolerancePct = kDefaultTolerancePct;
        int numbers = 0;
        bool bad = false;
        for (qsizetype p = 1; p < parts.size(); p++) {
            const QString &word = parts.at(p);
            bool ok = false;
            const double value = word.toDouble(&ok);
            if (ok && numbers < 2 && value >= 0) {
                if (numbers == 0) {
                    spec.expectedHz = value;
                } else {
                    spec.tolerancePct = qMin(100.0, value);
                }
                numbers++;
            } else if (word.compare(QLatin1String("info"), Qt::CaseInsensitive) == 0) {
                spec.info = true;
            } else if (word.compare(QLatin1String("presence"), Qt::CaseInsensitive) == 0) {
                spec.presenceOnly = true;
            } else {
                fail(tr("unknown word \"%1\"").arg(word));
                bad = true;
                break;
            }
        }
        if (bad) {
            continue;
        }
        seen << spec.name;
        out << spec;
    }
    return out;
}

TopicSample parseTopicSample(const QJsonObject &object)
{
    TopicSample s;
    s.reported = object.contains(QStringLiteral("n"));
    s.type = object.value(QStringLiteral("t")).toString();
    s.publishers = object.value(QStringLiteral("p")).toInt();
    const QJsonValue hz = object.value(QStringLiteral("hz"));
    s.hasHz = hz.isDouble();
    s.hz = hz.toDouble();
    const QJsonValue age = object.value(QStringLiteral("age"));
    s.lastAgeS = age.isDouble() ? age.toDouble() : -1;
    s.saturated = object.value(QStringLiteral("sat")).toBool();
    s.presenceOnly = object.value(QStringLiteral("m")).toString() == QLatin1String("presence");
    s.error = object.value(QStringLiteral("e")).toString();
    return s;
}

Verdict classifyTopic(const TopicSpec &spec, const TopicSample &sample)
{
    const Level bad = spec.info ? Info : Error;
    const Level poor = spec.info ? Info : Warn;
    const Level good = spec.info ? Info : Ok;
    if (!sample.reported) {
        return {Unknown, tr("no data")};
    }
    if (sample.publishers <= 0) {
        return {bad, tr("no publisher")};
    }
    const QString pubs = sample.publishers == 1 ? tr("1 publisher") : tr("%1 publishers").arg(sample.publishers);
    if (!sample.error.isEmpty()) {
        // Publisher exists but this monitor cannot read it: usually the workspace (px4_msgs...) was not sourced.
        return {poor, sample.error};
    }
    if (spec.presenceOnly || sample.presenceOnly) {
        return {good, pubs};
    }
    if (!sample.hasHz) {
        return {Unknown, tr("measuring...")};
    }
    if (sample.hz < 0.05) {
        if (spec.info) {
            return {Info, sample.lastAgeS >= 0 ? tr("idle, last message %1 ago").arg(formatDuration(sample.lastAgeS))
                                               : tr("idle, nothing received")};
        }
        return {Error, tr("%1 but 0 Hz").arg(pubs)};
    }
    const QString rate = sample.saturated ? tr(">= %1").arg(formatHz(sample.hz)) : formatHz(sample.hz);
    if (spec.expectedHz <= 0 || spec.info) {
        return {good, rate};
    }
    if (sample.hz + 1e-9 < spec.minHz() && !sample.saturated) {
        return {Warn, tr("low: %1, expected %2").arg(rate, formatHz(spec.expectedHz))};
    }
    return {Ok, rate};
}

ServiceSample parseServiceSample(const QJsonObject &object)
{
    ServiceSample s;
    s.name = object.value(QStringLiteral("n")).toString();
    s.loadState = object.value(QStringLiteral("load")).toString();
    s.activeState = object.value(QStringLiteral("a")).toString();
    s.subState = object.value(QStringLiteral("s")).toString();
    s.restarts = object.value(QStringLiteral("r")).toInt();
    const QJsonValue since = object.value(QStringLiteral("since"));
    s.activeForS = since.isDouble() ? since.toDouble() : -1;
    s.error = object.value(QStringLiteral("err")).toString();
    return s;
}

Verdict classifyService(const ServiceSample &s)
{
    if (!s.error.isEmpty()) {
        return {Unknown, s.error};
    }
    if (s.loadState == QLatin1String("not-found")) {
        return {Warn, tr("not installed")};
    }
    QString text = s.subState.isEmpty() || s.subState == s.activeState ? s.activeState
                                                                         : QStringLiteral("%1 (%2)").arg(s.activeState, s.subState);
    if (s.restarts > 0) {
        text += s.restarts == 1 ? tr(", 1 restart") : tr(", %1 restarts").arg(s.restarts);
    }
    if (s.activeState == QLatin1String("active")) {
        if (s.restarts > 0 && s.activeForS >= 0 && s.activeForS < kRecentRestartS) {
            return {Warn, tr("%1, up %2").arg(text, formatDuration(s.activeForS))};
        }
        return {Ok, s.activeForS >= 0 ? tr("%1, up %2").arg(text, formatDuration(s.activeForS)) : text};
    }
    if (s.activeState == QLatin1String("activating") || s.activeState == QLatin1String("reloading") ||
        s.activeState == QLatin1String("deactivating")) {
        return {Warn, text};
    }
    if (s.activeState.isEmpty()) {
        return {Unknown, tr("unknown")};
    }
    return {Error, text};   // inactive, failed
}

bool parsePingOutput(const QString &output, double *rttMs)
{
    // The reply line carries "TTL=" (Windows, any language) or "ttl=" (Linux); errors such as
    // "Destination host unreachable" do not.
    static const QRegularExpression ttl(QStringLiteral("\\bttl="), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression time(QStringLiteral("([=<])\\s*([0-9]+(?:[.,][0-9]+)?)\\s*ms"),
                                         QRegularExpression::CaseInsensitiveOption);
    const QStringList lines = output.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        if (!ttl.match(line).hasMatch()) {
            continue;
        }
        double rtt = -1;
        const QRegularExpressionMatch m = time.match(line);
        if (m.hasMatch()) {
            rtt = m.captured(2).replace(QLatin1Char(','), QLatin1Char('.')).toDouble();
            if (m.captured(1) == QLatin1String("<")) {
                rtt = qMin(rtt, 1.0) / 2.0;
            }
        }
        if (rttMs) {
            *rttMs = rtt;
        }
        return true;
    }
    if (rttMs) {
        *rttMs = -1;
    }
    return false;
}

Verdict classifyPing(bool everTried, double lossPct, double rttMs, bool lastOk)
{
    if (!everTried) {
        return {Unknown, tr("not tried yet")};
    }
    const QString loss = tr("%1% loss").arg(lossPct, 0, 'f', 0);
    if (!lastOk && lossPct >= 99.9) {
        return {Error, tr("no reply")};
    }
    const QString rtt = rttMs < 0 ? tr("? ms") : (rttMs < 1 ? tr("<1 ms") : tr("%1 ms").arg(rttMs, 0, 'f', 0));
    const Level level = (lossPct >= kLossWarnPct || rttMs > kRttWarnMs || !lastOk) ? Warn : Ok;
    return {level, QStringLiteral("%1, %2").arg(rtt, loss)};
}

Verdict classifyDisk(double freeBytes, double totalBytes)
{
    if (freeBytes < 0) {
        return {Unknown, tr("unknown")};
    }
    QString text = tr("%1 free").arg(formatBytes(freeBytes));
    if (totalBytes > 0) {
        text += tr(" of %1").arg(formatBytes(totalBytes));
    }
    if (freeBytes < kDiskErrorBytes) {
        return {Error, text};
    }
    return {freeBytes < kDiskWarnBytes ? Warn : Ok, text};
}

Verdict classifyTemperature(double celsius)
{
    const QString text = QStringLiteral("%1 ").arg(celsius, 0, 'f', 1) + QChar(0x00B0) + QLatin1Char('C');
    if (celsius >= kTempErrorC) {
        return {Error, text};
    }
    return {celsius >= kTempWarnC ? Warn : Ok, text};
}

Verdict classifySignal(double dbm)
{
    // Rough quality in % the way NetworkManager shows it: -100 dBm = 0 %, -50 dBm = 100 %.
    const int pct = qBound(0, static_cast<int>(2 * (dbm + 100)), 100);
    const QString text = tr("%1 dBm (%2%)").arg(dbm, 0, 'f', 0).arg(pct);
    if (dbm <= kSignalErrorDbm) {
        return {Error, text};
    }
    return {dbm <= kSignalWarnDbm ? Warn : Ok, text};
}

Verdict classifyCpu(double percent)
{
    return {percent >= kCpuWarnPct ? Warn : Ok, tr("%1% CPU").arg(percent, 0, 'f', 0)};
}

Verdict classifyMemory(double availableBytes, double totalBytes)
{
    if (availableBytes < 0 || totalBytes <= 0) {
        return {Unknown, tr("unknown")};
    }
    const QString text = tr("%1 free of %2").arg(formatBytes(availableBytes), formatBytes(totalBytes));
    return {availableBytes < totalBytes * kMemWarnFraction ? Warn : Ok, text};
}

QString formatBytes(double bytes)
{
    if (bytes >= 1024.0 * 1024 * 1024) {
        return QStringLiteral("%1 GB").arg(bytes / (1024.0 * 1024 * 1024), 0, 'f', 1);
    }
    if (bytes >= 1024.0 * 1024) {
        return QStringLiteral("%1 MB").arg(bytes / (1024.0 * 1024), 0, 'f', 0);
    }
    if (bytes >= 1024.0) {
        return QStringLiteral("%1 kB").arg(bytes / 1024.0, 0, 'f', 0);
    }
    return QStringLiteral("%1 B").arg(bytes, 0, 'f', 0);
}

QString formatHz(double hz)
{
    return QStringLiteral("%1 Hz").arg(hz, 0, 'f', hz < 10 ? 1 : 0);
}

QString formatDuration(double seconds)
{
    const qint64 s = static_cast<qint64>(qMax(0.0, seconds));
    if (s < 60) {
        return QStringLiteral("%1 s").arg(s);
    }
    if (s < 3600) {
        return QStringLiteral("%1 min").arg(s / 60);
    }
    if (s < 86400) {
        return QStringLiteral("%1 h %2 min").arg(s / 3600).arg((s / 60) % 60);
    }
    return QStringLiteral("%1 d %2 h").arg(s / 86400).arg((s / 3600) % 24);
}

} // namespace TarHealthLogic
