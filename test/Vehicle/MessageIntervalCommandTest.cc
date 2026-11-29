#include "MessageIntervalCommandTest.h"

#include <memory>
#include <optional>

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QScopeGuard>
#include <QtTest/QSignalSpy>

#include "Fact.h"
#include "Fixtures/RAIIFixtures.h"
#include "MAVLinkProtocol.h"
#include "MavCommandQueue.h"
#include "MavlinkSettings.h"
#include "MockLink.h"
#include "RequestMessageCoordinator.h"
#include "SettingsManager.h"
#include "StandardModes.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"

namespace {

constexpr MAV_CMD INTERVAL_COMMAND = MAV_CMD_SET_MESSAGE_INTERVAL;
constexpr int AUTOPILOT_COMPONENT = MAV_COMP_ID_AUTOPILOT1;
constexpr float TUNING_INTERVAL_US = 10000;
constexpr int EXPECTED_QUIET_PERIOD_MS = 4000;
constexpr int TIMING_MARGIN_MS = 50;

QList<int> intervalFailureCodes(const QSignalSpy& spy)
{
    QList<int> failures;
    for (const auto& result : spy) {
        if (result.at(2).toInt() == INTERVAL_COMMAND) {
            failures.append(result.at(4).toInt());
        }
    }
    return failures;
}

}  // namespace

MessageIntervalCommandTest::MessageIntervalCommandTest()
{
    setAutopilotType(MAV_AUTOPILOT_INVALID);
}

void MessageIntervalCommandTest::init()
{
    VehicleTestNoInitialConnect::init();
    QVERIFY(vehicle());
    QVERIFY(mockLink());

    const auto* coordinator = vehicle()->findChild<RequestMessageCoordinator*>();
    QVERIFY(coordinator);
    // Wait for the startup AVAILABLE_MODES enumeration before dropping its responses.
    QTRY_VERIFY_WITH_TIMEOUT(!vehicle()->standardModes()->modeList().isEmpty() &&
                                 !coordinator->hasPendingRequests(AUTOPILOT_COMPONENT) &&
                                 !vehicle()->isMavCommandPending(AUTOPILOT_COMPONENT, MAV_CMD_REQUEST_MESSAGE),
                             TestTimeout::longMs());

    _sentIntervals.clear();
    vehicle()->vehicleLinkManager()->setCommunicationLostEnabled(false);
    simulateCommLoss(true);
    mockLink()->clearReceivedMavCommandCounts();
    mockLink()->clearReceivedRequestMessageCounts();

    connect(mockLink(), &MockLink::writeBytesQueuedSignal, this, [this](const QByteArray& bytes) {
        mavlink_message_t receiveBuffer{};
        mavlink_status_t receiveStatus{};
        for (const char byte : bytes) {
            mavlink_message_t message{};
            mavlink_status_t status{};
            if (mavlink_frame_char_buffer(&receiveBuffer, &receiveStatus, static_cast<uint8_t>(byte), &message,
                                          &status) != MAVLINK_FRAMING_OK ||
                message.msgid != MAVLINK_MSG_ID_COMMAND_LONG) {
                continue;
            }
            mavlink_command_long_t command{};
            mavlink_msg_command_long_decode(&message, &command);
            if (command.command == INTERVAL_COMMAND) {
                _sentIntervals.append({static_cast<int>(command.param1), command.param2});
            }
        }
    });
}

void MessageIntervalCommandTest::_sendInterval(int messageId, float intervalUs, int compId)
{
    vehicle()->sendMavCommand(compId, INTERVAL_COMMAND, false, messageId, intervalUs);
}

void MessageIntervalCommandTest::_sendAck(MAV_CMD command, MAV_RESULT result)
{
    mockLink()->waitForWorkerIdle();
    mockLink()->setCommLost(false);
    mockLink()->sendUnexpectedCommandAck(command, result);
    mockLink()->setCommLost(true);
}

int MessageIntervalCommandTest::_intervalCount() const
{
    return mockLink()->receivedMavCommandCount(INTERVAL_COMMAND);
}

MavCommandQueue* MessageIntervalCommandTest::_queue() const
{
    return vehicle()->findChild<MavCommandQueue*>();
}

