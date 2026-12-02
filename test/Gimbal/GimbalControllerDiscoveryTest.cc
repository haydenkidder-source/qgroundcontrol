#include "GimbalControllerDiscoveryTest.h"

#include <optional>

#include <QtCore/QScopeGuard>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>

#include "Fixtures/RAIIFixtures.h"
#include "Gimbal.h"
#include "GimbalController.h"
#include "MAVLinkProtocol.h"
#include "MockConfiguration.h"
#include "MockLink.h"
#include "MultiVehicleManager.h"
#include "QmlObjectListModel.h"
#include "UnitTest.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"

namespace {

constexpr uint8_t kAutopilotAttachedDeviceId = 1;
constexpr uint8_t kUnknownGimbalCompId = MAV_COMP_ID_GIMBAL2;
constexpr uint8_t kOutOfRangeDeviceId = 200;
constexpr int kManagerInfoHeartbeatRetries = 6;  // GimbalController::PotentialGimbalManager
constexpr unsigned kStatusIntervalRetries = 6;
constexpr unsigned kAttitudeIntervalRetries = 3;
constexpr int kStatusIntervalFallbackUs = 5000000;
constexpr int kNoNewRequestWindowMs = 300;       // spans several MockLink heartbeats, which trigger requests

}  // namespace

void GimbalControllerDiscoveryTest::_startGimbalMockLink(const std::function<void(MockConfiguration*)>& configure,
                                                         const std::function<void(MockLinkGimbal*)>& prepareGimbal)
{
    QVERIFY2(!_mockLink, "MockLink already connected");

    QSignalSpy spyVehicle(MultiVehicleManager::instance(), &MultiVehicleManager::activeVehicleChanged);
    QVERIFY(spyVehicle.isValid());

    MockConfiguration* const config = new MockConfiguration(QStringLiteral("Gimbal discovery MockLink"));
    config->setFirmwareType(MAV_AUTOPILOT_PX4);
    config->setVehicleType(MAV_TYPE_QUADROTOR);
    config->setEnableGimbal(true);
    if (configure) {
        configure(config);
    }

    _mockLink = MockLink::startMockLink(config);
    QVERIFY(_mockLink);
    (void) connect(_mockLink, &QObject::destroyed, this, [this]() { _mockLink = nullptr; });
    QVERIFY(mockGimbal());
    if (prepareGimbal) {
        prepareGimbal(mockGimbal());
    }

    QVERIFY2(UnitTest::waitForSignal(spyVehicle, TestTimeout::longMs(), QStringLiteral("activeVehicleChanged")),
             "Timeout waiting for vehicle connection");
    _vehicle = MultiVehicleManager::instance()->activeVehicle();
    QVERIFY(_vehicle);
    QVERIFY_TRUE_WAIT(_vehicle->isInitialConnectComplete(), TestTimeout::longMs());
}

GimbalController* GimbalControllerDiscoveryTest::gimbalController() const
{
    return _vehicle ? _vehicle->gimbalController() : nullptr;
}

Gimbal* GimbalControllerDiscoveryTest::activeGimbal() const
{
    GimbalController* const controller = gimbalController();
    return controller ? controller->activeGimbal() : nullptr;
}

MockLinkGimbal* GimbalControllerDiscoveryTest::mockGimbal() const
{
    return _mockLink ? _mockLink->mockLinkGimbal() : nullptr;
}

Gimbal* GimbalControllerDiscoveryTest::_startIntervalDiscovery(bool status)
{
    _startGimbalMockLink(
        [](MockConfiguration* config) { config->setGimbalDeviceId(kAutopilotAttachedDeviceId); },
        [](MockLinkGimbal* mock) { mock->setInformationResponse(MockLinkGimbal::InformationResponse::Nack); });
    GimbalController* const controller = gimbalController();
    if (QTest::currentTestFailed() || !controller) {
        return nullptr;
    }

    controller->_potentialGimbalManagers[MAV_COMP_ID_AUTOPILOT1].receivedGimbalManagerInformation = true;
    if (!UnitTest::waitForCondition([controller]() { return controller->_pendingInformationRequestCompId == -1; },
                                    TestTimeout::mediumMs(), QStringLiteral("manager information request settled"))) {
        return nullptr;
    }

    _vehicle->vehicleLinkManager()->setCommunicationLostEnabled(false);
    simulateCommLoss(true);
    _mockLink->clearReceivedMavCommandCounts();

    const GimbalController::GimbalPairId pairId{MAV_COMP_ID_AUTOPILOT1, kAutopilotAttachedDeviceId};
    Gimbal* const gimbal = new Gimbal(controller);
    gimbal->_receivedGimbalManagerStatus = !status;
    gimbal->_receivedGimbalDeviceAttitudeStatus = status;
    controller->_potentialGimbals.insert(pairId, gimbal);

    // The MockLink sends this message now and processes the resulting interval command on a queued connection.
    _mockLink->setCommLost(false);
    mockGimbal()->sendGimbalManagerInformationWithDeviceId(kAutopilotAttachedDeviceId);
    _mockLink->setCommLost(true);
    return gimbal;
}

