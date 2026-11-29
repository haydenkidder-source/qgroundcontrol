#include "MockLinkMissionItemHandler.h"

#include <QtPositioning/QGeoCoordinate>

#include "MAVLinkProtocol.h"
#include "MockLink.h"
#include "PlanManager.h"
#include "QGCLoggingCategory.h"

QGC_LOGGING_CATEGORY(MockLinkMissionItemHandlerLog, "Comms.MockLink.MockLinkMissionItemHandler")

MockLinkMissionItemHandler::MockLinkMissionItemHandler(MockLink *mockLink)
    : QObject(mockLink)
    , _mockLink(mockLink)
{
    // qCDebug(MockLinkMissionItemHandlerLog) << Q_FUNC_INFO << this;

    if (!_mockLink) {
        qCCritical(MockLinkMissionItemHandlerLog) << "MockLink is null";
        return;
    }

    (void) connect(&_missionItemResponseTimer, &QTimer::timeout, this, &MockLinkMissionItemHandler::_missionItemResponseTimeout);
    _delayedWriteRequestTimer.setSingleShot(true);
    _delayedWriteRequestTimer.setTimerType(Qt::PreciseTimer);
    connect(&_delayedWriteRequestTimer, &QTimer::timeout, this, [this] { _requestNextMissionItem(1); });
}

MockLinkMissionItemHandler::~MockLinkMissionItemHandler()
{
    // qCDebug(MockLinkMissionItemHandlerLog) << Q_FUNC_INFO << this;
}

void MockLinkMissionItemHandler::_startMissionItemResponseTimer()
{
    _missionItemResponseTimer.start(500);
}

void MockLinkMissionItemHandler::loadSimpleMultirotorMission()
{
    _missionItems.clear();

    const QGeoCoordinate home = _mockLink->homeCoordinate();
    const double homeLatitude = home.latitude();
    const double homeLongitude = home.longitude();
    constexpr float relativeAltitude = 50.0f;

    const auto makeItem = [](uint16_t seq, uint16_t command, bool current, double latitude, double longitude, float altitude) {
        mavlink_mission_item_int_t item{};
        item.seq = seq;
        item.frame = MAV_FRAME_GLOBAL_RELATIVE_ALT;
        item.command = command;
        item.current = current ? 1 : 0;
        item.autocontinue = 1;
        item.x = static_cast<int32_t>(latitude * 1e7);
        item.y = static_cast<int32_t>(longitude * 1e7);
        item.z = altitude;
        item.mission_type = MAV_MISSION_TYPE_MISSION;
        return item;
    };

    // Seq 0: Takeoff
    _missionItems[0] = makeItem(0, MAV_CMD_NAV_TAKEOFF, true, homeLatitude, homeLongitude, relativeAltitude);
    // Seq 1: Waypoint
    _missionItems[1] = makeItem(1, MAV_CMD_NAV_WAYPOINT, false, homeLatitude + 0.001, homeLongitude + 0.001, relativeAltitude);
    // Seq 2: Return to launch
    _missionItems[2] = makeItem(2, MAV_CMD_NAV_RETURN_TO_LAUNCH, false, 0.0, 0.0, 0.0);

    qCDebug(MockLinkMissionItemHandlerLog) << "loadSimpleMultirotorMission seeded" << _missionItems.count() << "items";
}