mavlink_message_t MessageIntervalCommandTest::_intervalAck(uint8_t sequence, MAV_RESULT result, quint32 targetSystem,
                                                           uint8_t targetComponent, int detail) const
{
    mavlink_status_t status{};
    status.current_tx_seq = sequence;
    mavlink_message_t message{};
    mavlink_msg_command_ack_pack_status(vehicle()->id(), AUTOPILOT_COMPONENT, &status, &message, INTERVAL_COMMAND,
                                        result, 0, detail, targetSystem, targetComponent);
    return message;
}

void MessageIntervalCommandTest::_receive(const mavlink_message_t& message)
{
    uint8_t buffer[MAVLINK_MAX_PACKET_LEN]{};
    const int length = mavlink_msg_to_send_buffer(buffer, &message);
    MAVLinkProtocol::instance()->receiveBytes(mockLink(), QByteArray(reinterpret_cast<const char*>(buffer), length));
}

void MessageIntervalCommandTest::_testSerializesAndCoalesces()
{
    QSignalSpy results(vehicle(), &Vehicle::mavCommandResult);
    _sendInterval(MAVLINK_MSG_ID_HOME_POSITION, 1000000);
    _sendInterval(MAVLINK_MSG_ID_BATTERY_STATUS, 1000000);
    _sendInterval(MAVLINK_MSG_ID_LOCAL_POSITION_NED, 1000000);
    vehicle()->setMessageRate(AUTOPILOT_COMPONENT, MAVLINK_MSG_ID_BATTERY_STATUS, 2);
    _sendInterval(MAVLINK_MSG_ID_HOME_POSITION, 1000000, MAV_COMP_ID_CAMERA);

    QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 2, TestTimeout::shortMs());
    QCOMPARE(mockLink()->receivedMavCommandCount(INTERVAL_COMMAND, AUTOPILOT_COMPONENT), 1);
    QCOMPARE(mockLink()->receivedMavCommandCount(INTERVAL_COMMAND, MAV_COMP_ID_CAMERA), 1);
    QCOMPARE(intervalFailureCodes(results), QList<int>{Vehicle::MavCmdResultFailureCancelled});

    _sendAck(INTERVAL_COMMAND, MAV_RESULT_ACCEPTED);
    QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 3, TestTimeout::shortMs());
    QCOMPARE(_sentIntervals.at(2), (QPair<int, float>{MAVLINK_MSG_ID_BATTERY_STATUS, 500000}));
    QCOMPARE(mockLink()->receivedRequestMessageCount(MAVLINK_MSG_ID_MESSAGE_INTERVAL), 0);

    _sendAck(INTERVAL_COMMAND, MAV_RESULT_ACCEPTED);
    QTRY_COMPARE_WITH_TIMEOUT(mockLink()->receivedRequestMessageCount(MAVLINK_MSG_ID_MESSAGE_INTERVAL), 1,
                              TestTimeout::shortMs());
    _sendAck(MAV_CMD_REQUEST_MESSAGE, MAV_RESULT_DENIED);
    QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 4, TestTimeout::shortMs());
    QCOMPARE(_sentIntervals.at(3).first, MAVLINK_MSG_ID_LOCAL_POSITION_NED);

    _sendAck(INTERVAL_COMMAND, MAV_RESULT_ACCEPTED);
    QTRY_VERIFY_WITH_TIMEOUT(!vehicle()->isMavCommandPending(AUTOPILOT_COMPONENT, INTERVAL_COMMAND),
                             TestTimeout::shortMs());
    QCOMPARE(_intervalCount(), 4);
}

