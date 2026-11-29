#include "APMStreamRateTest.h"

#include <chrono>

#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>
#include <QtTest/QSignalSpy>

#include "APMFirmwarePlugin.h"
#include "MAVLinkLib.h"
#include "MAVLinkProtocol.h"
#include "MockLink.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"

void APMStreamRateTest::_testBackoffSchedule()
{
    APMFirmwarePluginInstanceData::StreamRateRecovery stream;
    auto now = APMFirmwarePluginInstanceData::StreamRateRecovery::Clock::time_point{};
    stream.reset(now);

    for (const int delay : {10, 20, 40, 60, 60}) {
        now += std::chrono::seconds(delay);
        QVERIFY(!stream.retryIfStale(now - std::chrono::milliseconds(1), false));
        QVERIFY(stream.retryIfStale(now, false));
    }
}

void APMStreamRateTest::_testBackoffPausesDuringCommLoss()
{
    using namespace std::chrono_literals;
    APMFirmwarePluginInstanceData::StreamRateRecovery stream;
    const auto start = APMFirmwarePluginInstanceData::StreamRateRecovery::Clock::time_point{};
    stream.reset(start);
    QVERIFY(stream.retryIfStale(start + 10s, false));
    const auto deadline = stream.nextRetry;

    QVERIFY(!stream.retryIfStale(start + 30s, true));
    QVERIFY(!stream.retryIfStale(start + 120s, true));
    QCOMPARE(stream.consecutiveAttempts, std::size_t{1});
    QVERIFY(stream.nextRetry == deadline);

    QVERIFY(stream.retryIfStale(start + 120s, false));
    QCOMPARE(stream.consecutiveAttempts, std::size_t{2});
    QVERIFY(stream.nextRetry == start + 160s);
}

void APMStreamRateTest::_testBackoffAndRecovery_data()
{
    QTest::addColumn<bool>("batteryRecovery");
    QTest::newRow("battery-status") << true;
    QTest::newRow("home-position") << false;
}