bool MockLinkMissionItemHandler::handleMavlinkMessage(const mavlink_message_t &msg)
{
    switch (msg.msgid) {
    case MAVLINK_MSG_ID_MISSION_REQUEST_LIST:
    case MAVLINK_MSG_ID_MISSION_REQUEST_INT:
    case MAVLINK_MSG_ID_MISSION_ITEM_INT:
    case MAVLINK_MSG_ID_MISSION_COUNT:
    case MAVLINK_MSG_ID_MISSION_ACK:
    case MAVLINK_MSG_ID_MISSION_SET_CURRENT:
    case MAVLINK_MSG_ID_MISSION_CLEAR_ALL:
        break;
    default:
        return false;
    }

    const auto* entry = mavlink_get_msg_entry(msg.msgid);
    if (mavlink_msg_get_target_sysid(&msg, entry) != _mockLink->vehicleId()) {
        qCWarning(MockLinkMissionItemHandlerLog) << "Ignoring mission message for another system";
        return true;
    }
    const auto targetComponent = mavlink_msg_get_target_compid(&msg, entry);
    if (targetComponent != MAV_COMP_ID_ALL && targetComponent != MAV_COMP_ID_AUTOPILOT1) {
        return true;
    }

    switch (msg.msgid) {
        case MAVLINK_MSG_ID_MISSION_REQUEST_LIST:
            _handleMissionRequestList(msg);
            break;
        case MAVLINK_MSG_ID_MISSION_REQUEST_INT:
            _handleMissionRequest(msg);
            break;
        case MAVLINK_MSG_ID_MISSION_ITEM_INT:
            _handleMissionItem(msg);
            break;
        case MAVLINK_MSG_ID_MISSION_COUNT:
            _handleMissionCount(msg);
            break;
        case MAVLINK_MSG_ID_MISSION_ACK:
            // Acks are received back for each MISSION_ITEM message
            break;
        case MAVLINK_MSG_ID_MISSION_SET_CURRENT:
            // Sets the currently active mission item
            break;
        case MAVLINK_MSG_ID_MISSION_CLEAR_ALL:
            _handleMissionClearAll(msg);
            break;
        default:
            return false;
    }

    return true;
}

void MockLinkMissionItemHandler::_handleMissionClearAll(const mavlink_message_t &msg)
{
    mavlink_mission_clear_all_t clearAll{};
    mavlink_msg_mission_clear_all_decode(&msg, &clearAll);

    _requestType = static_cast<MAV_MISSION_TYPE>(clearAll.mission_type);
    qCDebug(MockLinkMissionItemHandlerLog) << "_handleMissionClearAll" << _requestType;

    switch (_requestType) {
    case MAV_MISSION_TYPE_MISSION:
        _missionItems.clear();
        break;
    case MAV_MISSION_TYPE_FENCE:
        _fenceItems.clear();
        break;
    case MAV_MISSION_TYPE_RALLY:
        _rallyItems.clear();
        break;
    case MAV_MISSION_TYPE_ALL:
        _missionItems.clear();
        _fenceItems.clear();
        _rallyItems.clear();
        break;
    default:
        qCWarning(MockLinkMissionItemHandlerLog) << "Unsupported mission type" << _requestType;
        _sendAck(MAV_MISSION_UNSUPPORTED);
        return;
    }

    _sendAck(MAV_MISSION_ACCEPTED);
}

void MockLinkMissionItemHandler::_handleMissionRequestList(const mavlink_message_t &msg)
{
    qCDebug(MockLinkMissionItemHandlerLog) << "_handleMissionRequestList read sequence";

    _failReadRequest1FirstResponse = true;

    mavlink_mission_request_list_t request{};
    mavlink_msg_mission_request_list_decode(&msg, &request);

    if (_failureMode == FailReadRequestListNoResponse) {
        qCDebug(MockLinkMissionItemHandlerLog) << "_handleMissionRequestList not responding due to failure mode FailReadRequestListNoResponse";
        return;
    }

    if ((_failureMode == FailReadRequestListFirstResponse) && _failReadRequestListFirstResponse) {
        _failReadRequestListFirstResponse = false;
        qCDebug(MockLinkMissionItemHandlerLog) << "_handleMissionRequestList not responding due to failure mode FailReadRequestListFirstResponse";
        return;
    }

    _failReadRequestListFirstResponse = true;

    _requestListCounts[static_cast<MAV_MISSION_TYPE>(request.mission_type)]++;

    _requestType = static_cast<MAV_MISSION_TYPE>(request.mission_type);

    int itemCount = 0;
    switch (_requestType) {
    case MAV_MISSION_TYPE_MISSION:
        itemCount = _missionItems.count();
        if (itemCount == 0 && _sendHomePositionOnEmptyList) {
            itemCount = 1;
        }
        break;
    case MAV_MISSION_TYPE_FENCE:
        itemCount = _fenceItems.count();
        break;
    case MAV_MISSION_TYPE_RALLY:
        itemCount = _rallyItems.count();
        break;
    default:
        qCWarning(MockLinkMissionItemHandlerLog) << "Unsupported mission type" << _requestType;
        _sendAck(MAV_MISSION_UNSUPPORTED);
        return;
    }

    mavlink_message_t responseMsg{};
    (void) mavlink_msg_mission_count_pack_chan(
        _mockLink->vehicleId(),
        MAV_COMP_ID_AUTOPILOT1,
        _mockLink->outgoingMavlinkChannel(),
        &responseMsg,               // Outgoing message
        msg.sysid,                  // Target is original sender
        msg.compid,                 // Target is original sender
        itemCount,                  // Number of mission items
        _requestType,
        0
    );

    _mockLink->respondWithMavlinkMessage(responseMsg);
}

