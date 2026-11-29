#include "MAVLinkStreamConfigTest.h"

#include <utility>

#include <QtCore/QList>
#include <QtCore/QPair>

#include "MAVLinkLib.h"
#include "MAVLinkStreamConfig.h"

namespace {

// 100 Hz in microseconds — must match the static constexpr in MAVLinkStreamConfig.cc
constexpr int kHighRate = static_cast<int>(1000000.0 / 100.0);

struct StreamIntervalRequests
{
    void operator()(int id, int intervalUs, bool, VehicleTypes::MessageIntervalResultHandler resultHandler)
    {
        calls.append({id, intervalUs});
        pendingResult = std::move(resultHandler);
    }

    void finish(MAV_RESULT result, VehicleTypes::MavCmdResultFailureCode_t failure, bool sent = true)
    {
        QVERIFY(pendingResult);
        mavlink_command_ack_t ack{};
        ack.command = MAV_CMD_SET_MESSAGE_INTERVAL;
        ack.result = result;
        std::exchange(pendingResult, {})(ack, failure, sent);
    }

    void accept() { finish(MAV_RESULT_ACCEPTED, VehicleTypes::MavCmdResultCommandResultOnly); }

    QList<QPair<int, int>> calls;
    VehicleTypes::MessageIntervalResultHandler pendingResult;
};

} // namespace

// Construction: no callback is invoked, object starts in Idle state (verified
// indirectly by the absence of any callback and by the behaviour of subsequent calls).
void MAVLinkStreamConfigTest::_testInitialState()
{
    StreamIntervalRequests requests;
    const auto& calls = requests.calls;
    MAVLinkStreamConfig config(std::ref(requests));

    // No callback should fire on construction.
    QVERIFY(calls.isEmpty());

    QVERIFY(!requests.pendingResult);
}

// setHighRateRateAndAttitude() from Idle with no previously configured messages:
//   - No restore phase (changedIds is empty), transitions immediately to Configuring.
//   - First callback fires synchronously during the configure call itself.
//   - Each accepted request advances to the next message.
//   - Messages are emitted in last-in / first-out order from _desiredRates.
void MAVLinkStreamConfigTest::_testSetHighRateRateAndAttitude()
{
    StreamIntervalRequests requests;
    const auto& calls = requests.calls;
    MAVLinkStreamConfig config(std::ref(requests));

    config.setHighRateRateAndAttitude();

    // First message fires synchronously.
    QCOMPARE(calls.size(), 1);
    QCOMPARE(calls[0].first,  MAVLINK_MSG_ID_ATTITUDE_TARGET);
    QCOMPARE(calls[0].second, kHighRate);

    requests.accept();

    QCOMPARE(calls.size(), 2);
    QCOMPARE(calls[1].first,  MAVLINK_MSG_ID_ATTITUDE_QUATERNION);
    QCOMPARE(calls[1].second, kHighRate);

    // The final result leaves no pending request.
    requests.accept();
    QVERIFY(!requests.pendingResult);
    QCOMPARE(calls.size(), 2);
}

// setHighRateVelAndPos() follows the same pattern with different message IDs.
void MAVLinkStreamConfigTest::_testSetHighRateVelAndPos()
{
    StreamIntervalRequests requests;
    const auto& calls = requests.calls;
    MAVLinkStreamConfig config(std::ref(requests));

    config.setHighRateVelAndPos();

    QCOMPARE(calls.size(), 1);
    QCOMPARE(calls[0].first,  MAVLINK_MSG_ID_POSITION_TARGET_LOCAL_NED);
    QCOMPARE(calls[0].second, kHighRate);

    requests.accept();

    QCOMPARE(calls.size(), 2);
    QCOMPARE(calls[1].first,  MAVLINK_MSG_ID_LOCAL_POSITION_NED);
    QCOMPARE(calls[1].second, kHighRate);

    requests.accept();
    QVERIFY(!requests.pendingResult);
    QCOMPARE(calls.size(), 2);
}

