#pragma once

#include <QtCore/QMap>
#include <QtCore/QObject>
#include <QtCore/QTimer>

#include "MAVLinkLib.h"

class MockLink;

class MockLinkMissionItemHandler : public QObject
{
    Q_OBJECT

public:
    MockLinkMissionItemHandler(MockLink *mockLink);
    ~MockLinkMissionItemHandler();

    // Prepares for destruction on correct thread
    void shutdown();

    /// Called to handle mission item related messages. All messages should be passed to this method.
    /// It will handle the appropriate set.
    ///     @return true: message handled
    bool handleMavlinkMessage(const mavlink_message_t &msg);

    enum FailureMode_t
    {
        FailNone,                          // No failures
        FailReadRequestListNoResponse,     // Don't send MISSION_COUNT in response to MISSION_REQUEST_LIST
        FailReadRequestListFirstResponse,  // Don't send MISSION_COUNT in response to first MISSION_REQUEST_LIST, allow
                                           // subsequent to go through
        FailReadRequest0NoResponse,        // Don't send MISSION_ITEM in response to MISSION_REQUEST item 0
        FailReadRequest1NoResponse,        // Don't send MISSION_ITEM in response to MISSION_REQUEST item 1
        FailReadRequest1FirstResponse,  // Don't send MISSION_ITEM in response to MISSION_REQUEST item 1 on first try,
                                        // allow subsequent request to go through
        FailReadRequest0IncorrectSequence,   // Respond to MISSION_REQUEST 0 with incorrect sequence number in
                                             // MISSION_ITEM
        FailReadRequest1IncorrectSequence,   // Respond to MISSION_REQUEST 1 with incorrect sequence number in
                                             // MISSION_ITEM
        FailReadRequest0ErrorAck,            // Respond to MISSION_REQUEST 0 with MISSION_ACK error
        FailReadRequest1ErrorAck,            // Respond to MISSION_REQUEST 1 bogus MISSION_ACK error
        FailWriteMissionCountNoResponse,     // Don't respond to MISSION_COUNT with MISSION_REQUEST 0
        FailWriteMissionCountFirstResponse,  // Don't respond to first MISSION_COUNT with MISSION_REQUEST 0, respond to
                                             // subsequent MISSION_COUNT requests
        FailWriteRequest1NoResponse,         // Don't respond to MISSION_ITEM 0 with MISSION_REQUEST 1
        FailWriteRequest1FirstResponse,      // Don't respond to first MISSION_ITEM 0 with MISSION_REQUEST 1, respond on
                                             // subsequent attempts (simulates a dropped request mid-upload)
        FailWriteRequest0IncorrectSequence,  // Item 0 MISSION_REQUEST sent has wrong sequence number
        FailWriteRequest1IncorrectSequence,  // Item 1 MISSION_REQUEST sent has wrong sequence number
        FailWriteRequest0ErrorAck,           // Instead of sending MISSION_REQUEST 0, send MISSION_ACK error
        FailWriteRequest1ErrorAck,           // Instead of sending MISSION_REQUEST 1, send MISSION_ACK error
        FailWriteFinalAckNoResponse,         // Don't send the final MISSION_ACK
        FailWriteFinalAckFirstResponse,      // Drop final ACK once; accept a full restart, reject duplicate items
        FailWriteFinalAckDuplicateAccepted,  // Drop final ACK per upload; accept only a duplicate last item
        FailWriteFinalAckErrorOnResend,      // Drop final ACK per upload; reject duplicate items
        FailWriteRequest1ThenFinalAckNoResponse,  // Drop one mid-upload request, then all final ACKs
        FailWriteRestartEarlyAck,                 // Drop a mid-upload request, then ACK the restart before any items
        FailWriteFinalAckErrorAck,                // Send an error as the final MISSION_ACK
        FailWriteFinalAckMissingRequests,         // Send the MISSION_ACK before all items have been requested
        FailReadRequest1Delayed,                  // Delay the first answer for item 1 and suppress retry answers
        FailWriteRequest1Delayed,                 // Delay the first request for item 1
        FailWriteItem1Dropped,                    // Discard the first item 1 and request it again
        FailWriteItem1DuplicateNak,               // Request item 1 twice and NAK the late copy
        FailWriteItem1DroppedThenRestartErrorAck,
    };