void GimbalControllerDiscoveryTest::_runIntervalDiscoveryPass(Gimbal& gimbal)
{
    GimbalController* const controller = gimbalController();
    QVERIFY(controller);
    gimbal._lastStatusRequestMs = 0;
    controller->_checkComplete(gimbal, {MAV_COMP_ID_AUTOPILOT1, kAutopilotAttachedDeviceId});
}

void GimbalControllerDiscoveryTest::_sendIntervalAck(MAV_RESULT result)
{
    mavlink_status_t status{};
    status.current_tx_seq = static_cast<uint8_t>(_intervalRequestCount());
    mavlink_message_t message{};
    (void) mavlink_msg_command_ack_pack_status(_vehicle->id(), MAV_COMP_ID_AUTOPILOT1, &status, &message,
                                               MAV_CMD_SET_MESSAGE_INTERVAL, result, 0, 0, 0, 0);
    uint8_t buffer[MAVLINK_MAX_PACKET_LEN]{};
    const int length = mavlink_msg_to_send_buffer(buffer, &message);
    MAVLinkProtocol::instance()->receiveBytes(_mockLink, QByteArray(reinterpret_cast<const char*>(buffer), length));
}

int GimbalControllerDiscoveryTest::_intervalRequestCount() const
{
    return _mockLink->receivedMavCommandCount(MAV_CMD_SET_MESSAGE_INTERVAL, MAV_COMP_ID_AUTOPILOT1);
}

bool GimbalControllerDiscoveryTest::_intervalRequestPending() const
{
    return _vehicle && _vehicle->isMavCommandPending(MAV_COMP_ID_AUTOPILOT1, MAV_CMD_SET_MESSAGE_INTERVAL);
}

void GimbalControllerDiscoveryTest::_testDeviceInformationName()
{
    _startGimbalMockLink(nullptr, nullptr);
    if (QTest::currentTestFailed()) {
        return;
    }

    QVERIFY_TRUE_WAIT(activeGimbal() != nullptr, TestTimeout::longMs());
    // The name comes from GIMBAL_DEVICE_INFORMATION, which is requested once discovery completes
    QVERIFY_TRUE_WAIT(activeGimbal()->deviceName() == QStringLiteral("MockVendor MockGimbal"), TestTimeout::longMs());
}

void GimbalControllerDiscoveryTest::_testAutopilotAttachedGimbal()
{
    // Device ids 1-6 denote a gimbal without its own MAVLink component; all traffic comes from the manager
    _startGimbalMockLink([](MockConfiguration* config) { config->setGimbalDeviceId(kAutopilotAttachedDeviceId); },
                         nullptr);
    if (QTest::currentTestFailed()) {
        return;
    }

    QVERIFY_TRUE_WAIT(activeGimbal() != nullptr, TestTimeout::longMs());
    Gimbal* const gimbal = activeGimbal();
    QCOMPARE(gimbal->deviceId()->rawValue().toUInt(), static_cast<uint>(kAutopilotAttachedDeviceId));
    QCOMPARE(gimbal->managerCompid()->rawValue().toUInt(), static_cast<uint>(MAV_COMP_ID_AUTOPILOT1));
    QCOMPARE(_vehicle->getFactGroup(
                 QStringLiteral("gimbal%1%2").arg(MAV_COMP_ID_AUTOPILOT1).arg(kAutopilotAttachedDeviceId)),
             gimbal);

    // Attitude addressed by device id field flows through
    mockGimbal()->setAttitudeDeg(0.0f, 12.0f, 0.0f);
    mockGimbal()->sendGimbalDeviceAttitudeStatusNow();
    QVERIFY_TRUE_WAIT(qAbs(gimbal->absolutePitch()->rawValue().toFloat() - 12.0f) < 0.1f, TestTimeout::mediumMs());

    // Commands target the sub-device id, not a component id
    gimbalController()->acquireGimbalControl();
    QVERIFY_TRUE_WAIT(gimbal->gimbalHaveControl(), TestTimeout::longMs());
    const int count = mockGimbal()->lastPitchYawCommand().count;
    gimbalController()->sendPitchBodyYaw(-5.0f, 5.0f, false);
    QVERIFY_TRUE_WAIT(mockGimbal()->lastPitchYawCommand().count > count, TestTimeout::mediumMs());
    QCOMPARE(mockGimbal()->lastPitchYawCommand().deviceId, kAutopilotAttachedDeviceId);
}