// setHighRateAltAirspeed() follows the same pattern with different message IDs.
void MAVLinkStreamConfigTest::_testSetHighRateAltAirspeed()
{
    StreamIntervalRequests requests;
    const auto& calls = requests.calls;
    MAVLinkStreamConfig config(std::ref(requests));

    config.setHighRateAltAirspeed();

    QCOMPARE(calls.size(), 1);
    QCOMPARE(calls[0].first,  MAVLINK_MSG_ID_VFR_HUD);
    QCOMPARE(calls[0].second, kHighRate);

    requests.accept();

    QCOMPARE(calls.size(), 2);
    QCOMPARE(calls[1].first,  MAVLINK_MSG_ID_NAV_CONTROLLER_OUTPUT);
    QCOMPARE(calls[1].second, kHighRate);

    requests.accept();
    QVERIFY(!requests.pendingResult);
    QCOMPARE(calls.size(), 2);
}

// After fully configuring two messages, restoreDefaults() should emit rate=0
// for each previously configured message ID (in reverse push order).
void MAVLinkStreamConfigTest::_testRestoreDefaultsAfterConfigure()
{
    StreamIntervalRequests requests;
    const auto& calls = requests.calls;
    MAVLinkStreamConfig config(std::ref(requests));

    // Configure attitude messages fully.
    config.setHighRateRateAndAttitude();     // callback[0]: ATTITUDE_TARGET, kHighRate
    requests.accept();                       // callback[1]: ATTITUDE_QUATERNION, kHighRate
    requests.accept();                       // → Idle, _changedIds = [ATTITUDE_TARGET, ATTITUDE_QUATERNION]
    QCOMPARE(calls.size(), 2);

    requests.calls.clear();
    config.restoreDefaults();

    // Restore fires synchronously for the last pushed ID (ATTITUDE_QUATERNION was pushed second).
    QCOMPARE(calls.size(), 1);
    QCOMPARE(calls[0].first,  MAVLINK_MSG_ID_ATTITUDE_QUATERNION);
    QCOMPARE(calls[0].second, 0);

    requests.accept();

    QCOMPARE(calls.size(), 2);
    QCOMPARE(calls[1].first,  MAVLINK_MSG_ID_ATTITUDE_TARGET);
    QCOMPARE(calls[1].second, 0);

    // The final restore result leaves no pending request.
    requests.accept();
    QVERIFY(!requests.pendingResult);
    QCOMPARE(calls.size(), 2);
}

// restoreDefaults() from Idle (no previously configured messages) is a no-op.
void MAVLinkStreamConfigTest::_testRestoreDefaultsFromIdle()
{
    StreamIntervalRequests requests;
    const auto& calls = requests.calls;
    MAVLinkStreamConfig config(std::ref(requests));

    config.restoreDefaults();
    QVERIFY(calls.isEmpty());

    QVERIFY(!requests.pendingResult);
}

// Calling setHighRateVelAndPos() while setHighRateRateAndAttitude() is mid-flight
// (one message already sent, one still pending) should:
//   1. Abandon the pending ATTITUDE_QUATERNION message.
//   2. Restore the already-sent ATTITUDE_TARGET (rate=0).
//   3. Then configure the vel+pos messages.
void MAVLinkStreamConfigTest::_testInterruptConfigureWithNewRequest()
{
    StreamIntervalRequests requests;
    const auto& calls = requests.calls;
    MAVLinkStreamConfig config(std::ref(requests));

    // Start attitude configure — first message fires synchronously.
    config.setHighRateRateAndAttitude();
    QCOMPARE(calls.size(), 1);
    QCOMPARE(calls[0].first,  MAVLINK_MSG_ID_ATTITUDE_TARGET);
    QCOMPARE(calls[0].second, kHighRate);

    // Interrupt before sending the second message.
    config.setHighRateVelAndPos();

    // The interrupt is staged; no extra callbacks yet.
    QCOMPARE(calls.size(), 1);

    // Next ack detects a pending _nextState and begins restoring.
    // ATTITUDE_TARGET (the only changedId) gets rate=0 synchronously inside nextDesiredRate.
    requests.accept();
    QCOMPARE(calls.size(), 2);
    QCOMPARE(calls[1].first,  MAVLINK_MSG_ID_ATTITUDE_TARGET);
    QCOMPARE(calls[1].second, 0);

    // Ack for the restore → changedIds empty → switch to Configuring vel+pos.
    // POSITION_TARGET_LOCAL_NED fires synchronously.
    requests.accept();
    QCOMPARE(calls.size(), 3);
    QCOMPARE(calls[2].first,  MAVLINK_MSG_ID_POSITION_TARGET_LOCAL_NED);
    QCOMPARE(calls[2].second, kHighRate);

    // Ack → LOCAL_POSITION_NED.
    requests.accept();
    QCOMPARE(calls.size(), 4);
    QCOMPARE(calls[3].first,  MAVLINK_MSG_ID_LOCAL_POSITION_NED);
    QCOMPARE(calls[3].second, kHighRate);

    // Ack → Idle, no more calls.
    requests.accept();
    QVERIFY(!requests.pendingResult);
    QCOMPARE(calls.size(), 4);
}

