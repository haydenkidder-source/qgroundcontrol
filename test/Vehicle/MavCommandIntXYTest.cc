#include "MavCommandIntXYTest.h"

#include <limits>

#include "MAVLinkLib.h"
#include "MockLink.h"
#include "Vehicle.h"

void MavCommandIntXYTest::_encodesXY_data()
{
    QTest::addColumn<MAV_FRAME>("frame");
    QTest::addColumn<double>("x");
    QTest::addColumn<double>("y");
    QTest::addColumn<int32_t>("expectedX");
    QTest::addColumn<int32_t>("expectedY");

    constexpr double UNSET = std::numeric_limits<double>::quiet_NaN();
    constexpr double INF = std::numeric_limits<double>::infinity();
    constexpr double MAX_FINITE = std::numeric_limits<double>::max();

    // These products land just below their intended integer magnitude in double precision.
    QTest::newRow("round-global-drift") << MAV_FRAME_GLOBAL << 47.0049995 << -128.4000003 << int32_t{470049995}
                                        << int32_t{-1284000003};
    QTest::newRow("round-global-drift-negated")
        << MAV_FRAME_GLOBAL << -47.0049995 << 128.4000003 << int32_t{-470049995} << int32_t{1284000003};
    QTest::newRow("round-global-half-away") << MAV_FRAME_GLOBAL << 2.5e-7 << -2.5e-7 << int32_t{3} << int32_t{-3};
    QTest::newRow("scale-global-exact") << MAV_FRAME_GLOBAL_RELATIVE_ALT << 47.125 << -122.25 << int32_t{471250000}
                                        << int32_t{-1222500000};
    QTest::newRow("nonfinite-nan-x") << MAV_FRAME_GLOBAL << UNSET << -122.25 << int32_t{INT32_MAX}
                                     << int32_t{-1222500000};
    QTest::newRow("nonfinite-nan-y") << MAV_FRAME_GLOBAL << 47.125 << UNSET << int32_t{471250000} << int32_t{INT32_MAX};
    QTest::newRow("nonfinite-infinities")
        << MAV_FRAME_GLOBAL << INF << -INF << int32_t{INT32_MAX} << int32_t{INT32_MAX};
    QTest::newRow("clamp-finite-extremes")
        << MAV_FRAME_GLOBAL << 1e12 << -1e12 << int32_t{INT32_MAX} << int32_t{INT32_MIN};
    QTest::newRow("clamp-finite-scale-overflow")
        << MAV_FRAME_GLOBAL << MAX_FINITE << -MAX_FINITE << int32_t{INT32_MAX} << int32_t{INT32_MIN};

    QTest::newRow("scale-local-ned") << MAV_FRAME_LOCAL_NED << 1.23456 << -1.23454 << int32_t{12346} << int32_t{-12345};
    QTest::newRow("scale-local-enu-negated")
        << MAV_FRAME_LOCAL_ENU << -1.23456 << 1.23454 << int32_t{-12346} << int32_t{12345};
    QTest::newRow("scale-local-offset-ned")
        << MAV_FRAME_LOCAL_OFFSET_NED << 1.23456 << -1.23454 << int32_t{12346} << int32_t{-12345};
    QTest::newRow("scale-body-ned") << MAV_FRAME_BODY_NED << 1.23456 << -1.23454 << int32_t{12346} << int32_t{-12345};
    QTest::newRow("scale-body-offset-ned")
        << MAV_FRAME_BODY_OFFSET_NED << 1.23456 << -1.23454 << int32_t{12346} << int32_t{-12345};
    QTest::newRow("scale-body-frd") << MAV_FRAME_BODY_FRD << 1.23456 << -1.23454 << int32_t{12346} << int32_t{-12345};
    QTest::newRow("scale-local-frd") << MAV_FRAME_LOCAL_FRD << 1.23456 << -1.23454 << int32_t{12346} << int32_t{-12345};
    QTest::newRow("scale-local-flu") << MAV_FRAME_LOCAL_FLU << 1.23456 << -1.23454 << int32_t{12346} << int32_t{-12345};
    QTest::newRow("scale-mission-unscaled") << MAV_FRAME_MISSION << 123.0 << -456.0 << int32_t{123} << int32_t{-456};
}

void MavCommandIntXYTest::_encodesXY()
{
    QFETCH(MAV_FRAME, frame);
    QFETCH(double, x);
    QFETCH(double, y);
    QFETCH(int32_t, expectedX);
    QFETCH(int32_t, expectedY);

    QVERIFY(vehicle());
    QVERIFY(mockLink());

    mockLink()->clearReceivedMavCommandCounts();
    mockLink()->clearReceivedMavlinkMessageCounts();
    vehicle()->sendMavCommandInt(vehicle()->defaultComponentId(), MAV_CMD_DO_REPOSITION, frame, false, -1.0f, 0.0f,
                                 0.0f, 0.0f, x, y, 10.0f);
    QVERIFY_TRUE_WAIT(mockLink()->receivedMavCommandCount(MAV_CMD_DO_REPOSITION) == 1, TestTimeout::mediumMs());

    mavlink_message_t message{};
    QVERIFY(mockLink()->lastReceivedMavlinkMessage(MAVLINK_MSG_ID_COMMAND_INT, message));
    mavlink_command_int_t command{};
    mavlink_msg_command_int_decode(&message, &command);
    QCOMPARE(command.command, static_cast<uint16_t>(MAV_CMD_DO_REPOSITION));
    QCOMPARE(command.frame, static_cast<uint8_t>(frame));
    QCOMPARE(command.x, expectedX);
    QCOMPARE(command.y, expectedY);
}

UT_REGISTER_TEST(MavCommandIntXYTest, TestLabel::Integration, TestLabel::Vehicle)