void GimbalControllerDiscoveryTest::_testInvalidMessagesIgnored()
{
    _startGimbalMockLink(nullptr, nullptr);
    if (QTest::currentTestFailed()) {
        return;
    }
    QVERIFY_TRUE_WAIT(activeGimbal() != nullptr, TestTimeout::longMs());
    Gimbal* const gimbal = activeGimbal();
    MockLinkGimbal* const mock = mockGimbal();

    // Manager information with device id 0 is a protocol violation and is logged as such
    expectLogMessage("Gimbal.GimbalController", QtWarningMsg,
                     QRegularExpression(QStringLiteral("invalid gimbal device")));
    mock->sendGimbalManagerInformationWithDeviceId(0);
    // Status with device id 0 and attitude from an unknown component / with an out-of-range device id are dropped
    QSignalSpy pitchSpy(gimbal->absolutePitch(), &Fact::rawValueChanged);
    mock->sendGimbalManagerStatusWithDeviceId(0);
    mock->setAttitudeDeg(0.0f, 33.0f, 0.0f);
    mock->sendGimbalDeviceAttitudeStatusFrom(kUnknownGimbalCompId, 0);
    mock->sendGimbalDeviceAttitudeStatusFrom(MAV_COMP_ID_GIMBAL, kOutOfRangeDeviceId);

    // A following valid message proves the invalid ones were processed (and dropped) before it
    mock->setAttitudeDeg(0.0f, 34.0f, 0.0f);
    mock->sendGimbalDeviceAttitudeStatusNow();
    QVERIFY_TRUE_WAIT(qAbs(gimbal->absolutePitch()->rawValue().toFloat() - 34.0f) < 0.1f, TestTimeout::mediumMs());
    verifyExpectedLogMessage();

    for (const QList<QVariant>& args : pitchSpy) {
        QVERIFY2(qAbs(args.first().toFloat() - 33.0f) > 0.1f, "attitude from rejected message reached the gimbal");
    }
    QCOMPARE(gimbalController()->gimbals()->count(), 1);
    QCOMPARE(activeGimbal(), gimbal);
    QCOMPARE(gimbal->deviceId()->rawValue().toUInt(), static_cast<uint>(MAV_COMP_ID_GIMBAL));
}

void GimbalControllerDiscoveryTest::_testManagerInformationUnavailable_data()
{
    QTest::addColumn<MockLinkGimbal::InformationResponse>("response");

    QTest::newRow("silent") << MockLinkGimbal::InformationResponse::Silent;
    QTest::newRow("nack") << MockLinkGimbal::InformationResponse::Nack;
}

