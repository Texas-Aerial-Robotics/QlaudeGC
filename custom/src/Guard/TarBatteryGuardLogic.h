#pragma once

/// Pure logic of the UGV low-battery lockout (no QGC dependencies, unit tested).
namespace TarBatteryGuardLogic {

constexpr double kLockVolts = 22.0;     ///< locked at or below this
constexpr double kUnlockVolts = 22.3;   ///< unlocked again above this (hysteresis against load sag flicker)
constexpr int kLockSamples = 2;         ///< consecutive 1 s samples at or below kLockVolts before locking
constexpr int kUnlockSamples = 5;       ///< consecutive 1 s samples above kUnlockVolts before unlocking
constexpr double kMinValidVolts = 1.0;  ///< readings below this are "no battery sensor", not an empty battery

/// Lock state across 1 s voltage samples.
struct State
{
    bool locked = false;
    int lowCount = 0;
    int highCount = 0;
};

/// Feeds one sample. `connected` false (no UGV) clears the lock; an invalid voltage (NaN, < kMinValidVolts)
/// keeps the current state.
void update(State &state, bool connected, double volts);

/// True if an outgoing MAVLink message must not be sent to a locked vehicle. Commands that make the vehicle
/// act (arm, mode changes, manual control, setpoints, mission and parameter writes, the shell) are blocked;
/// disarming, flight termination and read-only requests are not. For COMMAND_LONG / COMMAND_INT pass the
/// command id and param1; otherwise they are ignored.
bool isBlocked(unsigned msgId, unsigned command, float param1);

} // namespace TarBatteryGuardLogic