void MessageIntervalCommandTest::_testOnlyOwnAckAdvancesTuning()
{
    _sendInterval(MAVLINK_MSG_ID_HOME_POSITION, 1000000);
    vehicle()->setPIDTuningTelemetryMode(Vehicle::ModeRateAndAttitude);
    QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 1, TestTimeout::shortMs());

    const auto firstAck = _intervalAck(1);
    _receive(firstAck);
    QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 2, TestTimeout::shortMs());
    QCOMPARE(_sentIntervals.constLast(), (QPair<int, float>{MAVLINK_MSG_ID_ATTITUDE_TARGET, TUNING_INTERVAL_US}));

    mavlink_message_t unmatched{};
    mavlink_status_t status{};
    mavlink_command_ack_t ack{};
    ack.command = INTERVAL_COMMAND;
    ack.result = MAV_RESULT_ACCEPTED;
    mavlink_msg_command_ack_encode_status(vehicle()->id(), MAV_COMP_ID_CAMERA, &status, &unmatched, &ack);
    _receive(unmatched);
    _receive(firstAck);
    _sendAck(MAV_CMD_REQUEST_MESSAGE, MAV_RESULT_ACCEPTED);
    QCoreApplication::sendPostedEvents();
    QCOMPARE(_intervalCount(), 2);

    const auto sameSequence = _intervalAck(firstAck.seq, MAV_RESULT_ACCEPTED, 0, 0, 1);
    QVERIFY(firstAck.checksum != sameSequence.checksum);
    _receive(sameSequence);
    QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 3, TestTimeout::shortMs());
    QCOMPARE(_sentIntervals.constLast().first, MAVLINK_MSG_ID_ATTITUDE_QUATERNION);
    _receive(_intervalAck(2));
    QTRY_VERIFY_WITH_TIMEOUT(!vehicle()->isMavCommandPending(AUTOPILOT_COMPONENT, INTERVAL_COMMAND),
                             TestTimeout::shortMs());
}

void MessageIntervalCommandTest::_testExplicitRequestPriority()
{
    using Priority = Vehicle::MessageIntervalPriority;
    QSignalSpy results(vehicle(), &Vehicle::mavCommandResult);
    _sendInterval(MAVLINK_MSG_ID_HOME_POSITION, 1000000);
    vehicle()->setMessageInterval(AUTOPILOT_COMPONENT, MAVLINK_MSG_ID_EXTENDED_SYS_STATE, 1000000,
                                  Priority::Background);
    _sendInterval(MAVLINK_MSG_ID_BATTERY_STATUS, 500000);
    vehicle()->setMessageInterval(AUTOPILOT_COMPONENT, MAVLINK_MSG_ID_BATTERY_STATUS, 1000000, Priority::Background);
    QCOMPARE(intervalFailureCodes(results), QList<int>{Vehicle::MavCmdResultFailureCancelled});
    QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 1, TestTimeout::shortMs());

    _receive(_intervalAck(1));
    QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 2, TestTimeout::shortMs());
    QCOMPARE(_sentIntervals.constLast(), (QPair<int, float>{MAVLINK_MSG_ID_BATTERY_STATUS, 500000}));
    _receive(_intervalAck(2));
    QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 3, TestTimeout::shortMs());
    QCOMPARE(_sentIntervals.constLast().first, MAVLINK_MSG_ID_EXTENDED_SYS_STATE);
    _receive(_intervalAck(3));
    QVERIFY(!vehicle()->isMavCommandPending(AUTOPILOT_COMPONENT, INTERVAL_COMMAND));
}

void MessageIntervalCommandTest::_testAckTargets()
{
    QSignalSpy results(vehicle(), &Vehicle::mavCommandResult);
    Fact* const gcsSetting = SettingsManager::instance()->mavlinkSettings()->gcsMavlinkSystemID();
    QVERIFY(gcsSetting);
    const QVariant oldId = gcsSetting->rawValue();
    const auto restore = qScopeGuard([gcsSetting, oldId] { gcsSetting->setRawValue(oldId); });
    constexpr quint32 LEGACY_SYSTEM = 255;
    constexpr quint32 WIDE_SYSTEM = 0x800001ff;
    gcsSetting->setRawValue(LEGACY_SYSTEM);

    _sendInterval(MAVLINK_MSG_ID_HOME_POSITION, 1000000);
    _receive(_intervalAck(1, MAV_RESULT_ACCEPTED, LEGACY_SYSTEM - 1));
    QVERIFY(intervalFailureCodes(results).isEmpty());
    _receive(_intervalAck(2, MAV_RESULT_ACCEPTED, LEGACY_SYSTEM, MAV_COMP_ID_CAMERA));
    QVERIFY(intervalFailureCodes(results).isEmpty());
    _receive(_intervalAck(3));
    QCOMPARE(intervalFailureCodes(results), QList<int>{Vehicle::MavCmdResultCommandResultOnly});

    gcsSetting->setRawValue(WIDE_SYSTEM);
    _sendInterval(MAVLINK_MSG_ID_HOME_POSITION, 1000000);
    const auto foreign = _intervalAck(4, MAV_RESULT_ACCEPTED, WIDE_SYSTEM + 1, MAVLinkProtocol::getComponentId());
    mavlink_command_ack_t decoded{};
    mavlink_msg_command_ack_decode(&foreign, &decoded);
    auto* queue = _queue();
    QVERIFY(queue);
    // A foreign wide target is normally filtered before it reaches the queue.
    queue->handleCommandAck(foreign, decoded);
    QCOMPARE(intervalFailureCodes(results).size(), 1);

    const auto wide = _intervalAck(5, MAV_RESULT_ACCEPTED, WIDE_SYSTEM, MAVLinkProtocol::getComponentId());
    QVERIFY(wide.incompat_flags & MAVLINK_IFLAG_TARGET32);
    _receive(wide);
    QCOMPARE(intervalFailureCodes(results),
             (QList<int>{Vehicle::MavCmdResultCommandResultOnly, Vehicle::MavCmdResultCommandResultOnly}));
}