void GimbalControllerDiscoveryTest::_testManagerInformationUnavailable()
{
    QFETCH(MockLinkGimbal::InformationResponse, response);

    std::optional<TestFixtures::MavCommandAckTimeoutFixture> shortAckTimeout;
    if (response == MockLinkGimbal::InformationResponse::Silent) {
        shortAckTimeout.emplace();
        // Every unanswered request exhausts the command queue's resends
        ignoreLogMessage(
            "Vehicle.MavCommandQueue", QtWarningMsg,
            QRegularExpression(QStringLiteral("Giving up sending command after max retries: MAV_CMD_REQUEST_MESSAGE "
                                              "message: GIMBAL_MANAGER_INFORMATION")));
    }

    _startGimbalMockLink(nullptr, [response](MockLinkGimbal* mock) { mock->setInformationResponse(response); });
    if (QTest::currentTestFailed()) {
        return;
    }

    // Requests are issued per heartbeat while the retry budget lasts. Each unanswered request also carries the
    // command layer's own resend attempts, so only the upper bound and the eventual stop are deterministic.
    constexpr int kCommandResends = 3;  // Vehicle command queue attempts per request
    const auto requestCount = [this]() {
        return _mockLink->receivedRequestMessageCount(MAVLINK_MSG_ID_GIMBAL_MANAGER_INFORMATION);
    };

    QVERIFY_TRUE_WAIT(requestCount() >= 1, TestTimeout::longMs());

    // Without manager information no gimbal exists, so heartbeats are the only request source. Once every potential
    // manager has spent its heartbeat budget and no request is in flight, the request count is final.
    GimbalController* const controller = gimbalController();
    QVERIFY(controller);
    const auto retryBudgetSpent = [controller]() {
        if (controller->_pendingInformationRequestCompId != -1) {
            return false;
        }
        for (const auto& manager : std::as_const(controller->_potentialGimbalManagers)) {
            if (!manager.receivedGimbalManagerInformation && (manager.requestGimbalManagerInformationRetries > 0)) {
                return false;
            }
        }
        return true;
    };
    QVERIFY_TRUE_WAIT(retryBudgetSpent(), TestTimeout::longMs());
    const int lastCount = requestCount();
    QVERIFY(!QTest::qWaitFor([&]() { return requestCount() > lastCount; }, kNoNewRequestWindowMs));
    QVERIFY2(lastCount <= kManagerInfoHeartbeatRetries * kCommandResends,
             qPrintable(QStringLiteral("%1 requests sent").arg(lastCount)));
    if (response == MockLinkGimbal::InformationResponse::Nack) {
        QCOMPARE(lastCount, kManagerInfoHeartbeatRetries);  // immediate NACK: no command-layer resends
    }
    QVERIFY(!activeGimbal());
    QCOMPARE(gimbalController()->gimbals()->count(), 0);
}

void GimbalControllerDiscoveryTest::_testInFlightRequestKeepsRetryBudget()
{
    _startGimbalMockLink(nullptr, nullptr);
    if (QTest::currentTestFailed()) {
        return;
    }

    GimbalController* const controller = gimbalController();
    QVERIFY(controller);
    const int previousPending = controller->_pendingInformationRequestCompId;
    const auto restorePending = qScopeGuard([&]() { controller->_pendingInformationRequestCompId = previousPending; });

    // Another manager's request is still in flight, so this heartbeat cannot issue a request.
    controller->_pendingInformationRequestCompId = MAV_COMP_ID_GIMBAL;
    mavlink_message_t heartbeat{};
    (void) mavlink_msg_heartbeat_pack(static_cast<uint8_t>(_vehicle->id()), kUnknownGimbalCompId, &heartbeat,
                                      MAV_TYPE_GIMBAL, MAV_AUTOPILOT_INVALID, 0, 0, MAV_STATE_ACTIVE);
    controller->_handleHeartbeat(heartbeat);

    QVERIFY(controller->_potentialGimbalManagers.contains(kUnknownGimbalCompId));
    QCOMPARE(controller->_potentialGimbalManagers[kUnknownGimbalCompId].requestGimbalManagerInformationRetries,
             static_cast<unsigned>(kManagerInfoHeartbeatRetries));
    QCOMPARE(controller->_pendingInformationRequestCompId, static_cast<int>(MAV_COMP_ID_GIMBAL));
}

