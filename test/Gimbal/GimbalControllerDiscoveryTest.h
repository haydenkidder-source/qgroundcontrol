#pragma once

#include <functional>

#include "BaseClasses/VehicleTestManualConnect.h"
#include "MockLinkGimbal.h"

class Gimbal;
class GimbalController;
class MockConfiguration;

/// Gimbal discovery: addressing variants, rejection of invalid messages, and request retry/fallback behaviour.
class GimbalControllerDiscoveryTest : public VehicleTestManualConnect
{
    Q_OBJECT

private slots:
    void _testAutopilotAttachedGimbal();
    void _testInvalidMessagesIgnored();
    void _testManagerInformationUnavailable_data();
    void _testManagerInformationUnavailable();
    void _testInFlightRequestKeepsRetryBudget();
    void _testStatusBeforeInformation();
    void _testIntervalRetryAfterFailure_data();
    void _testIntervalRetryAfterFailure();
    void _testIntervalRetryBudget_data();
    void _testIntervalRetryBudget();
    void _testIntervalMessageBeforeResult_data();
    void _testIntervalMessageBeforeResult();
    void _testIntervalResultAfterGimbalDestroyed();
    void _testDeviceInformationName();

private:
    /// Starts a PX4 MockLink with gimbal, letting the caller tweak the config and the mock gimbal before
    /// the initial connect sequence completes.
    void _startGimbalMockLink(const std::function<void(MockConfiguration*)>& configure,
                              const std::function<void(MockLinkGimbal*)>& prepareGimbal);
    Gimbal* _startIntervalDiscovery(bool status);
    void _runIntervalDiscoveryPass(Gimbal& gimbal);
    void _sendIntervalAck(MAV_RESULT result);
    int _intervalRequestCount() const;
    bool _intervalRequestPending() const;

    GimbalController* gimbalController() const;
    Gimbal* activeGimbal() const;
    MockLinkGimbal* mockGimbal() const;
};

Q_DECLARE_METATYPE(MockLinkGimbal::InformationResponse)