void MessageIntervalCommandTest::_testAckSequenceWrap()
{
    QSignalSpy results(vehicle(), &Vehicle::mavCommandResult);
    _sendInterval(MAVLINK_MSG_ID_HOME_POSITION, 1000000);
    _sendInterval(MAVLINK_MSG_ID_BATTERY_STATUS, 1000000);
    const auto ack = _intervalAck(0);
    _receive(ack);
    QCOMPARE(intervalFailureCodes(results).size(), 1);

    auto* queue = _queue();
    QVERIFY(queue);
    const auto boundary = _intervalAck(255);
    mavlink_command_ack_t decoded{};
    mavlink_msg_command_ack_decode(&boundary, &decoded);
    QVERIFY(!queue->_ignoreIntervalAck(boundary, decoded));

    const uint initialCount = vehicle()->messagesReceived();
    mavlink_status_t status{};
    status.current_tx_seq = 1;
    // The final ACK has the same fingerprint as the first but follows a complete sequence window.
    mavlink_ping_t ping{};
    ping.target_component = MAVLinkProtocol::getComponentId();
    for (int i = 0; i < 256; ++i) {
        mavlink_message_t message{};
        mavlink_msg_ping_encode_status(vehicle()->id(), AUTOPILOT_COMPONENT, &status, &message, &ping);
        _receive(message);
    }
    QCOMPARE(vehicle()->messagesReceived() - initialCount, 256U);
    QVERIFY(!queue->_ignoreIntervalAck(boundary, decoded));
    _receive(ack);
    QCOMPARE(intervalFailureCodes(results),
             (QList<int>{Vehicle::MavCmdResultCommandResultOnly, Vehicle::MavCmdResultCommandResultOnly}));
}

void MessageIntervalCommandTest::_testAckFingerprintExpires()
{
    auto* queue = _queue();
    QVERIFY(queue);
    const auto message = _intervalAck(1);
    mavlink_command_ack_t ack{};
    mavlink_msg_command_ack_decode(&message, &ack);
    QVERIFY(!queue->_ignoreIntervalAck(message, ack));
    QElapsedTimer sinceFirstAck;
    sinceFirstAck.start();
    QTRY_VERIFY_WITH_TIMEOUT(sinceFirstAck.hasExpired(EXPECTED_QUIET_PERIOD_MS), TestTimeout::mediumMs());
    QVERIFY(!queue->_ignoreIntervalAck(message, ack));
}

void MessageIntervalCommandTest::_testIntervalProgressKeepsDeadline()
{
    auto* queue = _queue();
    QVERIFY(queue);
    _sendInterval(MAVLINK_MSG_ID_HOME_POSITION, 1000000);
    const int index = queue->findEntryIndex(AUTOPILOT_COMPONENT, INTERVAL_COMMAND);
    QVERIFY(index >= 0);
    const QElapsedTimer original = queue->_list.at(index).elapsedTimer;
    QTRY_VERIFY_WITH_TIMEOUT(original.elapsed() > 0, TestTimeout::shortMs());

    _receive(_intervalAck(1, MAV_RESULT_IN_PROGRESS));
    QVERIFY(queue->isPending(AUTOPILOT_COMPONENT, INTERVAL_COMMAND));
    QVERIFY(queue->_list.at(index).elapsedTimer == original);
    _receive(_intervalAck(2));
    QVERIFY(!queue->isPending(AUTOPILOT_COMPONENT, INTERVAL_COMMAND));
}