void GimbalControllerDiscoveryTest::_testStatusBeforeInformation()
{
    TestFixtures::MavCommandAckTimeoutFixture shortAckTimeout;
    // Unsolicited GIMBAL_MANAGER_STATUS before any GIMBAL_MANAGER_INFORMATION must seed the gimbal, not be dropped,
    // and discovery must still complete once information finally arrives
    ignoreLogMessage("Vehicle.MavCommandQueue", QtWarningMsg,
                     QRegularExpression(QStringLiteral("Giving up sending command after max retries: "
                                                       "MAV_CMD_REQUEST_MESSAGE message: GIMBAL_MANAGER_INFORMATION")));

    _startGimbalMockLink(nullptr, [](MockLinkGimbal* mock) {
        mock->setInformationResponse(MockLinkGimbal::InformationResponse::Silent);
    });
    if (QTest::currentTestFailed()) {
        return;
    }
    MockLinkGimbal* const mock = mockGimbal();

    // Attitude for a device QGC has never heard of is dropped; status is what creates the potential gimbal.
    // Both are queued on the link ahead of any information reply, so QGC processes them first.
    mock->sendGimbalDeviceAttitudeStatusNow();
    mock->sendGimbalManagerStatusNow();
    QVERIFY(!activeGimbal());
    mock->setInformationResponse(MockLinkGimbal::InformationResponse::Accept);

    QVERIFY_TRUE_WAIT(activeGimbal() != nullptr, TestTimeout::longMs());
    Gimbal* const gimbal = activeGimbal();
    QCOMPARE(gimbalController()->gimbals()->count(), 1);
    QCOMPARE(gimbal->deviceId()->rawValue().toUInt(), static_cast<uint>(MAV_COMP_ID_GIMBAL));
    QCOMPARE(gimbal->managerCompid()->rawValue().toUInt(), static_cast<uint>(MAV_COMP_ID_AUTOPILOT1));

    mock->setAttitudeDeg(0.0f, 21.0f, 0.0f);
    mock->sendGimbalDeviceAttitudeStatusNow();
    QVERIFY_TRUE_WAIT(qAbs(gimbal->absolutePitch()->rawValue().toFloat() - 21.0f) < 0.1f, TestTimeout::mediumMs());
}

void GimbalControllerDiscoveryTest::_testIntervalRetryAfterFailure_data()
{
    QTest::addColumn<bool>("status");
    QTest::addColumn<bool>("timeout");
    QTest::newRow("status-rejected") << true << false;
    QTest::newRow("attitude-rejected") << false << false;
    QTest::newRow("status-timeout") << true << true;
    QTest::newRow("attitude-timeout") << false << true;
}

void GimbalControllerDiscoveryTest::_testIntervalRetryAfterFailure()
{
    QFETCH(bool, status);
    QFETCH(bool, timeout);

    std::optional<TestFixtures::MavCommandAckTimeoutFixture> shortAckTimeout;
    if (timeout) {
        shortAckTimeout.emplace();
    }
    Gimbal* const gimbal = _startIntervalDiscovery(status);
    QVERIFY(gimbal);
    auto& request = status ? gimbal->_statusRequest : gimbal->_attitudeRequest;
    const unsigned budget = status ? kStatusIntervalRetries : kAttitudeIntervalRetries;

    for (int i = 0; i < 3; ++i) {
        _runIntervalDiscoveryPass(*gimbal);
    }
    QCOMPARE(request.retries, budget);
    QVERIFY(request.pending);
    QCOMPARE_TRUE_WAIT(_intervalRequestCount(), 1, TestTimeout::shortMs());
    if (!timeout) {
        _sendIntervalAck(MAV_RESULT_DENIED);
    }
    QVERIFY_TRUE_WAIT(!request.pending, TestTimeout::shortMs());
    QCOMPARE(request.retries, budget - 1);
    QVERIFY(!_intervalRequestPending());
    QCOMPARE(_intervalRequestCount(), 1);

    shortAckTimeout.reset();
    _runIntervalDiscoveryPass(*gimbal);
    QVERIFY(request.pending);
    QCOMPARE(request.retries, budget - 1);
    if (timeout) {
        QCOMPARE(_intervalRequestCount(), 1);
        _runIntervalDiscoveryPass(*gimbal);
        QVERIFY(request.pending);
        QCOMPARE(request.retries, budget - 1);
    }
    QCOMPARE_TRUE_WAIT(_intervalRequestCount(), 2, TestTimeout::mediumMs());
    _sendIntervalAck(MAV_RESULT_ACCEPTED);
    QVERIFY_TRUE_WAIT(!request.pending, TestTimeout::shortMs());
    QVERIFY(request.accepted);
    QCOMPARE(request.retries, budget - 1);
    QVERIFY(!activeGimbal());

    _runIntervalDiscoveryPass(*gimbal);
    QVERIFY(!_intervalRequestPending());
    QCOMPARE(_intervalRequestCount(), 2);
}

void GimbalControllerDiscoveryTest::_testIntervalRetryBudget_data()
{
    QTest::addColumn<bool>("status");
    QTest::newRow("status") << true;
    QTest::newRow("attitude") << false;
}

