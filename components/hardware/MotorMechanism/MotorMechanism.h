/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
//
// Motor and Angle Sensor
//
// Rob Dobson 2013-2023
//
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Logger.h"
#include "RaftArduino.h"
#include "MotorControl.h"
#include "BusSerial.h"
#include "MovingRate.h"
#include "SimpleMovingAverage.h"
#include "RaftUtils.h"
#include "DeviceManager.h"

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// @note The MotorMechanism class handles the motor, angle sensor and force sensor to provide absolute angle
// selection and motor disablement when force threshold is exceeded. See README for more details.

class MotorMechanism
{
public:
    // Constructor and destructor
    MotorMechanism();
    virtual ~MotorMechanism();

    // Setup
    void setup(DeviceManager* pDevMan, RaftJsonIF& config);

    // Service
    void loop();

    // Motor move speed
    void setMotorSpeedFromDegreesAndSecs(float angleDegs, float timeSecs)
    {
        _reqMotorSpeedDegsPerSec = calcMoveSpeedDegsPerSec(angleDegs, timeSecs);
        LOG_I(MODULE_PREFIX, "setMotorSpeedFromDegreesAndSecs angleDegs %f timeSecs %f speedDegsPerSec %f",
              angleDegs, timeSecs, _reqMotorSpeedDegsPerSec);
    }
    float getMotorSpeedDegsPerSec() { return _reqMotorSpeedDegsPerSec; }

    // Set motor max current
    void setMaxMotorCurrentAmps(float maxMotorCurrentAmps);

    // Set motor on time after move
    void setMotorOnTimeAfterMoveSecs(float motorOnTimeAfterMoveSecs);

    // Motor force offset and threshold
    void setForceOffsetAndThreshold(float forceOffsetN, float forceThresholdN)
    {
        _forceOffsetN = forceOffsetN;
        _forceThresholdN = forceThresholdN;
        LOG_I(MODULE_PREFIX, "setForceOffsetAndThreshold forceOffsetN %.2f forceThresholdN %.2f",
              forceOffsetN, forceThresholdN);
    }
    void setForceThresholdN(float forceThresholdN) { _forceThresholdN = forceThresholdN; }

    // Backlash (slack in the drive between the motor and the door): a move that reverses direction loses this
    // much before the door moves, so it is added to such moves. Measured 6.6degs on the conservatory opener
    void setBacklashDegs(float backlashDegs) { _backlashDegs = backlashDegs; }
    // Record that the slack is taken up in a direction (e.g. after the motor has pushed the door against the frame)
    void setSlackDirn(int dirn) { _lastMoveDirn = dirn; }
    float getForceOffsetN() const { return _forceOffsetN; }
    float getForceThresholdN() const { return _forceThresholdN; }

    // Move to angle in degrees (pass 0 as speed to use default speed)
    void moveToAngleDegs(float angleDegrees, float movementSpeedDegreesPerSec = 0);

    // Stop
    void stop();

    // Is motor active
    bool isMotorActive() const;

    // Get measured angle
    float getMeasuredAngleDegs() const;

    // Get measured angular speed
    float getMeasuredAngularSpeedDegsPerSec() const;

    // Check if angle is within tolerance of target
    bool isNearTargetAngle(float targetAngleDegs, float posToleranceDegs, float negToleranceDegs) const;

    // Check if motor has stopped for more than a given time (ms)
    bool isStoppedForTimeMs(uint32_t timeMs, float expectedMotorSpeedDegsPerSec = 0) const;

    // Check if the motor has been idle (no motion in progress) for at least timeMs since the last move started
    bool isMotionIdleForMs(uint32_t timeMs) const
    {
        return !isMotorActive() && Raft::isTimeout(millis(), _lastMotorActiveMs, timeMs);
    }

    // Check (and clear) whether the force cutoff has stopped the motor since the last move started
    bool getAndClearForceStopEvent()
    {
        bool wasStopped = _forceStopEvent;
        _forceStopEvent = false;
        return wasStopped;
    }

    // Get measured force
    float getMeasuredForceN() const
    {
        return _rawForceN - _forceOffsetN;
    }

    // Get raw force
    float getRawForceN() const
    {
        return _rawForceN;
    }

private:
    // Device manager
    DeviceManager* _pDevMan = nullptr;

    // Semaphore for angle updates
    SemaphoreHandle_t _angleUpdateSemaphore = nullptr;

    // Requested motor speed degrees per second
    float _reqMotorSpeedDegsPerSec = 5;

    // Time of last motor stopped check
    uint32_t _lastMotorStoppedCheckTimeMs = 0;

    // Measured door angle and speed degrees per second (protected by semaphore)
    float _measuredDoorAngleDegs = 0;
    MovingRate<5, float, float> _measuredDoorSpeedDegsPerSec;

    // Raw force (newtons) - short moving average of the samples, for display
    float _rawForceN = 0;
    SimpleMovingAverage<5, float, float> _rawForceAvg;

    // Force cutoff: consecutive samples over the threshold needed to stop the motor, and a flag set when it does
    static const uint32_t FORCE_TRIP_SAMPLES = 2;
    uint32_t _forceOverThresholdCount = 0;
    volatile bool _forceStopEvent = false;

    // Time the motor was last active (or a move was started)
    uint32_t _lastMotorActiveMs = 0;

    // Force offset and threshold (newtons)
    float _forceOffsetN = 0;
    float _forceThresholdN = 5;

    // Backlash compensation - direction of the last move (+1/-1, 0 = unknown, e.g. after boot or a stop, when the
    // door may have been moved by hand so the slack could be on either side)
    float _backlashDegs = 0;
    int _lastMoveDirn = 0;

    // Decode state
    RaftBusDeviceDecodeState _decodeStateAs5600;
    RaftBusDeviceDecodeState _decodeStateHX711;

    // Calculate move speed degs per sec
    float calcMoveSpeedDegsPerSec(float angleDegs, float timeSecs) const;

    // Get motor device
    RaftDevice* getMotorDevice() const
    {
        // Get motor device
        if (!_pDevMan)
            return nullptr;
        RaftDevice* pMotor = _pDevMan->getDevice("MotorControl");
        if (!pMotor)
            return nullptr;
        return pMotor;
    }

    // Debug
    static constexpr const char *MODULE_PREFIX = "MotorMechanism";
    uint32_t _debugLastPrintTimeMs = 0;
    uint32_t _debugCount = 0;
};