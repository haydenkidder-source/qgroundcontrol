#pragma once

#include "UnitTest.h"

class MAVLinkStreamConfigTest : public UnitTest
{
    Q_OBJECT

private slots:
    void _testInitialState();
    void _testSetHighRateRateAndAttitude();
    void _testSetHighRateVelAndPos();
    void _testSetHighRateAltAirspeed();
    void _testRestoreDefaultsAfterConfigure();
    void _testRestoreDefaultsFromIdle();
    void _testInterruptConfigureWithNewRequest();
    void _testTuningFailure_data();
    void _testTuningFailure();
    void _testFailedRestoreRetriedBeforeNextMode();
    void _testUnsentTuningRequestIsNotRestored();
};