void MessageIntervalCommandTest::_testInvalidComponent()
{
    QSignalSpy results(vehicle(), &Vehicle::mavCommandResult);
    for (const int compId : {0, -1, 256}) {
        expectAppMessage(QRegularExpression(QStringLiteral("Invalid target component %1").arg(compId)));
        vehicle()->sendMavCommand(compId, INTERVAL_COMMAND, true, MAVLINK_MSG_ID_HOME_POSITION, 1000000);
        verifyExpectedLogMessage();
        QVERIFY(!vehicle()->isMavCommandPending(compId, INTERVAL_COMMAND));
    }
    QCOMPARE(intervalFailureCodes(results), (QList<int>(3, Vehicle::MavCmdResultFailureCancelled)));
    QCOMPARE(_sentIntervals.size(), 0);
}

void MessageIntervalCommandTest::_testLateAckDuringQuietPeriod()
{
    QElapsedTimer sinceTimeout;
    QSignalSpy results(vehicle(), &Vehicle::mavCommandResult);
    const QMetaObject::Connection timeoutConnection = connect(
        vehicle(), &Vehicle::mavCommandResult, this, [&sinceTimeout](quint32, int, int command, int, int failure) {
            if (command == INTERVAL_COMMAND && failure == Vehicle::MavCmdResultFailureNoResponseToCommand) {
                sinceTimeout.start();
            }
        });
    const auto disconnectTimeout = qScopeGuard([timeoutConnection]() { disconnect(timeoutConnection); });
    {
        TestFixtures::MavCommandAckTimeoutFixture shortAckTimeout;
        _sendInterval(MAVLINK_MSG_ID_HOME_POSITION, 1000000);
        vehicle()->setPIDTuningTelemetryMode(Vehicle::ModeRateAndAttitude);
        QTRY_VERIFY_WITH_TIMEOUT(sinceTimeout.isValid(), TestTimeout::shortMs());
    }
    QCOMPARE(intervalFailureCodes(results), QList<int>{Vehicle::MavCmdResultFailureNoResponseToCommand});

    const auto lateAck = _intervalAck(1);
    mavlink_command_ack_t decoded{};
    mavlink_msg_command_ack_decode(&lateAck, &decoded);
    auto* queue = _queue();
    QVERIFY(queue);
    QVERIFY(queue->_ignoreIntervalAck(lateAck, decoded));

    _sendAck(INTERVAL_COMMAND, MAV_RESULT_ACCEPTED);
    QCoreApplication::sendPostedEvents();
    QCOMPARE(_intervalCount(), 1);
    QCOMPARE(intervalFailureCodes(results).size(), 1);

    QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 2, TestTimeout::mediumMs());
    // The result signal follows the start of the quiet timer.
    QVERIFY(sinceTimeout.elapsed() >= EXPECTED_QUIET_PERIOD_MS - TIMING_MARGIN_MS);
    QCOMPARE(_sentIntervals.constLast(), (QPair<int, float>{MAVLINK_MSG_ID_ATTITUDE_TARGET, TUNING_INTERVAL_US}));

    _sendAck(INTERVAL_COMMAND, MAV_RESULT_ACCEPTED);
    QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 3, TestTimeout::shortMs());
    QCOMPARE(_sentIntervals.constLast().first, MAVLINK_MSG_ID_ATTITUDE_QUATERNION);
    _sendAck(INTERVAL_COMMAND, MAV_RESULT_ACCEPTED);
    QTRY_VERIFY_WITH_TIMEOUT(!vehicle()->isMavCommandPending(AUTOPILOT_COMPONENT, INTERVAL_COMMAND),
                             TestTimeout::shortMs());
}