void MockLinkMissionItemHandler::_handleMissionRequest(const mavlink_message_t &msg)
{
    qCDebug(MockLinkMissionItemHandlerLog) << "_handleMissionRequest read sequence";

    mavlink_mission_request_int_t request{};
    mavlink_msg_mission_request_int_decode(&msg, &request);

    if ((_failureMode == FailReadRequest0NoResponse) && (request.seq == 0)) {
        qCDebug(MockLinkMissionItemHandlerLog) << "_handleMissionRequest not responding due to failure mode FailReadRequest0NoResponse";
        return;
    }

    if ((_failureMode == FailReadRequest1NoResponse) && (request.seq == 1)) {
        qCDebug(MockLinkMissionItemHandlerLog) << "_handleMissionRequest not responding due to failure mode FailReadRequest1NoResponse";
        return;
    }

    if ((_failureMode == FailReadRequest1FirstResponse) && (request.seq == 1) && _failReadRequest1FirstResponse) {
        _failReadRequest1FirstResponse = false;
        qCDebug(MockLinkMissionItemHandlerLog) << "_handleMissionRequest not responding due to failure mode FailReadRequest1FirstResponse";
        return;
    }

    const bool delayResponse = _failureMode == FailReadRequest1Delayed && request.seq == 1;
    if (delayResponse && !_failReadRequest1FirstResponse) {
        return;
    }

    _requestType = static_cast<MAV_MISSION_TYPE>(request.mission_type);

    // FIXME: Track whether all items are requested, or requested in sequence

    if (((_failureMode == FailReadRequest0IncorrectSequence) && (request.seq == 0)) ||
            ((_failureMode == FailReadRequest1IncorrectSequence) && (request.seq == 1))) {
        // Send back the incorrect sequence number
        qCDebug(MockLinkMissionItemHandlerLog) << "_handleMissionRequest sending bad sequence number";
        request.seq++;
    }

    if (((_failureMode == FailReadRequest0ErrorAck) && (request.seq == 0)) ||
            ((_failureMode == FailReadRequest1ErrorAck) && (request.seq == 1))) {
        _sendAck(_failureAckResult);
        return;
    }

    mavlink_mission_item_int_t missionItemInt{};

    switch (request.mission_type) {
    case MAV_MISSION_TYPE_MISSION:
        if (_missionItems.isEmpty() && _sendHomePositionOnEmptyList) {
            (void) memset(&missionItemInt, 0, sizeof(missionItemInt));
            missionItemInt.frame = MAV_FRAME_GLOBAL_RELATIVE_ALT;
            missionItemInt.command = MAV_CMD_NAV_WAYPOINT;
            missionItemInt.autocontinue = true;
        } else {
            missionItemInt = _missionItems[request.seq];
        }
        break;
    case MAV_MISSION_TYPE_FENCE:
        missionItemInt = _fenceItems[request.seq];
        break;
    case MAV_MISSION_TYPE_RALLY:
        missionItemInt = _rallyItems[request.seq];
        break;
    default:
        qCWarning(MockLinkMissionItemHandlerLog) << "Unsupported mission type" << request.mission_type;
        _sendAck(MAV_MISSION_UNSUPPORTED);
        return;
    }

    mavlink_message_t responseMsg{};
    (void) mavlink_msg_mission_item_int_pack_chan(
        _mockLink->vehicleId(),
        MAV_COMP_ID_AUTOPILOT1,
        _mockLink->outgoingMavlinkChannel(),
        &responseMsg,                // Outgoing message
        msg.sysid,                   // Target is original sender
        msg.compid,                  // Target is original sender
        request.seq,                 // Index of mission item being sent
        missionItemInt.frame,
        missionItemInt.command,
        missionItemInt.current,
        missionItemInt.autocontinue,
        missionItemInt.param1, missionItemInt.param2, missionItemInt.param3, missionItemInt.param4,
        missionItemInt.x, missionItemInt.y, missionItemInt.z,
        _requestType
    );

    if (delayResponse) {
        _failReadRequest1FirstResponse = false;
        // The original fixed timer had six 10 ms waits, including the initial request.
        constexpr int delayMs = 12 * PlanManager::kTestMissionItemTimeoutMs;
        QTimer::singleShot(delayMs, Qt::PreciseTimer, this, [this, responseMsg] {
            if (_failureMode == FailReadRequest1Delayed) {
                _mockLink->respondWithMavlinkMessage(responseMsg);
            }
        });
    } else {
        _mockLink->respondWithMavlinkMessage(responseMsg);
    }
}

