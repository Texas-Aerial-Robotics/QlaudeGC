#include "TarBatteryGuardLogic.h"

#include <cmath>

namespace TarBatteryGuardLogic {

void update(State &state, bool connected, double volts)
{
    if (!connected) {
        state = State();
        return;
    }
    if (!std::isfinite(volts) || volts < kMinValidVolts) {
        return;
    }
    if (volts <= kLockVolts) {
        state.highCount = 0;
        if (++state.lowCount >= kLockSamples) {
            state.locked = true;
        }
    } else {
        state.lowCount = 0;
        if (volts > kUnlockVolts) {
            if (++state.highCount >= kUnlockSamples) {
                state.locked = false;
            }
        } else {
            state.highCount = 0;
        }
    }
}

bool isBlocked(unsigned msgId, unsigned command, float param1)
{
    switch (msgId) {
    case 75:    // COMMAND_INT
    case 76:    // COMMAND_LONG
        switch (command) {
        case 400:   // MAV_CMD_COMPONENT_ARM_DISARM: disarming stays possible
            return param1 != 0.0f;
        case 185:   // MAV_CMD_DO_FLIGHTTERMINATION
        case 511:   // MAV_CMD_SET_MESSAGE_INTERVAL
        case 512:   // MAV_CMD_REQUEST_MESSAGE
        case 519:   // MAV_CMD_REQUEST_PROTOCOL_VERSION
        case 520:   // MAV_CMD_REQUEST_AUTOPILOT_CAPABILITIES
            return false;
        default:
            return true;
        }
    case 11:    // SET_MODE
    case 23:    // PARAM_SET
    case 38:    // MISSION_WRITE_PARTIAL_LIST
    case 39:    // MISSION_ITEM
    case 41:    // MISSION_SET_CURRENT
    case 44:    // MISSION_COUNT
    case 45:    // MISSION_CLEAR_ALL
    case 69:    // MANUAL_CONTROL
    case 70:    // RC_CHANNELS_OVERRIDE
    case 73:    // MISSION_ITEM_INT
    case 82:    // SET_ATTITUDE_TARGET
    case 84:    // SET_POSITION_TARGET_LOCAL_NED
    case 86:    // SET_POSITION_TARGET_GLOBAL_INT
    case 126:   // SERIAL_CONTROL
    case 139:   // SET_ACTUATOR_CONTROL_TARGET
    case 323:   // PARAM_EXT_SET
        return true;
    default:
        return false;
    }
}

} // namespace TarBatteryGuardLogic