void MessageIntervalCommandTest::_testTuningFailure_data()
{
    QTest::addColumn<bool>("timeout");
    QTest::newRow("negative-ack") << false;
    QTest::newRow("no-ack") << true;
}

void MessageIntervalCommandTest::_testTuningFailure()
{
    QFETCH(bool, timeout);
    vehicle()->setPIDTuningTelemetryMode(Vehicle::ModeRateAndAttitude);
    QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 1, TestTimeout::shortMs());

    expectAppMessage(
        QRegularExpression(timeout ? QStringLiteral("did not respond to command.*ATTITUDE_QUATERNION")
                                   : QStringLiteral("rejected message interval command.*ATTITUDE_QUATERNION")));
    {
        std::optional<TestFixtures::MavCommandAckTimeoutFixture> shortAckTimeout;
        if (timeout) {
            shortAckTimeout.emplace();
        }
        _sendAck(INTERVAL_COMMAND, MAV_RESULT_ACCEPTED);
        QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 2, TestTimeout::shortMs());
    }
    vehicle()->setPIDTuningTelemetryMode(Vehicle::ModeVelocityAndPosition);
    if (!timeout) {
        _sendAck(INTERVAL_COMMAND, MAV_RESULT_DENIED);
    }

    QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 3, TestTimeout::mediumMs());
    verifyExpectedLogMessage();
    QCOMPARE(_sentIntervals.constLast(), (QPair<int, float>{MAVLINK_MSG_ID_ATTITUDE_QUATERNION, 0}));
    _sendAck(INTERVAL_COMMAND, MAV_RESULT_DENIED);
    QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 4, TestTimeout::shortMs());
    QCOMPARE(_sentIntervals.constLast(), (QPair<int, float>{MAVLINK_MSG_ID_ATTITUDE_TARGET, 0}));
    _sendAck(INTERVAL_COMMAND, MAV_RESULT_ACCEPTED);
    QTRY_VERIFY_WITH_TIMEOUT(!vehicle()->isMavCommandPending(AUTOPILOT_COMPONENT, INTERVAL_COMMAND),
                             TestTimeout::shortMs());
    QCOMPARE(_intervalCount(), 4);
}

void MessageIntervalCommandTest::_testCommLossCancelsTuning_data()
{
    QTest::addColumn<bool>("restoreRejected");
    QTest::newRow("reconnect-restores-both") << false;
    QTest::newRow("leaving-page-retries-failed-restore") << true;
}

