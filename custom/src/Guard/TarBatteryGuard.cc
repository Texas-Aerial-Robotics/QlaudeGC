#include "TarBatteryGuard.h"

#include <cmath>
#include <limits>

#include "AppMessages.h"
#include "BatteryFactGroupListModel.h"
#include "Fact.h"
#include "MultiVehicleManager.h"
#include "QGCLoggingCategory.h"
#include "QmlObjectListModel.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"

QGC_LOGGING_CATEGORY(TarBatteryGuardLog, "Custom.TarBatteryGuard")

TarBatteryGuard::TarBatteryGuard(QObject *parent)
    : QObject(parent)
    , _voltage(std::numeric_limits<double>::quiet_NaN())
{
    _timer.setInterval(kSampleIntervalMs);
    (void) connect(&_timer, &QTimer::timeout, this, &TarBatteryGuard::_sample);
}

void TarBatteryGuard::init()
{
    _timer.start();
}

void TarBatteryGuard::setAcknowledged(bool acknowledged)
{
    if (acknowledged != _acknowledged) {
        _acknowledged = acknowledged;
        emit changed();
    }
}

Vehicle *TarBatteryGuard::_findUgv()
{
    MultiVehicleManager *mvm = MultiVehicleManager::instance();
    QmlObjectListModel *vehicles = mvm ? mvm->vehicles() : nullptr;
    for (int i = 0; vehicles && i < vehicles->count(); i++) {
        Vehicle *vehicle = qobject_cast<Vehicle *>(vehicles->get(i));
        if (!vehicle) {
            continue;
        }
        const VehicleLinkManager *links = vehicle->vehicleLinkManager();
        if (vehicle->rover() || (links && links->primaryLinkName().startsWith(QStringLiteral("ugv-"), Qt::CaseInsensitive))) {
            return vehicle;
        }
    }
    return nullptr;
}

void TarBatteryGuard::_sample()
{
    Vehicle *ugv = _findUgv();
    double volts = std::numeric_limits<double>::quiet_NaN();
    QmlObjectListModel *batteries = ugv ? ugv->batteries() : nullptr;
    for (int i = 0; batteries && i < batteries->count(); i++) {
        auto *battery = qobject_cast<BatteryFactGroup *>(batteries->get(i));
        Fact *fact = battery ? battery->voltage() : nullptr;
        const double v = fact ? fact->rawValue().toDouble() : std::numeric_limits<double>::quiet_NaN();
        // Several batteries: the lowest valid one decides.
        if (std::isfinite(v) && v >= TarBatteryGuardLogic::kMinValidVolts && !(v >= volts)) {
            volts = v;
        }
    }

    const bool wasLocked = _state.locked;
    TarBatteryGuardLogic::update(_state, ugv != nullptr, volts);
    _lockedVehicleId.store((_state.locked && ugv) ? ugv->id() : 0);

    const double shown = ugv ? (std::isfinite(volts) ? volts : _voltage) : std::numeric_limits<double>::quiet_NaN();
    const bool armed = ugv && ugv->armed();
    bool notify = (wasLocked != _state.locked) || (armed != _ugvArmed)
                  || (std::isfinite(shown) != std::isfinite(_voltage))
                  || (std::isfinite(shown) && std::abs(shown - _voltage) >= 0.01);
    _voltage = shown;
    _ugvArmed = armed;
    if (wasLocked != _state.locked) {
        _acknowledged = false;  // every new lock shows the full-screen warning again
        qCWarning(TarBatteryGuardLog) << (_state.locked ? "UGV locked: battery" : "UGV unlocked: battery") << volts << "V";
    }
    if (_blockedPending.exchange(false)) {
        _reportBlocked();
    }
    if (notify) {
        emit changed();
    }
}

void TarBatteryGuard::_reportBlocked()
{
    if (_lastBlockedMessage.isValid() && _lastBlockedMessage.elapsed() < kBlockedMessageIntervalMs) {
        return;
    }
    _lastBlockedMessage.start();
    QGC::showAppMessage(tr("UGV battery is at or below %1 V. Commands to the UGV are blocked (disarming is still allowed). "
                           "Charge or swap the battery.").arg(TarBatteryGuardLogic::kLockVolts, 0, 'f', 1),
                        tr("UGV battery low"));
}

void TarBatteryGuard::disarmUgv()
{
    if (Vehicle *ugv = _findUgv()) {
        ugv->setArmed(false, true);
    }
}

bool TarBatteryGuard::outgoingMessageAllowedThreadSafe(const Vehicle *vehicle, const mavlink_message_t &message)
{
    const int lockedId = _lockedVehicleId.load();
    if (lockedId == 0 || !vehicle || vehicle->id() != lockedId) {
        return true;
    }
    unsigned command = 0;
    float param1 = 0.0f;
    if (message.msgid == MAVLINK_MSG_ID_COMMAND_LONG) {
        command = mavlink_msg_command_long_get_command(&message);
        param1 = mavlink_msg_command_long_get_param1(&message);
    } else if (message.msgid == MAVLINK_MSG_ID_COMMAND_INT) {
        command = mavlink_msg_command_int_get_command(&message);
        param1 = mavlink_msg_command_int_get_param1(&message);
    }
    if (!TarBatteryGuardLogic::isBlocked(message.msgid, command, param1)) {
        return true;
    }
    _blockedPending.store(true);    // reported from the sampling timer, on the guard's thread
    return false;
}