void MockLinkMissionItemHandler::_handleMissionCount(const mavlink_message_t &msg)
{
    _delayedWriteRequestTimer.stop();
    mavlink_mission_count_t missionCount{};
    mavlink_msg_mission_count_decode(&msg, &missionCount);

    _requestType = (MAV_MISSION_TYPE)missionCount.mission_type;
    // count is a uint16_t on the wire, so it can never be negative here.
    _writeSequenceCount = missionCount.count;

    qCDebug(MockLinkMissionItemHandlerLog) << "_handleMissionCount write sequence _writeSequenceCount:" << _writeSequenceCount;

    switch (missionCount.mission_type) {
    case MAV_MISSION_TYPE_MISSION:
        _missionItems.clear();
        break;
    case MAV_MISSION_TYPE_FENCE:
        _fenceItems.clear();
        break;
    case MAV_MISSION_TYPE_RALLY:
        _rallyItems.clear();
        break;
    default:
        _sendAck(MAV_MISSION_UNSUPPORTED);
        return;
    }

    if (_failureMode == FailWriteFinalAckDuplicateAccepted || _failureMode == FailWriteFinalAckErrorOnResend) {
        _failWriteFinalAckFirstResponse = true;
    }

    if (_failureMode == FailWriteRestartEarlyAck && !_failWriteRequest1FirstResponse) {
        _sendAck(MAV_MISSION_ACCEPTED);
        return;
    }

    if (_failureMode == FailWriteItem1DroppedThenRestartErrorAck && !_failWriteItem1FirstResponse) {
        _sendAck(_failureAckResult);
        return;
    }

    if (_writeSequenceCount == 0) {
        if (_failureMode != FailWriteFinalAckNoResponse) {
            _sendAck(_failureMode == FailWriteFinalAckErrorAck ? MAV_MISSION_ERROR : MAV_MISSION_ACCEPTED);
        }
        return;
    }

    if (_failureMode == FailWriteMissionCountNoResponse) {
        qCDebug(MockLinkMissionItemHandlerLog) << "_handleMissionCount not responding due to failure mode FailWriteMissionCountNoResponse";
        return;
    }

    if (_failureMode == FailWriteMissionCountFirstResponse && _failWriteMissionCountFirstResponse) {
        _failWriteMissionCountFirstResponse = false;
        qCDebug(MockLinkMissionItemHandlerLog) << "_handleMissionCount not responding due to failure mode FailWriteMissionCountNoResponse";
        return;
    }

    _failWriteMissionCountFirstResponse = true;
    _writeSequenceIndex = 0;
    _requestNextMissionItem(_writeSequenceIndex);
}

