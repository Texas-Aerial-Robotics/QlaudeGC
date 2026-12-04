#pragma once

#include <atomic>

#include <QtCore/QElapsedTimer>
#include <QtCore/QLoggingCategory>
#include <QtCore/QObject>
#include <QtCore/QTimer>

#include "MAVLinkLib.h"
#include "TarBatteryGuardLogic.h"

class Vehicle;

Q_DECLARE_LOGGING_CATEGORY(TarBatteryGuardLog)

/// UGV low-battery lockout. While the UGV's battery is at or below 22 V, QGC shows a full-screen warning
/// (TarBatteryGuardOverlay.qml) and refuses to send the UGV anything that makes it act: arming, mode changes,
/// manual control, setpoints, mission and parameter writes. Disarming stays possible. The UAV is not affected.
///
/// The UGV is the connected rover (or the vehicle on a ugv-* comm link). Its battery voltage is sampled once a
/// second; see TarBatteryGuardLogic for the thresholds.
class TarBatteryGuard : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool   locked        READ locked         NOTIFY changed)
    Q_PROPERTY(double voltage       READ voltage        NOTIFY changed)   ///< last valid UGV voltage, NaN if none
    Q_PROPERTY(double lockVolts     READ lockVolts      CONSTANT)
    Q_PROPERTY(bool   ugvArmed      READ ugvArmed       NOTIFY changed)
    Q_PROPERTY(bool   acknowledged  READ acknowledged   WRITE setAcknowledged NOTIFY changed)

public:
    explicit TarBatteryGuard(QObject *parent = nullptr);

    void init();

    bool locked() const { return _state.locked; }
    double voltage() const { return _voltage; }
    double lockVolts() const { return TarBatteryGuardLogic::kLockVolts; }
    bool ugvArmed() const { return _ugvArmed; }
    bool acknowledged() const { return _acknowledged; }
    void setAcknowledged(bool acknowledged);

    /// Disarms the UGV (allowed while locked).
    Q_INVOKABLE void disarmUgv();

    /// Called from Vehicle's send path, on any thread. False = do not send.
    bool outgoingMessageAllowedThreadSafe(const Vehicle *vehicle, const mavlink_message_t &message);

signals:
    void changed();

private:
    void _sample();
    void _reportBlocked();
    static Vehicle *_findUgv();

    static constexpr int kSampleIntervalMs = 1000;
    static constexpr qint64 kBlockedMessageIntervalMs = 5000;

    TarBatteryGuardLogic::State _state;
    double _voltage;
    bool _ugvArmed = false;
    bool _acknowledged = false;
    std::atomic<int> _lockedVehicleId{0};   ///< MAVLink system id of the locked UGV, 0 = not locked
    std::atomic<bool> _blockedPending{false};
    QElapsedTimer _lastBlockedMessage;
    QTimer _timer;
};
