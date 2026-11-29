#pragma once

#include "BaseClasses/VehicleTest.h"
#include "MAVLinkLib.h"

class MavCommandQueue;

class MessageIntervalCommandTest : public VehicleTestNoInitialConnect
{
    Q_OBJECT

public:
    MessageIntervalCommandTest();

private slots:
    void init() override;
    void _testSerializesAndCoalesces();
    void _testExplicitRequestPriority();
    void _testOnlyOwnAckAdvancesTuning();
    void _testAckTargets();
    void _testAckSequenceWrap();
    void _testAckFingerprintExpires();
    void _testIntervalProgressKeepsDeadline();
    void _testInvalidComponent();
    void _testLateAckDuringQuietPeriod();
    void _testTuningFailure_data();
    void _testTuningFailure();
    void _testCommLossCancelsTuning_data();
    void _testCommLossCancelsTuning();
    void _testVehicleDestructionCompletesRequests();

private:
    void _sendInterval(int messageId, float intervalUs, int compId = MAV_COMP_ID_AUTOPILOT1);
    void _sendAck(MAV_CMD command, MAV_RESULT result);
    mavlink_message_t _intervalAck(uint8_t sequence, MAV_RESULT result = MAV_RESULT_ACCEPTED, quint32 targetSystem = 0,
                                   uint8_t targetComponent = 0, int detail = 0) const;
    void _receive(const mavlink_message_t& message);
    MavCommandQueue* _queue() const;
    int _intervalCount() const;

    QList<QPair<int, float>> _sentIntervals;
};