void MockLinkMissionItemHandler::_requestNextMissionItem(int sequenceNumber)
{
    qCDebug(MockLinkMissionItemHandlerLog) << "write sequence sequenceNumber:" << sequenceNumber << "_failureMode:" << _failureMode;

    if ((_failureMode == FailWriteRequest1NoResponse) && (sequenceNumber == 1)) {
        qCDebug(MockLinkMissionItemHandlerLog) << "_requestNextMissionItem not responding due to failure mode FailWriteRequest1NoResponse";
        return;
    }

    if (_failureMode == FailWriteRequest1Delayed && sequenceNumber == 1 && _failWriteRequest1FirstResponse) {
        _failWriteRequest1FirstResponse = false;
        _delayedWriteRequestTimer.start(13 * PlanManager::kTestAckTimeoutMs / 10);
        return;
    }

    if (_failureMode == FailWriteItem1DroppedThenRestartErrorAck && sequenceNumber == 2) {
        return;
    }

    if ((_failureMode == FailWriteRequest1FirstResponse || _failureMode == FailWriteRequest1ThenFinalAckNoResponse ||
         _failureMode == FailWriteRestartEarlyAck) &&
        (sequenceNumber == 1) && _failWriteRequest1FirstResponse) {
        _failWriteRequest1FirstResponse = false;
        qCDebug(MockLinkMissionItemHandlerLog)
            << "_requestNextMissionItem not responding due to failure mode FailWriteRequest1FirstResponse";
        return;
    }

    if (sequenceNumber >= _writeSequenceCount) {
        qCWarning(MockLinkMissionItemHandlerLog) << "_requestNextMissionItem requested seqeuence number > write count sequenceNumber::_writeSequenceCount" << sequenceNumber << _writeSequenceCount;
        return;
    }

    if (((_failureMode == FailWriteRequest0IncorrectSequence) && (sequenceNumber == 0)) ||
            ((_failureMode == FailWriteRequest1IncorrectSequence) && (sequenceNumber == 1))) {
        sequenceNumber++;
    }

    if (((_failureMode == FailWriteRequest0ErrorAck) && (sequenceNumber == 0)) ||
            ((_failureMode == FailWriteRequest1ErrorAck) && (sequenceNumber == 1))) {
        qCDebug(MockLinkMissionItemHandlerLog) << "_requestNextMissionItem sending ack error due to failure mode";
        _sendAck(_failureAckResult);
        return;
    }

    mavlink_message_t message{};
    (void) mavlink_msg_mission_request_int_pack_chan(
        _mockLink->vehicleId(),
        MAV_COMP_ID_AUTOPILOT1,
        _mockLink->outgoingMavlinkChannel(),
        &message,
        MAVLinkProtocol::instance()->getSystemId(),
        MAVLinkProtocol::getComponentId(),
        sequenceNumber,
        _requestType
    );
    _mockLink->respondWithMavlinkMessage(message);

    // If response with Mission Item doesn't come before timer fires it's an error
    _startMissionItemResponseTimer();
}

void MockLinkMissionItemHandler::_sendAck(MAV_MISSION_RESULT ackType) const
{
    qCDebug(MockLinkMissionItemHandlerLog) << "_sendAck write sequence complete ackType:" << ackType;

    mavlink_message_t message{};
    (void) mavlink_msg_mission_ack_pack_chan(
        _mockLink->vehicleId(),
        MAV_COMP_ID_AUTOPILOT1,
        _mockLink->outgoingMavlinkChannel(),
        &message,
        MAVLinkProtocol::instance()->getSystemId(),
        MAVLinkProtocol::getComponentId(),
        ackType,
        _requestType,
        0
    );

    _mockLink->respondWithMavlinkMessage(message);
}