void APMStreamRateTest::_testBackoffAndRecovery()
{
    QFETCH(bool, batteryRecovery);
    QVERIFY(_vehicle);
    QVERIFY(_mockLink);

    QTRY_VERIFY_WITH_TIMEOUT(!_vehicle->isMavCommandPending(MAV_COMP_ID_AUTOPILOT1, MAV_CMD_SET_MESSAGE_INTERVAL),
                             TestTimeout::mediumMs());
    _vehicle->vehicleLinkManager()->setCommunicationLostEnabled(false);
    simulateCommLoss(true);
    if (_vehicle->isMavCommandPending(MAV_COMP_ID_AUTOPILOT1, MAV_CMD_REQUEST_MESSAGE)) {
        expectLogMessage(
            "Vehicle.MavCommandQueue", QtWarningMsg,
            QRegularExpression(QStringLiteral("^\"Giving up sending command after max retries: "
                                              "MAV_CMD_REQUEST_MESSAGE message: GIMBAL_MANAGER_INFORMATION\"$")));
        QTRY_VERIFY_WITH_TIMEOUT(!_vehicle->isMavCommandPending(MAV_COMP_ID_AUTOPILOT1, MAV_CMD_REQUEST_MESSAGE),
                                 TestTimeout::mediumMs());
        verifyExpectedLogMessage();
    }

    auto* instanceData = qobject_cast<APMFirmwarePluginInstanceData*>(_vehicle->firmwarePluginInstanceData());
    QVERIFY(instanceData);
    using Clock = APMFirmwarePluginInstanceData::StreamRateRecovery::Clock;
    auto now = Clock::now() - std::chrono::seconds(70);
    instanceData->batteryStream.reset(now);
    instanceData->homeStream.reset(now);
    for (const int delay : {10, 20, 40}) {
        now += std::chrono::seconds(delay);
        QVERIFY(instanceData->batteryStream.retryIfStale(now, false));
        QVERIFY(instanceData->homeStream.retryIfStale(now, false));
    }
    auto& recoveredStream = batteryRecovery ? instanceData->batteryStream : instanceData->homeStream;
    auto& staleStream = batteryRecovery ? instanceData->homeStream : instanceData->batteryStream;
    const auto staleDeadline = staleStream.nextRetry;

    // Inject exactly one real recovery message through the protocol while MockLink's streams stay silent.
    mavlink_message_t recovery{};
    mavlink_status_t packStatus{};
    if (batteryRecovery) {
        mavlink_battery_status_t battery{};
        battery.voltages[0] = 12000;
        battery.battery_remaining = 80;
        mavlink_msg_battery_status_encode_status(_mockLink->vehicleId(), MAV_COMP_ID_AUTOPILOT1, &packStatus, &recovery,
                                                 &battery);
    } else {
        mavlink_home_position_t home{};
        home.latitude = 470000000;
        home.longitude = 80000000;
        home.q[0] = 1;
        mavlink_msg_home_position_encode_status(_mockLink->vehicleId(), MAV_COMP_ID_AUTOPILOT1, &packStatus, &recovery,
                                                &home);
    }
    uint8_t buffer[MAVLINK_MAX_PACKET_LEN]{};
    const int length = mavlink_msg_to_send_buffer(buffer, &recovery);
    const QByteArray recoveryFrame(reinterpret_cast<const char*>(buffer), length);
    MAVLinkProtocol::instance()->receiveBytes(_mockLink, recoveryFrame);

    QCOMPARE(recoveredStream.consecutiveAttempts, std::size_t{0});
    QCOMPARE(staleStream.consecutiveAttempts, std::size_t{3});
    QVERIFY(staleStream.nextRetry == staleDeadline);

    auto* linkManager = _vehicle->vehicleLinkManager();
    linkManager->setCommunicationLostEnabled(true);
    QTRY_VERIFY_WITH_TIMEOUT(linkManager->communicationLost(), TestTimeout::mediumMs());
    _mockLink->clearReceivedMavCommandCounts();
    const auto dueDuringLoss = Clock::now();
    staleStream.nextRetry = dueDuringLoss;
    auto* watchdog = instanceData->findChild<QTimer*>();
    QVERIFY(watchdog);
    QSignalSpy watchdogTick(watchdog, &QTimer::timeout);
    QVERIFY(watchdogTick.wait(TestTimeout::shortMs()));
    QVERIFY(staleStream.nextRetry == dueDuringLoss);
    QCOMPARE(_mockLink->receivedMavCommandCount(MAV_CMD_SET_MESSAGE_INTERVAL), 0);

    MAVLinkProtocol::instance()->receiveBytes(_mockLink, recoveryFrame);
    QVERIFY(!linkManager->communicationLost());
    linkManager->setCommunicationLostEnabled(false);
    QTRY_COMPARE_WITH_TIMEOUT(_mockLink->receivedMavCommandCount(MAV_CMD_SET_MESSAGE_INTERVAL), 1,
                              TestTimeout::shortMs());
    mavlink_message_t outgoing{};
    QVERIFY(_mockLink->lastReceivedMavlinkMessage(MAVLINK_MSG_ID_COMMAND_LONG, outgoing));
    mavlink_command_long_t command{};
    mavlink_msg_command_long_decode(&outgoing, &command);
    QCOMPARE(command.command, MAV_CMD_SET_MESSAGE_INTERVAL);
    QCOMPARE(command.param1, static_cast<float>(MAVLINK_MSG_ID_HOME_POSITION));

    _mockLink->waitForWorkerIdle();
    _mockLink->setCommLost(false);
    _mockLink->sendUnexpectedCommandAck(MAV_CMD_SET_MESSAGE_INTERVAL, MAV_RESULT_ACCEPTED);
    _mockLink->setCommLost(true);
    QTRY_COMPARE_WITH_TIMEOUT(_mockLink->receivedMavCommandCount(MAV_CMD_SET_MESSAGE_INTERVAL), 2,
                              TestTimeout::shortMs());
    QVERIFY(_mockLink->lastReceivedMavlinkMessage(MAVLINK_MSG_ID_COMMAND_LONG, outgoing));
    mavlink_msg_command_long_decode(&outgoing, &command);
    QCOMPARE(command.command, MAV_CMD_SET_MESSAGE_INTERVAL);
    QCOMPARE(command.param1, static_cast<float>(MAVLINK_MSG_ID_EXTENDED_SYS_STATE));
    QCOMPARE(recoveredStream.consecutiveAttempts, std::size_t{0});
}

UT_REGISTER_TEST(APMStreamRateTest, TestLabel::Integration, TestLabel::Vehicle)
