// Unit test for the vehicle health view's pure logic (custom/src/Health/TarHealthLogic).
// Build and run: cmake --build build --target tar_health_test, then build/tar_health_test.exe

#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtTest/QTest>

#include "TarHealthLogic.h"

using namespace TarHealthLogic;

namespace {

QJsonObject json(const char *text)
{
    return QJsonDocument::fromJson(QByteArray(text)).object();
}

TopicSpec spec(const char *line)
{
    const QList<TopicSpec> specs = parseTopicSpecs(QString::fromLatin1(line));
    return specs.isEmpty() ? TopicSpec{} : specs.constFirst();
}

} // namespace

class TarHealthLogicTest : public QObject
{
    Q_OBJECT

private slots:
    void parseSpecs()
    {
        QStringList errors;
        const QList<TopicSpec> specs = parseTopicSpecs(QStringLiteral(
            "# comment\n"
            "/unilidar/imu 250\n"
            "  /l2c/imu   250 10   # trailing comment\n"
            "/dice_coords 0 0 info\n"
            "/fmu/out/x presence\n"
            "no_slash 5\n"
            "/l2c/imu 1\n"
            "/bad 5 nope\n"),
            &errors);
        QCOMPARE(specs.size(), 4);
        QCOMPARE(specs.at(0).name, QStringLiteral("/unilidar/imu"));
        QCOMPARE(specs.at(0).expectedHz, 250.0);
        QCOMPARE(specs.at(0).tolerancePct, kDefaultTolerancePct);
        QCOMPARE(specs.at(0).minHz(), 200.0);
        QCOMPARE(specs.at(1).tolerancePct, 10.0);
        QVERIFY(specs.at(2).info);
        QVERIFY(specs.at(3).presenceOnly);
        QCOMPARE(errors.size(), 3);   // no slash, duplicate, unknown word
    }

    void topicNoPublisherIsRed()
    {
        // The 2026-11-19 failure: l2-imu-corrector down, /l2c/imu gone, Point-LIO silent.
        const TopicSample missing = parseTopicSample(json(R"({"n":"/l2c/imu","t":null,"p":0})"));
        const Verdict v = classifyTopic(spec("/l2c/imu 250"), missing);
        QCOMPARE(v.level, Error);
        QCOMPARE(v.text, QStringLiteral("no publisher"));

        const TopicSample silent = parseTopicSample(json(R"({"n":"/aft_mapped_to_init","t":"nav_msgs/msg/Odometry","p":1,"hz":0.0})"));
        const Verdict s = classifyTopic(spec("/aft_mapped_to_init 84 30"), silent);
        QCOMPARE(s.level, Error);
        QVERIFY(s.text.contains(QStringLiteral("0 Hz")));
        QVERIFY(s.text.contains(QStringLiteral("1 publisher")));
    }

    void topicRates()
    {
        const TopicSpec imu = spec("/unilidar/imu 250 20");
        QCOMPARE(classifyTopic(imu, parseTopicSample(json(R"({"n":"a","p":1,"hz":249.5})"))).level, Ok);
        QCOMPARE(classifyTopic(imu, parseTopicSample(json(R"({"n":"a","p":1,"hz":200.0})"))).level, Ok);
        QCOMPARE(classifyTopic(imu, parseTopicSample(json(R"({"n":"a","p":1,"hz":150.0})"))).level, Warn);
        // A saturated queue means "at least this much": never amber for being low.
        QCOMPARE(classifyTopic(imu, parseTopicSample(json(R"({"n":"a","p":1,"hz":150.0,"sat":true})"))).level, Ok);
        // Still measuring / not reported.
        QCOMPARE(classifyTopic(imu, parseTopicSample(json(R"({"n":"a","p":1})"))).level, Unknown);
        QCOMPARE(classifyTopic(imu, TopicSample{}).level, Unknown);
        // Type not importable (setup script missing) is amber, not "dead".
        QCOMPARE(classifyTopic(imu, parseTopicSample(json(R"({"n":"a","p":1,"e":"cannot import px4_msgs/msg/X"})"))).level, Warn);
        // Presence only.
        QCOMPARE(classifyTopic(spec("/x presence"), parseTopicSample(json(R"({"n":"/x","p":2,"m":"presence"})"))).level, Ok);
        // No expected rate: anything above zero is fine.
        QCOMPARE(classifyTopic(spec("/x"), parseTopicSample(json(R"({"n":"/x","p":1,"hz":0.3})"))).level, Ok);
    }