void MockLinkMissionItemHandler::_handleMissionItem(const mavlink_message_t &msg)
{
    qCDebug(MockLinkMissionItemHandlerLog) << "_handleMissionItem write sequence";

    _missionItemResponseTimer.stop();

    mavlink_mission_item_int_t missionItemInt{};
    mavlink_msg_mission_item_int_decode(&msg, &missionItemInt);

    const MAV_MISSION_TYPE missionType = static_cast<MAV_MISSION_TYPE>(missionItemInt.mission_type);
    const uint16_t seq = missionItemInt.seq;

    if (missionType != MAV_MISSION_TYPE_MISSION && missionType != MAV_MISSION_TYPE_FENCE &&
        missionType != MAV_MISSION_TYPE_RALLY) {
        _requestType = missionType;
        _sendAck(MAV_MISSION_UNSUPPORTED);
        return;
    }
    if (missionType != _requestType) {
        return;
    }
    if (_writeSequenceIndex >= _writeSequenceCount) {
        // Duplicate acceptance is independent of accepting a fresh MISSION_COUNT restart.
        if (_failureMode == FailWriteFinalAckNoResponse || _failureMode == FailWriteRequest1ThenFinalAckNoResponse) {
            return;
        }
        const bool acceptDuplicate = _failureMode == FailWriteFinalAckDuplicateAccepted && _writeSequenceCount > 0 &&
                                     seq == _writeSequenceCount - 1;
        _sendAck(acceptDuplicate ? MAV_MISSION_ACCEPTED : MAV_MISSION_ERROR);
        return;
    }
    if (seq != _writeSequenceIndex) {
        const bool lateDuplicate = _failureMode == FailWriteItem1DuplicateNak && seq == 1 && _writeSequenceIndex == 2;
        _sendAck(lateDuplicate ? MAV_MISSION_INVALID_SEQUENCE : MAV_MISSION_ERROR);
        return;
    }

    if ((_failureMode == FailWriteItem1Dropped || _failureMode == FailWriteItem1DroppedThenRestartErrorAck) &&
        seq == 1 && _failWriteItem1FirstResponse) {
        _failWriteItem1FirstResponse = false;
        _requestNextMissionItem(seq);
        return;
    }

    switch (missionType) {
    case MAV_MISSION_TYPE_MISSION:
        _missionItems[seq] = missionItemInt;
        break;
    case MAV_MISSION_TYPE_FENCE:
        _fenceItems[seq] = missionItemInt;
        break;
    case MAV_MISSION_TYPE_RALLY:
        _rallyItems[seq] = missionItemInt;
        break;
    case MAV_MISSION_TYPE_ENUM_END:
    case MAV_MISSION_TYPE_ALL:
        qCWarning(MockLinkMissionItemHandlerLog) << "Internal error";
        break;
    }

    _writeSequenceIndex++;
    if (_writeSequenceIndex < _writeSequenceCount) {
        if ((_failureMode == FailWriteFinalAckMissingRequests) && (_writeSequenceIndex == 3)) {
            // Send MAV_MISSION_ACCEPTED ack too early
            _sendAck(MAV_MISSION_ACCEPTED);
        } else {
            _requestNextMissionItem(_writeSequenceIndex);
            if (_failureMode == FailWriteItem1DuplicateNak && _writeSequenceIndex == 1 && _writeSequenceCount > 2) {
                _requestNextMissionItem(_writeSequenceIndex);
            }
        }

        return;
    }

    if ((_failureMode == FailWriteFinalAckFirstResponse || _failureMode == FailWriteFinalAckDuplicateAccepted ||
         _failureMode == FailWriteFinalAckErrorOnResend) &&
        _failWriteFinalAckFirstResponse) {
        _failWriteFinalAckFirstResponse = false;
        return;
    }

    if (_failureMode != FailWriteFinalAckNoResponse && _failureMode != FailWriteRequest1ThenFinalAckNoResponse) {
        _sendAck(_failureMode == FailWriteFinalAckErrorAck ? MAV_MISSION_ERROR : MAV_MISSION_ACCEPTED);
    }
}

void MockLinkMissionItemHandler::_missionItemResponseTimeout()
{
    qCWarning(MockLinkMissionItemHandlerLog) << "Timeout waiting for next MISSION_ITEM_INT";
}

void MockLinkMissionItemHandler::sendUnexpectedMissionAck(MAV_MISSION_RESULT ackType)
{
    _sendAck(ackType);
}

void MockLinkMissionItemHandler::sendUnexpectedMissionItem()
{
    qCWarning(MockLinkMissionItemHandlerLog) << "Sending an unexpected mission item is not implemented";
}

void MockLinkMissionItemHandler::sendUnexpectedMissionRequest()
{
    qCWarning(MockLinkMissionItemHandlerLog) << "Sending an unexpected mission request is not implemented";
}

void MockLinkMissionItemHandler::setFailureMode(FailureMode_t failureMode, MAV_MISSION_RESULT failureAckResult)
{
    _delayedWriteRequestTimer.stop();
    _failureMode = failureMode;
    _failureAckResult = failureAckResult;
    _failWriteRequest1FirstResponse = true;
    _failWriteFinalAckFirstResponse = true;
    _failWriteItem1FirstResponse = true;
}

void MockLinkMissionItemHandler::shutdown()
{
    _missionItemResponseTimer.stop();
    _delayedWriteRequestTimer.stop();
}