void MAVLinkStreamConfigTest::_testTuningFailure_data()
{
    QTest::addColumn<int>("result");
    QTest::addColumn<int>("failure");
    QTest::newRow("rejected-ack") << int(MAV_RESULT_DENIED) << int(VehicleTypes::MavCmdResultCommandResultOnly);
    QTest::newRow("local-failure") << int(MAV_RESULT_ACCEPTED)
                                   << int(VehicleTypes::MavCmdResultFailureNoResponseToCommand);
}

void MAVLinkStreamConfigTest::_testTuningFailure()
{
    QFETCH(int, result);
    QFETCH(int, failure);
    StreamIntervalRequests requests;
    MAVLinkStreamConfig config(std::ref(requests));
    config.setHighRateRateAndAttitude();

    requests.finish(static_cast<MAV_RESULT>(result), static_cast<VehicleTypes::MavCmdResultFailureCode_t>(failure));
    QCOMPARE(requests.calls.size(), 2);
    QCOMPARE(requests.calls.constLast(), (QPair<int, int>{MAVLINK_MSG_ID_ATTITUDE_TARGET, 0}));
    requests.accept();
    QVERIFY(!requests.pendingResult);
}

void MAVLinkStreamConfigTest::_testFailedRestoreRetriedBeforeNextMode()
{
    StreamIntervalRequests requests;
    MAVLinkStreamConfig config(std::ref(requests));
    config.setHighRateRateAndAttitude();
    requests.accept();
    requests.accept();
    config.restoreDefaults();
    QCOMPARE(requests.calls.constLast(), (QPair<int, int>{MAVLINK_MSG_ID_ATTITUDE_QUATERNION, 0}));
    requests.finish(MAV_RESULT_DENIED, VehicleTypes::MavCmdResultCommandResultOnly);
    QCOMPARE(requests.calls.constLast(), (QPair<int, int>{MAVLINK_MSG_ID_ATTITUDE_TARGET, 0}));
    requests.accept();
    QVERIFY(!requests.pendingResult);
    QCOMPARE(requests.calls.size(), 4);

    config.setHighRateVelAndPos();
    QCOMPARE(requests.calls.constLast(), (QPair<int, int>{MAVLINK_MSG_ID_ATTITUDE_QUATERNION, 0}));
    requests.finish(MAV_RESULT_ACCEPTED, VehicleTypes::MavCmdResultFailureNoResponseToCommand);
    QVERIFY(!requests.pendingResult);
    QCOMPARE(requests.calls.size(), 5);

    config.setHighRateVelAndPos();
    QCOMPARE(requests.calls.constLast(), (QPair<int, int>{MAVLINK_MSG_ID_ATTITUDE_QUATERNION, 0}));
    requests.accept();
    QCOMPARE(requests.calls.constLast(), (QPair<int, int>{MAVLINK_MSG_ID_POSITION_TARGET_LOCAL_NED, kHighRate}));
}

void MAVLinkStreamConfigTest::_testUnsentTuningRequestIsNotRestored()
{
    StreamIntervalRequests requests;
    MAVLinkStreamConfig config(std::ref(requests));
    config.setHighRateRateAndAttitude();
    requests.accept();
    requests.finish(MAV_RESULT_FAILED, VehicleTypes::MavCmdResultFailureCancelled, false);
    QCOMPARE(requests.calls.constLast(), (QPair<int, int>{MAVLINK_MSG_ID_ATTITUDE_TARGET, 0}));
    requests.accept();
    QVERIFY(!requests.pendingResult);
}

UT_REGISTER_TEST(MAVLinkStreamConfigTest, TestLabel::Unit)