    void infoTopicNeverRed()
    {
        const TopicSpec dice = spec("/dice_coords 0 0 info");
        QCOMPARE(classifyTopic(dice, parseTopicSample(json(R"({"n":"/dice_coords","p":0})"))).level, Info);
        const Verdict idle = classifyTopic(dice, parseTopicSample(json(R"({"n":"/dice_coords","p":1,"hz":0,"age":35})")));
        QCOMPARE(idle.level, Info);
        QVERIFY(idle.text.contains(QStringLiteral("35 s")));
        QCOMPARE(classifyTopic(dice, parseTopicSample(json(R"({"n":"/dice_coords","p":1,"hz":9.5})"))).level, Info);
    }

    void services()
    {
        QCOMPARE(classifyService(parseServiceSample(json(R"({"n":"point-lio","load":"loaded","a":"active","s":"running","r":0,"since":600})"))).level, Ok);
        QCOMPARE(classifyService(parseServiceSample(json(R"({"n":"l2-imu-corrector","load":"loaded","a":"inactive","s":"dead","r":0})"))).level, Error);
        QCOMPARE(classifyService(parseServiceSample(json(R"({"n":"x","load":"loaded","a":"failed","s":"failed","r":3})"))).level, Error);
        QCOMPARE(classifyService(parseServiceSample(json(R"({"n":"x","load":"loaded","a":"activating","s":"auto-restart","r":5})"))).level, Warn);
        // Restarted recently: crash loop with Restart=always.
        const Verdict flap = classifyService(parseServiceSample(json(R"({"n":"x","load":"loaded","a":"active","s":"running","r":4,"since":12})")));
        QCOMPARE(flap.level, Warn);
        QVERIFY(flap.text.contains(QStringLiteral("4 restarts")));
        QCOMPARE(classifyService(parseServiceSample(json(R"({"n":"x","load":"not-found","a":"inactive","s":"dead"})"))).level, Warn);
    }

    void ping()
    {
        double rtt = 0;
        QVERIFY(parsePingOutput(QStringLiteral("\r\nPinging 100.66.89.102 with 32 bytes of data:\r\n"
                                               "Reply from 100.66.89.102: bytes=32 time=23ms TTL=64\r\n"), &rtt));
        QCOMPARE(rtt, 23.0);
        QVERIFY(parsePingOutput(QStringLiteral("Reply from 192.168.0.100: bytes=32 time<1ms TTL=64"), &rtt));
        QCOMPARE(rtt, 0.5);
        QVERIFY(parsePingOutput(QStringLiteral("64 bytes from 10.0.0.1: icmp_seq=1 ttl=64 time=3.41 ms"), &rtt));
        QCOMPARE(rtt, 3.41);
        // Localized Windows output still has TTL=.
        QVERIFY(parsePingOutput(QStringLiteral("Antwort von 10.0.0.1: Bytes=32 Zeit=5ms TTL=64"), &rtt));
        QCOMPARE(rtt, 5.0);
        QVERIFY(!parsePingOutput(QStringLiteral("Reply from 192.168.0.5: Destination host unreachable."), &rtt));
        QVERIFY(!parsePingOutput(QStringLiteral("Request timed out."), &rtt));

        QCOMPARE(classifyPing(false, 0, -1, false).level, Unknown);
        QCOMPARE(classifyPing(true, 100, -1, false).level, Error);
        QCOMPARE(classifyPing(true, 0, 20, true).level, Ok);
        QCOMPARE(classifyPing(true, 30, 20, true).level, Warn);
        QCOMPARE(classifyPing(true, 0, 400, true).level, Warn);
    }

    void system()
    {
        QCOMPARE(classifyDisk(0.5e9, 100e9).level, Error);
        QCOMPARE(classifyDisk(3e9, 100e9).level, Warn);
        QCOMPARE(classifyDisk(50e9, 100e9).level, Ok);
        QCOMPARE(classifyTemperature(60).level, Ok);
        QCOMPARE(classifyTemperature(85).level, Warn);
        QCOMPARE(classifyTemperature(96).level, Error);
        QCOMPARE(classifySignal(-55).level, Ok);
        QCOMPARE(classifySignal(-80).level, Warn);
        QCOMPARE(classifySignal(-90).level, Error);
        QVERIFY(classifySignal(-55).text.contains(QStringLiteral("90%")));
        QCOMPARE(classifyMemory(0.5e9, 8e9).level, Warn);
        QCOMPARE(classifyMemory(4e9, 8e9).level, Ok);
    }

    void worstOrdering()
    {
        QCOMPARE(worst(Ok, Warn), Warn);
        QCOMPARE(worst(Error, Warn), Error);
        QCOMPARE(worst(Ok, Info), Ok);
        QCOMPARE(worst(Unknown, Ok), Ok);
        QCOMPARE(worst(Unknown, Info), Unknown);
    }
};

QTEST_GUILESS_MAIN(TarHealthLogicTest)
#include "TarHealthLogicTest.moc"
