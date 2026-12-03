/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
//
// Door Opener
//
// Rob Dobson 2013-2022
//
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>
#include "Logger.h"
#include "RaftArduino.h"
#include "DebounceButton.h"
#include "RaftUtils.h"
#include "RaftJsonNVS.h"
#include "SimpleMovingAverage.h"
#include "OpenerStatus.h"
#include "MotorMechanism.h"
#include "StateChangeDetector.h"

class DeviceManager;

class DoorOpener : public OpenerStatus
{
public:
    // Constructor and destructor
    DoorOpener(RaftJsonNVS& nvsData);
    virtual ~DoorOpener();

    // Setup
    void setup(DeviceManager* pDevMan, RaftJsonIF& config);

    // Service
    void loop();

    // Open/Close door
    void startDoorOpening(String debugStr);
    void startDoorClosing(String debugStr);

    // Stop and disable door
    void doorStopAndDisable(String debugStr);

    // Move door to specified angle
    void debugMoveToAngle(int32_t angleDegs);

    // Status
    String getStatusJSON(bool includeBraces) const;
    void getStatusHash(std::vector<uint8_t>& stateHash);

private:
    // Motor mechanism
    MotorMechanism _motorMechanism;

    // State change detector for conservatory PIR
    StateChangeDetector _consvPIRChangeDetector;

    // Conservatory button and PIR pins
    int _conservatoryButtonPin = -1;
    int _consvPirSensePin = -1;

    // Kitchen PIR current level
    bool _isKitchenPIRActive = false;

    // Door angles for open and closed positions (degrees)
    int32_t _doorOpenAngleDegs = 120;
    int32_t _doorClosedAngleDegs = 0;

    // Door timing - time to open and time to remain open
    static const uint32_t DEFAULT_DOOR_REMAIN_OPEN_TIME_SECS = 30;
    static const uint32_t DEFAULT_DOOR_TIME_TO_OPEN_SECS = 8;
    uint32_t _doorRemainOpenTimeSecs = DEFAULT_DOOR_REMAIN_OPEN_TIME_SECS;
    uint32_t _doorTimeToOpenSecs = DEFAULT_DOOR_TIME_TO_OPEN_SECS;
    static const int32_t DOOR_CLOSED_ANGLE_TOLERANCE_DEGS = 2;
    static const int32_t DOOR_OPEN_ANGLE_TOLERANCE_DEGS = 5;

    // Two-stage close: the last few degrees need more force (friction between the door and the jamb) so the
    // close runs at normal speed/current to _closeFinalDegs short of closed, then a final approach at a lower
    // speed (more stepper torque) and higher current, aimed _closeOvershootDegs past the closed angle (fully shut
    // reads a few degrees beyond the configured closed angle). Current is restored when the close ends
    float _normalMotorCurrentAmps = 0.25f;
    float _closeFinalDegs = 10.0f;
    float _closeFinalSpeedDegsPerSec = 6.0f;
    float _closeFinalCurrentAmps = 0.4f;
    float _closeOvershootDegs = 4.0f;
    // Force cutoff for the final stage (pushing against the jamb friction reads ~8N) - the normal threshold
    // applies to the rest of the travel
    float _normalForceThresholdN = 8.0f;
    float _closeFinalForceThresholdN = 12.0f;
    bool _closingFinalStage = false;
    bool _finalCurrentApplied = false;
    void startCloseFinalStage(const String& debugMsg);
    void restoreNormalCurrent();   // also restores the normal force threshold

    // Motion is treated as finished when the motor has been idle this long
    static const uint32_t MOTION_IDLE_MS = 500;

    // Fast moves come up short (overnight logs: opens stopped ~6.5 degs short at 160.5 of 167, close stage 1
    // ~6.7 degs short) so a move that ends more than this short of the target is topped up from the measured angle
    static const uint32_t MAX_MOVE_CORRECTIONS = 2;
    static constexpr float MOVE_CORRECTION_MIN_DEGS = 3.0f;
    uint32_t _moveCorrections = 0;

    // Obstruction handling. A close that stops short of closed, or a move stopped by the force cutoff, puts the
    // door in DOOR_STATE_OBSTRUCTED. Once the door has been still for the settle time (shorter after a close
    // that stopped short, longer after the force cutoff - someone may be holding the door) the close is retried,
    // at most MAX_CLOSE_RETRIES times (and only if in or out is enabled). Then it stays Obstructed until the door
    // is moved to closed or open by hand, or a trigger opens it
    static const uint32_t MAX_CLOSE_RETRIES = 2;
    static const uint32_t OBSTRUCTED_RETRY_SETTLE_MS = 5000;
    static const uint32_t OBSTRUCTED_FORCE_SETTLE_MS = 10000;
    static constexpr float OBSTRUCTED_STILL_DEGS = 1.0f;
    uint32_t _closeRetries = 0;
    uint32_t _obstructedSettleMs = OBSTRUCTED_RETRY_SETTLE_MS;
    float _obstructedLastAngleDegs = 0;
    uint32_t _obstructedStillSinceMs = 0;
    bool _obstructedGaveUp = false;

    // Conservatory button
    DebounceButton _conservatoryButton;

    // State change timing
    uint32_t _lastStateChangeMs = 0;
    std::vector<uint8_t> _lastStateHash;
    static const uint32_t MIN_TIME_BETWEEN_STATE_HASH_CHANGES_MS = 330;

    // Debug
    uint32_t _debugLastDisplayMs = 0;

    // Helpers
    void clear();
    void serviceDoorState();
    void enterObstructed(bool forceStop, const String& debugMsg);
    void onConservatoryButtonPressed(int isActive, uint32_t timeSinceLastPressMs, uint16_t repeatCount);
    void onConservatoryPIRChanged(bool isActive, uint32_t timeSinceLastChange);
    void onKitchenPIRChanged(bool isActive);
    void onOpenCloseToggleChanged(bool isActive);
    float calcDoorMoveSpeedDegsPerSec(float angleDegs, float timeSecs) const;
    float calcDegreesFromClosed(float measuredAngleDegrees) const;
    uint32_t calcTimeBeforeCloseSecs() const;
};
