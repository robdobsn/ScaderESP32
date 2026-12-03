/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
//
// Door Opener
//
// Rob Dobson 2013-2022
//
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#include "DoorOpener.h"
#include "ConfigPinMap.h"
#include "MotorControl.h"
#include "DeviceManager.h"

#define DEBUG_DOOR_OPENER_STATUS_RATE_MS 5000

static const char* MODULE_PREFIX = "DoorOpener";

DoorOpener::DoorOpener(RaftJsonNVS& nvsData) :
    OpenerStatus(nvsData),
    _consvPIRChangeDetector(std::bind(&DoorOpener::onConservatoryPIRChanged, this, std::placeholders::_1, std::placeholders::_2))
{
}

DoorOpener::~DoorOpener()
{
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
/// Setup
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void DoorOpener::setup(DeviceManager* pDevMan, RaftJsonIF& config)
{
    // Setup motor and angle sensor
    RaftJsonPrefixed motorMechanismConfig(config, "MotorMechanism");
    _motorMechanism.setup(pDevMan, motorMechanismConfig);

    // Configure conservatory button and PIR GPIO pins
    ConfigPinMap::PinDef gpioPins[] = {
        ConfigPinMap::PinDef("consvButtonPin", ConfigPinMap::GPIO_INPUT_PULLUP, &_conservatoryButtonPin),
        ConfigPinMap::PinDef("consvPirPin", ConfigPinMap::GPIO_INPUT_PULLDOWN, &_consvPirSensePin)
    };
    ConfigPinMap::configMultiple(config, gpioPins, sizeof(gpioPins) / sizeof(gpioPins[0]));

    // Setup conservatory button
    _conservatoryButton.setup(_conservatoryButtonPin, true, 0, 
                std::bind(&DoorOpener::onConservatoryButtonPressed, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3),
                DebounceButton::DEFAULT_PIN_DEBOUNCE_MS,
                5000);

    // Setup conservatory PIR change detector
    _consvPIRChangeDetector.setup(true);

    // Move and open times
    _doorTimeToOpenSecs = config.getLong("DoorTimeToOpenSecs", DEFAULT_DOOR_TIME_TO_OPEN_SECS);
    _doorRemainOpenTimeSecs = config.getLong("DoorRemainOpenTimeSecs", DEFAULT_DOOR_REMAIN_OPEN_TIME_SECS);
    
    // Get open and closed door angles
    _doorClosedAngleDegs = config.getLong("DoorClosedAngleDegs", 0);
    _doorOpenAngleDegs = config.getLong("DoorOpenAngleDegs", 0);

    // Get motor on time after move (secs)
    float motorOnTimeAfterMoveSecs = config.getDouble("MotorOnTimeAfterMoveSecs", 0.0);

    // Get motor current threshold
    float maxMotorCurrentAmps = config.getDouble("MaxMotorCurrentAmps", 0.1);
    _normalMotorCurrentAmps = maxMotorCurrentAmps;

    // Two-stage close (see DoorOpener.h)
    _closeFinalDegs = config.getDouble("CloseFinalDegs", _closeFinalDegs);
    _closeFinalSpeedDegsPerSec = config.getDouble("CloseFinalSpeedDegsPerSec", _closeFinalSpeedDegsPerSec);
    _closeFinalCurrentAmps = config.getDouble("CloseFinalCurrentAmps", _closeFinalCurrentAmps);
    _closeOvershootDegs = config.getDouble("CloseOvershootDegs", _closeOvershootDegs);

    // Force offset
    float forceOffsetN = config.getDouble("ForceOffsetN", 0.0);
    float forceThresholdN = config.getDouble("ForceThresholdN", 0.0);
    _normalForceThresholdN = forceThresholdN;
    _closeFinalForceThresholdN = config.getDouble("CloseFinalForceThresholdN", _closeFinalForceThresholdN);

    // Read from non-volatile storage
    readFromNVS();

    // Set motor speed and force offset/threshold
    _motorMechanism.setMotorSpeedFromDegreesAndSecs(std::abs(_doorOpenAngleDegs - _doorClosedAngleDegs), _doorTimeToOpenSecs);
    _motorMechanism.setMaxMotorCurrentAmps(maxMotorCurrentAmps);
    _motorMechanism.setMotorOnTimeAfterMoveSecs(motorOnTimeAfterMoveSecs);
    _motorMechanism.setForceOffsetAndThreshold(forceOffsetN, forceThresholdN);
    _motorMechanism.setBacklashDegs(config.getDouble("BacklashDegs", 6.5));

    // Debug
    // // LOG_I(MODULE_PREFIX, "setup HBridgeEn=%d HBridgePhase=%d HBridgeVissen=%d", _hBridgeEn, _hBridgePhase, _hBridgeVissen);
    LOG_I(MODULE_PREFIX, "setup buttonPin %d consvPIRPin %d forceOffsetN %.2f forceThresholdN %.2f",
                _conservatoryButtonPin, _consvPirSensePin, forceOffsetN, forceThresholdN);
    LOG_I(MODULE_PREFIX, "setup DoorClosedAngle %ddegs DoorOpenAngle %ddegs DoorTimeToOpen %ds DoorRemainOpenTime %ds DoorMoveSpeed %.2fdegs/s", 
                _doorClosedAngleDegs, _doorOpenAngleDegs, _doorTimeToOpenSecs, _doorRemainOpenTimeSecs, 
                _motorMechanism.getMotorSpeedDegsPerSec());
    LOG_I(MODULE_PREFIX, "setup close final stage last %.1fdegs speed %.1fdegs/s current %.2fA (normal %.2fA) overshoot %.1fdegs forceThreshold %.1fN",
                _closeFinalDegs, _closeFinalSpeedDegsPerSec, _closeFinalCurrentAmps, _normalMotorCurrentAmps, _closeOvershootDegs,
                _closeFinalForceThresholdN);
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// service
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void DoorOpener::loop()
{
    // Service motor and angle sensor
    _motorMechanism.loop();

    // Service the conservatory button
    _conservatoryButton.loop();

    // Service the conservatory PIR change detector
    _consvPIRChangeDetector.service(digitalRead(_consvPirSensePin) != 0);
    
    // Handle kitchen PIR state changes
    bool kitchenPIRValue = false;
    if (getKitchenPIRStateChangedAndClear(kitchenPIRValue))
    {
        LOG_I(MODULE_PREFIX, "service kitchenPIRValue %d", kitchenPIRValue);
        onKitchenPIRChanged(kitchenPIRValue);
    }

    // Handle open/close toggle state changes
    bool openCloseToggleValue = false;
    if (getOpenCloseToggleStateChangedAndClear(openCloseToggleValue))
    {
        LOG_I(MODULE_PREFIX, "service openCloseToggleValue %d", openCloseToggleValue);
        onOpenCloseToggleChanged(openCloseToggleValue);
    }

    // Service door state
    serviceDoorState();

    // Fully closed or open (however it got there) clears the close retries
    if ((getOpenerState() == DOOR_STATE_CLOSED) || (getOpenerState() == DOOR_STATE_OPEN))
        _closeRetries = 0;

    // The higher final-stage current only applies while closing
    if ((getOpenerState() != DOOR_STATE_CLOSING) && _finalCurrentApplied)
    {
        _closingFinalStage = false;
        restoreNormalCurrent();
    }

    // Update UI button label
    String buttonLabel;
    switch(getOpenerState())
    {
        case DOOR_STATE_CLOSED:
            buttonLabel = "Open";
            break;
        case DOOR_STATE_OPENING:
        case DOOR_STATE_CLOSING:
            buttonLabel = "Stop";
            break;
        case DOOR_STATE_AJAR:
        case DOOR_STATE_OPEN:
        case DOOR_STATE_OBSTRUCTED:
            buttonLabel = "Close";
            break;
    }
    uiModuleSetOpenCloseButtonLabel(buttonLabel);

    // Update UI module with angle, etc
    String uiStatusLineA = getOpenerStateStr(getOpenerState());
    uiStatusLineA += " " + String(calcDegreesFromClosed(_motorMechanism.getMeasuredAngleDegs()), 0) + "d";
    uiModuleSetStatusStr(1, uiStatusLineA);
    if (calcTimeBeforeCloseSecs() > 0)
    {
        String uiStatusLineB = "Close in ";
        uiStatusLineB += String((int)calcTimeBeforeCloseSecs()) + "s";
        uiModuleSetStatusStr(2, uiStatusLineB);
    }
    else
    {
        uiModuleSetStatusStr(2, "");
    }

    // Save to non-volatile storage
    saveToNVSIfRequired();

#ifdef DEBUG_DOOR_OPENER_STATUS_RATE_MS
    // Debug
    if (Raft::isTimeout(millis(), _debugLastDisplayMs, DEBUG_DOOR_OPENER_STATUS_RATE_MS))
    {
        _debugLastDisplayMs = millis();
        LOG_I(MODULE_PREFIX, "service angle %.1f speed %.2fdegs/sec state %s timeInState %ds", 
                _motorMechanism.getMeasuredAngleDegs(),
                _motorMechanism.getMeasuredAngularSpeedDegsPerSec(),
                getOpenerStateStr(getOpenerState()),
                (int)Raft::timeElapsed(millis(), getOpenerStateLastMs()) / 1000);
    }
#endif

}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Open/Close door
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void DoorOpener::startDoorOpening(String debugMsg)
{
    // A new opening (a trigger, button or API) starts afresh
    _closeRetries = 0;
    _moveCorrections = 0;
    _closingFinalStage = false;
    restoreNormalCurrent();

    // Initiate door opening
    _motorMechanism.moveToAngleDegs(_doorOpenAngleDegs);
    setOpenerState(DOOR_STATE_OPENING, debugMsg + " (go-to-angle " + String(_doorOpenAngleDegs) + ")");
}

void DoorOpener::startDoorClosing(String debugMsg)
{
    // Already within the final stage distance - go straight to the final approach
    float curAngleDegs = _motorMechanism.getMeasuredAngleDegs();
    if (calcDegreesFromClosed(curAngleDegs) <= _closeFinalDegs + 1)
    {
        startCloseFinalStage(debugMsg);
        return;
    }

    // First stage: normal speed and current to the start of the final approach
    float stageAngleDegs = _doorClosedAngleDegs < _doorOpenAngleDegs ?
                    _doorClosedAngleDegs + _closeFinalDegs : _doorClosedAngleDegs - _closeFinalDegs;
    _closingFinalStage = false;
    restoreNormalCurrent();
    _motorMechanism.moveToAngleDegs(stageAngleDegs);
    setOpenerState(DOOR_STATE_CLOSING, debugMsg + " (stage 1 go-to-angle " + String(stageAngleDegs, 1) + ")");
}

void DoorOpener::startCloseFinalStage(const String& debugMsg)
{
    // Final approach: slower (more torque) with more current, aimed past the closed angle so it pushes the door
    // fully shut against the jamb friction
    float finalAngleDegs = _doorClosedAngleDegs < _doorOpenAngleDegs ?
                    _doorClosedAngleDegs - _closeOvershootDegs : _doorClosedAngleDegs + _closeOvershootDegs;
    _closingFinalStage = true;
    if (_closeFinalCurrentAmps > 0)
        _motorMechanism.setMaxMotorCurrentAmps(_closeFinalCurrentAmps);
    if (_closeFinalForceThresholdN > 0)
        _motorMechanism.setForceThresholdN(_closeFinalForceThresholdN);
    _finalCurrentApplied = true;
    _motorMechanism.moveToAngleDegs(finalAngleDegs, _closeFinalSpeedDegsPerSec);
    setOpenerState(DOOR_STATE_CLOSING, debugMsg + " (final stage go-to-angle " + String(finalAngleDegs, 1) +
                " at " + String(_closeFinalSpeedDegsPerSec, 1) + "degs/s " + String(_closeFinalCurrentAmps, 2) + "A cutoff " + 
                String(_closeFinalForceThresholdN, 1) + "N)");
}

void DoorOpener::restoreNormalCurrent()
{
    if (!_finalCurrentApplied)
        return;
    if (_closeFinalCurrentAmps > 0)
        _motorMechanism.setMaxMotorCurrentAmps(_normalMotorCurrentAmps);
    _motorMechanism.setForceThresholdN(_normalForceThresholdN);
    _finalCurrentApplied = false;
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Stop and disable door
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void DoorOpener::doorStopAndDisable(String debugMsg)
{
    // WebUI command
    _motorMechanism.stop();
    _closingFinalStage = false;
    restoreNormalCurrent();
    setOpenerState(DOOR_STATE_AJAR, debugMsg);
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Move door to specified angle
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void DoorOpener::debugMoveToAngle(int32_t angleDegs)
{
    // Check if angle in range
    if (angleDegs < 30)
        angleDegs = 30;
    if (angleDegs > 300)
        angleDegs = 300;
    _motorMechanism.moveToAngleDegs(angleDegs);
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Conservatory button pressed
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void DoorOpener::onConservatoryButtonPressed(int isActive, uint32_t timeSinceLastPressMs, uint16_t repeatCount)
{
    // Debug
    LOG_I(MODULE_PREFIX, "onConservatoryButtonPressed %s", isActive ? "Y" : "N");

    // Handle new press
    if (isActive)
    {
        switch(getOpenerState())
        {
            case DOOR_STATE_AJAR:
            case DOOR_STATE_CLOSED:
            case DOOR_STATE_OBSTRUCTED:
                // When closed, ajar or obstructed - open fully
                startDoorOpening("onConservatoryButtonPressed door opening");
                break;
            case DOOR_STATE_OPENING:
            case DOOR_STATE_CLOSING:
                // When opening or closing - stop
                doorStopAndDisable("onConservatoryButtonPressed door stopped");
                break;
            case DOOR_STATE_OPEN:
                // When open - close
                startDoorClosing("onConservatoryButtonPressed door closing");
                break;
        }        
    }
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Conservatory PIR changed
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void DoorOpener::onConservatoryPIRChanged(bool isActive, uint32_t timeSinceLastChange)
{
    // Debug
    LOG_I(MODULE_PREFIX, "onConservatoryPIRChanged %s", isActive ? "Y" : "N");

    // Check for currently closed or ajar, PIR active and in enabled
    if (((getOpenerState() == DOOR_STATE_CLOSED) || (getOpenerState() == DOOR_STATE_AJAR) ||
            (getOpenerState() == DOOR_STATE_OBSTRUCTED)) && isActive && _inEnabled)
    {
        // Open the door
        startDoorOpening("onConservatoryPIRChanged door opening");
    }
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Kitchen PIR changed
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void DoorOpener::onKitchenPIRChanged(bool isActive)
{
    // Debug
    LOG_I(MODULE_PREFIX, "onKitchenPIRChanged %s", isActive ? "Y" : "N");

    // Check for currently closed or ajar, PIR active and out enabled
    if (((getOpenerState() == DOOR_STATE_CLOSED) || (getOpenerState() == DOOR_STATE_AJAR) ||
            (getOpenerState() == DOOR_STATE_OBSTRUCTED)) && isActive && _outEnabled)
    {
        // Open the door
        startDoorOpening("onKitchenPIRChanged door opening");
    }

    // Remember current state
    _isKitchenPIRActive = isActive;
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Open/Close toggle changed
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void DoorOpener::onOpenCloseToggleChanged(bool isActive)
{
    // Debug
    LOG_I(MODULE_PREFIX, "onOpenCloseToggleChanged %s", isActive ? "Y" : "N");

    // Handle the command based on current state
    switch(getOpenerState())
    {
        case DOOR_STATE_CLOSED:
            // When closed - open fully
            startDoorOpening("onOpenCloseToggleChanged door opening");
            break;
        case DOOR_STATE_OPENING:
        case DOOR_STATE_CLOSING:
            // When opening or closing - stop
            doorStopAndDisable("onOpenCloseToggleChanged door stopped");
            break;
        case DOOR_STATE_AJAR:
        case DOOR_STATE_OPEN:
        case DOOR_STATE_OBSTRUCTED:
            // When open, ajar or obstructed - close (a manual close gets the full number of retries)
            _closeRetries = 0;
            startDoorClosing("onOpenCloseToggleChanged door closing");
            break;
    }
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Service door state
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void DoorOpener::serviceDoorState()
{
    switch(getOpenerState())
    {
        case DOOR_STATE_AJAR:
            // Check if moved (manually) to open or closed positions
            if (_motorMechanism.isNearTargetAngle(_doorOpenAngleDegs, DOOR_OPEN_ANGLE_TOLERANCE_DEGS, -100))
                setOpenerState(DOOR_STATE_OPEN, "serviceDoorState door opened manually");
            else if (_motorMechanism.isNearTargetAngle(_doorClosedAngleDegs, 100, -DOOR_CLOSED_ANGLE_TOLERANCE_DEGS))
                setOpenerState(DOOR_STATE_CLOSED, "serviceDoorState door closed manually");
            // Check if maximum time in AJAR state exceeded
            else if (Raft::isTimeout(millis(), getOpenerStateLastMs(), _doorRemainOpenTimeSecs*1000))
            {
                // Check if in enabled
                if (_inEnabled || _outEnabled)
                {
                    startDoorClosing("serviceDoorState door ajar for " + String(_doorRemainOpenTimeSecs) + "s - closing");
                }
            }
            break;
        case DOOR_STATE_CLOSED:
            // Check if the door is opening (manually)
            if (!_motorMechanism.isNearTargetAngle(_doorClosedAngleDegs, 100, -DOOR_CLOSED_ANGLE_TOLERANCE_DEGS))
                setOpenerState(DOOR_STATE_AJAR, "serviceDoorState door opening manually - set to AJAR curAngle " + 
                            String(_motorMechanism.getMeasuredAngleDegs()) + " closedAngle " + String(_doorClosedAngleDegs) +
                            " tolerance pos +100 neg -1");
            break;
        case DOOR_STATE_OPENING:
            // Check if reached open position
            if (_motorMechanism.isNearTargetAngle(_doorOpenAngleDegs, DOOR_OPEN_ANGLE_TOLERANCE_DEGS, -100))
                setOpenerState(DOOR_STATE_OPEN, "serviceDoorState door at open pos");
            // Force cutoff stopped the motor - wait for the door to be left alone
            else if (_motorMechanism.getAndClearForceStopEvent())
                enterObstructed(true, "serviceDoorState force cutoff while opening");
            // The move finished (the motor's own busy flag, not a measured speed: the motor runs at its axis
            // maximum, which can be well below the requested speed) without reaching open
            else if (_motorMechanism.isMotionIdleForMs(MOTION_IDLE_MS))
            {
                // Came up short - top up the move from the measured angle
                float shortByDegs = std::abs(_doorOpenAngleDegs - _motorMechanism.getMeasuredAngleDegs());
                if ((_moveCorrections < MAX_MOVE_CORRECTIONS) && (shortByDegs > MOVE_CORRECTION_MIN_DEGS))
                {
                    _moveCorrections++;
                    LOG_I(MODULE_PREFIX, "serviceDoorState opening %.1fdegs short at %.1f - correction %d",
                                shortByDegs, _motorMechanism.getMeasuredAngleDegs(), _moveCorrections);
                    _motorMechanism.moveToAngleDegs(_doorOpenAngleDegs);
                }
                else
                {
                    setOpenerState(DOOR_STATE_AJAR, "serviceDoorState door stopped opening at " + 
                                String(_motorMechanism.getMeasuredAngleDegs(), 1));
                }
            }
            break;
        case DOOR_STATE_CLOSING:
            // Check if reached closed position - in the final stage the push (with the higher current) continues
            // until the move ends so the door is pushed fully shut against the jamb friction
            if (!_closingFinalStage && 
                        _motorMechanism.isNearTargetAngle(_doorClosedAngleDegs, 100, -DOOR_CLOSED_ANGLE_TOLERANCE_DEGS))
                setOpenerState(DOOR_STATE_CLOSED, "serviceDoorState door at closed pos");
            // Force cutoff in the final stage at the closed position is the door being pushed against the frame
            // (overnight logs: ~12.5N at ~97degs every close) - that is closed, not obstructed
            else if (_closingFinalStage &&
                        _motorMechanism.isNearTargetAngle(_doorClosedAngleDegs, 100, -DOOR_CLOSED_ANGLE_TOLERANCE_DEGS) &&
                        _motorMechanism.getAndClearForceStopEvent())
            {
                // The motor pushed the door against the frame so the slack is on the closing side (the force stop
                // clears this as the slack is unknown after other stops)
                _motorMechanism.setSlackDirn(_doorClosedAngleDegs < _doorOpenAngleDegs ? -1 : 1);
                setOpenerState(DOOR_STATE_CLOSED, "serviceDoorState door pushed closed at " + 
                            String(_motorMechanism.getMeasuredAngleDegs(), 1));
            }
            // Force cutoff stopped the motor - wait for the door to be left alone
            else if (_motorMechanism.getAndClearForceStopEvent())
                enterObstructed(true, "serviceDoorState force cutoff while closing" + 
                            String(_closingFinalStage ? " (final stage)" : ""));
            // The first stage finished - start the final approach
            else if (!_closingFinalStage && _motorMechanism.isMotionIdleForMs(MOTION_IDLE_MS))
                startCloseFinalStage("serviceDoorState close stage 1 done at " + 
                            String(_motorMechanism.getMeasuredAngleDegs(), 1));
            // The final approach finished at closed
            else if (_motorMechanism.isMotionIdleForMs(MOTION_IDLE_MS) && 
                        _motorMechanism.isNearTargetAngle(_doorClosedAngleDegs, 100, -DOOR_CLOSED_ANGLE_TOLERANCE_DEGS))
                setOpenerState(DOOR_STATE_CLOSED, "serviceDoorState door closed at " + 
                            String(_motorMechanism.getMeasuredAngleDegs(), 1));
            // The final approach finished short of closed (e.g. a small obstruction)
            else if (_motorMechanism.isMotionIdleForMs(MOTION_IDLE_MS))
                enterObstructed(false, "serviceDoorState door stopped closing at " + 
                            String(_motorMechanism.getMeasuredAngleDegs(), 1));
            break;
        case DOOR_STATE_OBSTRUCTED:
        {
            // Moved to closed or open by hand
            if (_motorMechanism.isNearTargetAngle(_doorClosedAngleDegs, 100, -DOOR_CLOSED_ANGLE_TOLERANCE_DEGS))
            {
                setOpenerState(DOOR_STATE_CLOSED, "serviceDoorState obstructed door closed manually");
                break;
            }
            if (_motorMechanism.isNearTargetAngle(_doorOpenAngleDegs, DOOR_OPEN_ANGLE_TOLERANCE_DEGS, -100))
            {
                setOpenerState(DOOR_STATE_OPEN, "serviceDoorState obstructed door opened manually");
                break;
            }
            // Restart the settle time whenever the door moves
            float angleDegs = _motorMechanism.getMeasuredAngleDegs();
            if (std::abs(angleDegs - _obstructedLastAngleDegs) > OBSTRUCTED_STILL_DEGS)
            {
                _obstructedLastAngleDegs = angleDegs;
                _obstructedStillSinceMs = millis();
            }
            // Retry the close once the door has been still for the settle time
            if (!_obstructedGaveUp && Raft::isTimeout(millis(), _obstructedStillSinceMs, _obstructedSettleMs) &&
                        (_inEnabled || _outEnabled))
            {
                if (_closeRetries < MAX_CLOSE_RETRIES)
                {
                    _closeRetries++;
                    startDoorClosing("serviceDoorState obstructed - close retry " + String(_closeRetries) + 
                                " of " + String(MAX_CLOSE_RETRIES));
                }
                else
                {
                    _obstructedGaveUp = true;
                    LOG_W(MODULE_PREFIX, "serviceDoorState obstructed at %.1f - gave up after %d close retries",
                                angleDegs, (int)_closeRetries);
                }
            }
            break;
        }
        case DOOR_STATE_OPEN:
            // Check if the door is closing (manually)
            if (!_motorMechanism.isNearTargetAngle(_doorOpenAngleDegs, DOOR_OPEN_ANGLE_TOLERANCE_DEGS, -100))
                setOpenerState(DOOR_STATE_AJAR, "serviceDoorState door closing manually");
            // Check for maximum time in this state and either in or out enabled
            else if (Raft::isTimeout(millis(), getOpenerStateLastMs(), _doorRemainOpenTimeSecs*1000) && (_inEnabled || _outEnabled))
            {
                startDoorClosing("serviceDoorState door open for " + String(_doorRemainOpenTimeSecs) + "s - closing");
            }
            break;
    }
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Enter obstructed state (see DoorOpener.h)
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void DoorOpener::enterObstructed(bool forceStop, const String& debugMsg)
{
    _obstructedSettleMs = forceStop ? OBSTRUCTED_FORCE_SETTLE_MS : OBSTRUCTED_RETRY_SETTLE_MS;
    _obstructedLastAngleDegs = _motorMechanism.getMeasuredAngleDegs();
    _obstructedStillSinceMs = millis();
    _obstructedGaveUp = false;
    setOpenerState(DOOR_STATE_OBSTRUCTED, debugMsg + " (close retries so far " + String(_closeRetries) + ")");
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Calculate angle from closed (degrees)
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

float DoorOpener::calcDegreesFromClosed(float measuredAngleDegrees) const
{
    // Calculate angle (in degrees)
    return std::abs(measuredAngleDegrees - _doorClosedAngleDegs);
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Calculate time before closing (secs)
// Will return 0 if the door is not in OPEN state
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

uint32_t DoorOpener::calcTimeBeforeCloseSecs() const
{
    // Check if door is open
    if (getOpenerState() != DOOR_STATE_OPEN)
        return 0;

    // Check if the door will close (either in or out enabled)
    if (!_inEnabled && !_outEnabled)
        return 0;

    // Calculate time before closing
    return _doorRemainOpenTimeSecs - Raft::timeElapsed(millis(), getOpenerStateLastMs()) / 1000;
}


/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Get JSON status
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

String DoorOpener::getStatusJSON(bool includeBraces) const
{
    // bool isValid = false;
    String json = "";
    json += "\"motorActive\":" + String(_motorMechanism.isMotorActive() ? 1 : 0);
    json += ",\"inEnabled\":" + String(_inEnabled ? 1 : 0);
    json += ",\"outEnabled\":" + String(_outEnabled ? 1 : 0);
    json += ",\"consButtonPressed\":" + String(_conservatoryButton.isButtonPressed() ? 1 : 0);
    json += ",\"pirSenseInActive\":" + String(_consvPIRChangeDetector.getState() ? 1 : 0);
    json += ",\"pirSenseOutActive\":" + String(_isKitchenPIRActive ? 1 : 0);
    json += ",\"doorCurAngle\":" + String(_motorMechanism.getMeasuredAngleDegs());
    json += ",\"doorOpenAngleDegs\":" + String(_doorOpenAngleDegs);
    json += ",\"doorClosedAngleDegs\":" + String(_doorClosedAngleDegs);
    json += ",\"timeBeforeCloseSecs\":" + String(calcTimeBeforeCloseSecs());
    json += ",\"doorStateCode\":" + String(getOpenerState());
    json += ",\"doorStateStr\":\"" + getOpenerStateStr(getOpenerState()) + "\"";
    json += ",\"rawForceN\":" + String(_motorMechanism.getRawForceN());
    json += ",\"measuredForceN\":" + String(_motorMechanism.getMeasuredForceN());
    json += ",\"forceOffsetN\":" + String(_motorMechanism.getForceOffsetN());
    json += ",\"forceThresholdN\":" + String(_motorMechanism.getForceThresholdN());
    json += ",\"closeRetries\":" + String(_closeRetries);
    if (includeBraces)
        json = "{" + json + "}";
    return json;
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Check status change
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void DoorOpener::getStatusHash(std::vector<uint8_t>& stateHash)
{
    // Rate-limit how often the hash can change. Between updates append the previous
    // snapshot (never nothing) - appending nothing made the hash alternate between
    // empty and full, so every check looked like a change and published continuously.
    // Append only: the caller owns the hash (it may hold other modules' state).
    if (Raft::isTimeout(millis(), _lastStateChangeMs, MIN_TIME_BETWEEN_STATE_HASH_CHANGES_MS))
    {
        _lastStateChangeMs = millis();
        _lastStateHash.clear();
        _lastStateHash.push_back(_motorMechanism.isMotorActive() ? 1 : 0);
        _lastStateHash.push_back(_inEnabled ? 1 : 0);
        _lastStateHash.push_back(_outEnabled ? 1 : 0);
        _lastStateHash.push_back(_conservatoryButton.isButtonPressed() ? 1 : 0);
        _lastStateHash.push_back(_consvPIRChangeDetector.getState() ? 1 : 0);
        _lastStateHash.push_back(_isKitchenPIRActive ? 1 : 0);
        _lastStateHash.push_back(calcTimeBeforeCloseSecs() & 0xFF);
        _lastStateHash.push_back(int(_motorMechanism.getMeasuredAngleDegs()) & 0xff);
        _lastStateHash.push_back(_doorOpenAngleDegs & 0xff);
        _lastStateHash.push_back(_doorClosedAngleDegs & 0xff);
        _lastStateHash.push_back(getOpenerState());
        _lastStateHash.push_back(_closeRetries & 0xff);
    }
    stateHash.insert(stateHash.end(), _lastStateHash.begin(), _lastStateHash.end());
}