void MessageIntervalCommandTest::_testCommLossCancelsTuning()
{
    QFETCH(bool, restoreRejected);
    QSignalSpy results(vehicle(), &Vehicle::mavCommandResult);
    QElapsedTimer sinceLoss;
    auto* linkManager = vehicle()->vehicleLinkManager();
    const auto lossConnection =
        connect(linkManager, &VehicleLinkManager::communicationLostChanged, this, [&sinceLoss](bool lost) {
            if (lost) {
                sinceLoss.start();
            }
        });
    const auto disconnectLoss = qScopeGuard([lossConnection] { disconnect(lossConnection); });
    {
        TestFixtures::MavCommandAckTimeoutFixture longAckTimeout(TestTimeout::mediumMs());
        vehicle()->setPIDTuningTelemetryMode(Vehicle::ModeRateAndAttitude);
        QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 1, TestTimeout::shortMs());
        QCOMPARE(_sentIntervals.constLast(), (QPair<int, float>{MAVLINK_MSG_ID_ATTITUDE_TARGET, TUNING_INTERVAL_US}));
        _receive(_intervalAck(1));
        QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 2, TestTimeout::shortMs());
        QCOMPARE(_sentIntervals.constLast(),
                 (QPair<int, float>{MAVLINK_MSG_ID_ATTITUDE_QUATERNION, TUNING_INTERVAL_US}));
        _sendInterval(MAVLINK_MSG_ID_HOME_POSITION, 1000000);
        linkManager->setCommunicationLostEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(linkManager->communicationLost(), TestTimeout::mediumMs());
    }

    QCOMPARE(intervalFailureCodes(results), QList<int>{Vehicle::MavCmdResultFailureCancelled});
    QVERIFY(!vehicle()->isMavCommandPending(AUTOPILOT_COMPONENT, INTERVAL_COMMAND));
    QCOMPARE(_intervalCount(), 2);

    // The old ACK is the first packet on regain. It must still be fresh when the restore starts.
    QTRY_VERIFY_WITH_TIMEOUT(sinceLoss.elapsed() >= EXPECTED_QUIET_PERIOD_MS / 2, TestTimeout::mediumMs());
    const auto lateAck = _intervalAck(2);
    _receive(lateAck);
    QVERIFY(!linkManager->communicationLost());
    linkManager->setCommunicationLostEnabled(false);
    QVERIFY(vehicle()->isMavCommandPending(AUTOPILOT_COMPONENT, INTERVAL_COMMAND));
    QCOMPARE(_sentIntervals.size(), 2);

    QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 3, TestTimeout::mediumMs());
    QVERIFY(sinceLoss.elapsed() >= EXPECTED_QUIET_PERIOD_MS - TIMING_MARGIN_MS);
    QCOMPARE(_sentIntervals.constLast(), (QPair<int, float>{MAVLINK_MSG_ID_ATTITUDE_QUATERNION, 0}));
    _receive(lateAck);
    QCOMPARE(_sentIntervals.size(), 3);
    _receive(_intervalAck(3, restoreRejected ? MAV_RESULT_DENIED : MAV_RESULT_ACCEPTED));
    QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 4, TestTimeout::shortMs());
    QCOMPARE(_sentIntervals.constLast(), (QPair<int, float>{MAVLINK_MSG_ID_ATTITUDE_TARGET, 0}));
    _receive(_intervalAck(4));
    QVERIFY(!vehicle()->isMavCommandPending(AUTOPILOT_COMPONENT, INTERVAL_COMMAND));

    vehicle()->setPIDTuningTelemetryMode(Vehicle::ModeDisabled);
    if (restoreRejected) {
        QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 5, TestTimeout::shortMs());
        QCOMPARE(_sentIntervals.constLast(), (QPair<int, float>{MAVLINK_MSG_ID_ATTITUDE_QUATERNION, 0}));
        _receive(_intervalAck(5));
    }
    QVERIFY(!vehicle()->isMavCommandPending(AUTOPILOT_COMPONENT, INTERVAL_COMMAND));
    QCOMPARE(_sentIntervals.size(), restoreRejected ? 5 : 4);
}

void MessageIntervalCommandTest::_testVehicleDestructionCompletesRequests()
{
    QPointer<Vehicle> guard(vehicle());
    auto* queue = vehicle()->findChild<MavCommandQueue*>();
    QVERIFY(queue);
    auto results = std::make_shared<QList<QPair<int, int>>>();
    const auto sendTracked = [queue, results](int id) {
        auto messageId = std::make_shared<int>(id);
        queue->setMessageInterval(
            AUTOPILOT_COMPONENT, id, 1000000, false,
            [results, messageId](const mavlink_command_ack_t&, Vehicle::MavCmdResultFailureCode_t failureCode, bool) {
                results->append({*messageId, failureCode});
            });
        return std::weak_ptr<int>(messageId);
    };

    const auto activeRequest = sendTracked(MAVLINK_MSG_ID_HOME_POSITION);
    vehicle()->setPIDTuningTelemetryMode(Vehicle::ModeRateAndAttitude);
    const auto waitingRequest = sendTracked(MAVLINK_MSG_ID_BATTERY_STATUS);
    QTRY_COMPARE_WITH_TIMEOUT(_intervalCount(), 1, TestTimeout::shortMs());

    _disconnectMockLink();
    QTRY_VERIFY_WITH_TIMEOUT(guard.isNull(), TestTimeout::mediumMs());
    QCOMPARE(*results,
             (QList<QPair<int, int>>{{MAVLINK_MSG_ID_HOME_POSITION, Vehicle::MavCmdResultFailureVehicleDestroyed},
                                     {MAVLINK_MSG_ID_BATTERY_STATUS, Vehicle::MavCmdResultFailureVehicleDestroyed}}));
    QVERIFY(activeRequest.expired());
    QVERIFY(waitingRequest.expired());
}

UT_REGISTER_TEST(MessageIntervalCommandTest, TestLabel::Integration, TestLabel::Vehicle)
