#include <QtTest/QtTest>

#include <limits>

#include "TarBatteryGuardLogic.h"

using namespace TarBatteryGuardLogic;

class TarBatteryGuardLogicTest : public QObject
{
    Q_OBJECT

private slots:
    void locksAtOrBelow22AfterTwoSamples()
    {
        State s;
        update(s, true, 22.0);
        QVERIFY(!s.locked);     // one sample can be a glitch
        update(s, true, 21.9);
        QVERIFY(s.locked);
    }

    void staysUnlockedAbove22()
    {
        State s;
        for (int i = 0; i < 10; i++) {
            update(s, true, 22.1);
        }
        QVERIFY(!s.locked);
    }

    void unlocksOnlyAfterSustainedRecovery()
    {
        State s;
        update(s, true, 21.5);
        update(s, true, 21.5);
        QVERIFY(s.locked);
        for (int i = 0; i < 10; i++) {
            update(s, true, 22.2);  // above the lock voltage but inside the hysteresis band
        }
        QVERIFY(s.locked);
        for (int i = 0; i < kUnlockSamples - 1; i++) {
            update(s, true, 24.0);
        }
        QVERIFY(s.locked);
        update(s, true, 24.0);
        QVERIFY(!s.locked);
    }

    void invalidReadingsKeepTheState()
    {
        State s;
        update(s, true, 0.0);   // no battery sensor yet
        update(s, true, std::numeric_limits<double>::quiet_NaN());
        QVERIFY(!s.locked);
        update(s, true, 21.0);
        update(s, true, 21.0);
        update(s, true, std::numeric_limits<double>::quiet_NaN());
        QVERIFY(s.locked);
    }

    void disconnectClearsTheLock()
    {
        State s;
        update(s, true, 21.0);
        update(s, true, 21.0);
        update(s, false, 21.0);
        QVERIFY(!s.locked);
    }

    void blocksCommandsButNotDisarm()
    {
        QVERIFY(isBlocked(76, 400, 1.0f));      // arm
        QVERIFY(!isBlocked(76, 400, 0.0f));     // disarm
        QVERIFY(isBlocked(76, 176, 0.0f));      // DO_SET_MODE
        QVERIFY(isBlocked(75, 192, 0.0f));      // DO_REPOSITION
        QVERIFY(!isBlocked(76, 512, 0.0f));     // REQUEST_MESSAGE
        QVERIFY(isBlocked(69, 0, 0.0f));        // MANUAL_CONTROL
        QVERIFY(isBlocked(11, 0, 0.0f));        // SET_MODE
        QVERIFY(isBlocked(23, 0, 0.0f));        // PARAM_SET
        QVERIFY(isBlocked(73, 0, 0.0f));        // MISSION_ITEM_INT
        QVERIFY(!isBlocked(0, 0, 0.0f));        // HEARTBEAT
        QVERIFY(!isBlocked(21, 0, 0.0f));       // PARAM_REQUEST_LIST
        QVERIFY(!isBlocked(43, 0, 0.0f));       // MISSION_REQUEST_LIST
    }
};

QTEST_APPLESS_MAIN(TarBatteryGuardLogicTest)
#include "TarBatteryGuardLogicTest.moc"