void GimbalControllerDiscoveryTest::_testIntervalRetryBudget()
{
    QFETCH(bool, status);

    Gimbal* const gimbal = _startIntervalDiscovery(status);
    QVERIFY(gimbal);
    auto& request = status ? gimbal->_statusRequest : gimbal->_attitudeRequest;
    const unsigned budget = status ? kStatusIntervalRetries : kAttitudeIntervalRetries;

    for (unsigned attempt = 1; attempt <= budget; ++attempt) {
        _runIntervalDiscoveryPass(*gimbal);
        QCOMPARE_TRUE_WAIT(_intervalRequestCount(), static_cast<int>(attempt), TestTimeout::shortMs());
        QCOMPARE(request.retries, budget - attempt + 1);
        _sendIntervalAck(MAV_RESULT_DENIED);
        QVERIFY_TRUE_WAIT(!request.pending, TestTimeout::shortMs());
        QCOMPARE(request.retries, budget - attempt);
    }

    _runIntervalDiscoveryPass(*gimbal);
    QVERIFY(!_intervalRequestPending());
    QCOMPARE(_intervalRequestCount(), static_cast<int>(budget));
    QVERIFY(!activeGimbal());
    if (status) {
        const QList<int> expected{0, 0, 0, 0, kStatusIntervalFallbackUs, kStatusIntervalFallbackUs};
        QCOMPARE(mockGimbal()->statusIntervalRequests(), expected);
    }
}

void GimbalControllerDiscoveryTest::_testIntervalMessageBeforeResult_data()
{
    QTest::addColumn<bool>("status");
    QTest::addColumn<bool>("timeout");
    QTest::newRow("status-rejected") << true << false;
    QTest::newRow("attitude-rejected") << false << false;
    QTest::newRow("status-timeout") << true << true;
    QTest::newRow("attitude-timeout") << false << true;
}

void GimbalControllerDiscoveryTest::_testIntervalMessageBeforeResult()
{
    QFETCH(bool, status);
    QFETCH(bool, timeout);

    std::optional<TestFixtures::MavCommandAckTimeoutFixture> shortAckTimeout;
    if (timeout) {
        shortAckTimeout.emplace();
    }
    Gimbal* const gimbal = _startIntervalDiscovery(status);
    QVERIFY(gimbal);
    auto& request = status ? gimbal->_statusRequest : gimbal->_attitudeRequest;
    const unsigned budget = status ? kStatusIntervalRetries : kAttitudeIntervalRetries;

    QCOMPARE_TRUE_WAIT(_intervalRequestCount(), 1, TestTimeout::shortMs());
    QVERIFY(request.pending);
    _mockLink->setCommLost(false);
    if (status) {
        mockGimbal()->sendGimbalManagerStatusNow();
    } else {
        mockGimbal()->sendGimbalDeviceAttitudeStatusNow();
    }
    _mockLink->setCommLost(true);

    QCOMPARE_TRUE_WAIT(activeGimbal(), gimbal, TestTimeout::shortMs());
    QVERIFY(!request.pending);
    QVERIFY(_intervalRequestPending());
    if (!timeout) {
        _sendIntervalAck(MAV_RESULT_DENIED);
    }
    QVERIFY_TRUE_WAIT(!_intervalRequestPending(), TestTimeout::shortMs());
    QVERIFY(!request.pending);
    QCOMPARE(request.retries, budget);
    QCOMPARE(activeGimbal(), gimbal);
    QCOMPARE(_intervalRequestCount(), 1);
}

void GimbalControllerDiscoveryTest::_testIntervalResultAfterGimbalDestroyed()
{
    Gimbal* const gimbal = _startIntervalDiscovery(true);
    QVERIFY(gimbal);
    QCOMPARE_TRUE_WAIT(_intervalRequestCount(), 1, TestTimeout::shortMs());
    QVERIFY(gimbal->_statusRequest.pending);
    GimbalController* const controller = gimbalController();
    QVERIFY(controller);
    QCOMPARE(controller->_potentialGimbals.take({MAV_COMP_ID_AUTOPILOT1, kAutopilotAttachedDeviceId}), gimbal);
    delete gimbal;

    _sendIntervalAck(MAV_RESULT_DENIED);
    QVERIFY_TRUE_WAIT(!_intervalRequestPending(), TestTimeout::shortMs());
    QVERIFY(!activeGimbal());
}

UT_REGISTER_TEST(GimbalControllerDiscoveryTest, TestLabel::Integration, TestLabel::Vehicle)