    /// Sets a failure mode for unit testing
    ///     @param failureMode Type of failure to simulate
    ///     @param failureAckResult Error to send if one the ack error modes
    void setFailureMode(FailureMode_t failureMode, MAV_MISSION_RESULT failureAckResult);

    /// Called to send a MISSION_ACK message while the MissionManager is in idle state
    void sendUnexpectedMissionAck(MAV_MISSION_RESULT ackType);

    /// Called to send a MISSION_ITEM message while the MissionManager is in idle state
    void sendUnexpectedMissionItem();

    /// Called to send a MISSION_REQUEST message while the MissionManager is in idle state
    void sendUnexpectedMissionRequest();

    /// Reset the state of the MissionItemHandler to no items, no transactions in progress.
    void reset()
    {
        _delayedWriteRequestTimer.stop();
        _missionItems.clear();
        _fenceItems.clear();
        _rallyItems.clear();
        _writeSequenceCount = 0;
        _writeSequenceIndex = 0;
        _requestListCounts.clear();
        _failReadRequestListFirstResponse = true;
        _failReadRequest1FirstResponse = true;
        _failWriteMissionCountFirstResponse = true;
        _failWriteRequest1FirstResponse = true;
        _failWriteFinalAckFirstResponse = true;
        _failWriteItem1FirstResponse = true;
    }

    /// Test-only: seeds a simple multirotor mission (takeoff, waypoint, RTL) so that a
    /// connecting GCS will download a non-empty mission.
    void loadSimpleMultirotorMission();

    void setFenceItems(const QList<mavlink_mission_item_int_t>& items)
    {
        _fenceItems.clear();
        for (qsizetype i = 0; i < items.count(); ++i) {
            _fenceItems[static_cast<uint16_t>(i)] = items[i];
        }
    }

    /// The fence items as stored, in sequence order.
    QList<mavlink_mission_item_int_t> fenceItems() const { return _fenceItems.values(); }

    void setSendHomePositionOnEmptyList(bool sendHomePositionOnEmptyList) { _sendHomePositionOnEmptyList = sendHomePositionOnEmptyList; }

    int requestListCount(MAV_MISSION_TYPE type) const { return _requestListCounts.value(type, 0); }
    void clearRequestListCounts() { _requestListCounts.clear(); }

private slots:
    void _missionItemResponseTimeout();

private:
    void _handleMissionRequestList(const mavlink_message_t &msg);
    void _handleMissionRequest(const mavlink_message_t &msg);
    void _handleMissionItem(const mavlink_message_t &msg);
    void _handleMissionCount(const mavlink_message_t &msg);
    void _handleMissionClearAll(const mavlink_message_t &msg);
    void _requestNextMissionItem(int sequenceNumber);
    void _sendAck(MAV_MISSION_RESULT ackType) const;
    void _startMissionItemResponseTimer();

    MockLink *_mockLink = nullptr;

    int _writeSequenceCount = 0;    ///< Numbers of items about to be written
    int _writeSequenceIndex = 0;    ///< Current index being reqested

    typedef QMap<uint16_t, mavlink_mission_item_int_t> MissionItemList_t;

    MAV_MISSION_TYPE _requestType = MAV_MISSION_TYPE_MISSION;
    MissionItemList_t _missionItems;
    MissionItemList_t _fenceItems;
    MissionItemList_t _rallyItems;

    QTimer _missionItemResponseTimer;
    QTimer _delayedWriteRequestTimer;
    FailureMode_t _failureMode = FailNone;
    MAV_MISSION_RESULT _failureAckResult;
    bool _sendHomePositionOnEmptyList = false;
    bool _failReadRequestListFirstResponse = true;
    bool _failReadRequest1FirstResponse = true;
    bool _failWriteMissionCountFirstResponse = true;
    bool _failWriteRequest1FirstResponse = true;
    bool _failWriteFinalAckFirstResponse = true;
    bool _failWriteItem1FirstResponse = true;
    QMap<MAV_MISSION_TYPE, int> _requestListCounts;
};
