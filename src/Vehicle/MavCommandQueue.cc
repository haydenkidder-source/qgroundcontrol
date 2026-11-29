#include "MavCommandQueue.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QtCore/QPointer>
#include <QtCore/QTimer>

#include "AppMessages.h"
#include "FirmwarePlugin.h"
#include "MAVLinkLib.h"
#include "MAVLinkMessageInfo.h"
#include "MAVLinkProtocol.h"
#include "MissionCommandTree.h"
#include "QGCLoggingCategory.h"
#include "QGCMAVLink.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"

#ifdef QT_DEBUG
#include "MockLink.h"
#endif

QGC_LOGGING_CATEGORY(MavCommandQueueLog, "Vehicle.MavCommandQueue")

std::optional<int> MavCommandQueue::_testAckTimeoutOverride;

MavCommandQueue::MavCommandQueue(Vehicle* vehicle)
    : QObject(vehicle)
    , _vehicle(vehicle)
{
    _responseCheckTimer.setSingleShot(false);
    _responseCheckTimer.setInterval(_responseCheckIntervalMSecs());
    _responseCheckTimer.start();
    connect(&_responseCheckTimer, &QTimer::timeout, this, &MavCommandQueue::_responseTimeoutCheck);
}

MavCommandQueue::~MavCommandQueue()
{
    _responseCheckTimer.stop();
    _responseCheckTimer.disconnect();
}

void MavCommandQueue::stop()
{
    if (_stopped) {
        return;
    }
    qCDebug(MavCommandQueueLog) << "stop - clearing pending commands and halting response timer";
    _stopped = true;
    _responseCheckTimer.stop();
    _responseCheckTimer.disconnect();
    _intervalComponents.clear();
    _cancelIntervals(MavCmdResultFailureVehicleDestroyed);
}

void MavCommandQueue::sendCommand(int compId, MAV_CMD command, bool showError, float param1, float param2, float param3, float param4, float param5, float param6, float param7)
{
    sendWorker(false,                   // commandInt
               showError,
               nullptr,                 // no handlers
               compId,
               command,
               MAV_FRAME_GLOBAL,
               param1, param2, param3, param4, param5, param6, param7);
}

void MavCommandQueue::sendCommandDelayed(int compId, MAV_CMD command, bool showError, int milliseconds, float param1, float param2, float param3, float param4, float param5, float param6, float param7)
{
    QTimer::singleShot(milliseconds, this, [=, this] {
        sendCommand(compId, command, showError, param1, param2, param3, param4, param5, param6, param7);
    });
}

void MavCommandQueue::sendCommandInt(int compId, MAV_CMD command, MAV_FRAME frame, bool showError, float param1, float param2, float param3, float param4, double param5, double param6, float param7)
{
    sendWorker(true,                    // commandInt
               showError,
               nullptr,                 // no handlers
               compId,
               command,
               frame,
               param1, param2, param3, param4, param5, param6, param7);
}

void MavCommandQueue::sendCommandWithHandler(const MavCmdAckHandlerInfo_t* ackHandlerInfo, int compId, MAV_CMD command, float param1, float param2, float param3, float param4, float param5, float param6, float param7)
{
    sendWorker(false,                   // commandInt
               false,                   // showError
               ackHandlerInfo,
               compId,
               command,
               MAV_FRAME_GLOBAL,
               param1, param2, param3, param4, param5, param6, param7);
}

void MavCommandQueue::sendCommandIntWithHandler(const MavCmdAckHandlerInfo_t* ackHandlerInfo, int compId, MAV_CMD command, MAV_FRAME frame, float param1, float param2, float param3, float param4, double param5, double param6, float param7)
{
    sendWorker(true,                    // commandInt
               false,                   // showError
               ackHandlerInfo,
               compId,
               command,
               frame,
               param1, param2, param3, param4, param5, param6, param7);
}

void MavCommandQueue::setMessageInterval(int compId, int messageId, float intervalUs, bool showError,
                                         MessageIntervalResultHandler resultHandler, MessageIntervalPriority priority)
{
    sendWorker(false, showError, nullptr, compId, MAV_CMD_SET_MESSAGE_INTERVAL, MAV_FRAME_GLOBAL,
               static_cast<float>(messageId), intervalUs, 0, 0, 0, 0, 0, std::move(resultHandler), priority);
}

namespace {

struct LambdaFallbackHandlerData {
    Vehicle*              vehicle;
    bool                  showError;
    std::function<void()> unsupportedLambda;
};

void lambdaFallbackResultHandler(void* resultHandlerData, int /*compId*/, const mavlink_command_ack_t& ack, VehicleTypes::MavCmdResultFailureCode_t /*failureCode*/)
{
    auto* data          = static_cast<LambdaFallbackHandlerData*>(resultHandlerData);
    auto* instanceData  = data->vehicle->firmwarePluginInstanceData();

    switch (ack.result) {
    case MAV_RESULT_ACCEPTED:
        if (instanceData) {
            instanceData->setCommandSupported(MAV_CMD(ack.command),
                                              FirmwarePluginInstanceData::CommandSupportedResult::SUPPORTED);
        }
        break;
    case MAV_RESULT_UNSUPPORTED:
        if (instanceData) {
            instanceData->setCommandSupported(MAV_CMD(ack.command),
                                              FirmwarePluginInstanceData::CommandSupportedResult::UNSUPPORTED);
        }
        data->unsupportedLambda();
        break;
    default:
        if (data->showError) {
            MavCommandQueue::showCommandAckError(ack);
        }
        break;
    }

    delete data;
}

int32_t commandIntXY(double param, MAV_FRAME frame)
{
    if (!std::isfinite(param)) {
        return INT32_MAX;  // MAVLink's unset integer parameter
    }

    double scale = 1e7;
    switch (frame) {
        case MAV_FRAME_MISSION:
            scale = 1.0;
            break;
        case MAV_FRAME_LOCAL_NED:
        case MAV_FRAME_LOCAL_ENU:
        case MAV_FRAME_LOCAL_OFFSET_NED:
        case MAV_FRAME_BODY_NED:
        case MAV_FRAME_BODY_OFFSET_NED:
        case MAV_FRAME_BODY_FRD:
        case MAV_FRAME_LOCAL_FRD:
        case MAV_FRAME_LOCAL_FLU:
            scale = 1e4;
            break;
        default:
            break;
    }

    const double rounded = std::round(param * scale);
    const double clamped = std::clamp(rounded, static_cast<double>(INT32_MIN), static_cast<double>(INT32_MAX));
    return static_cast<int32_t>(clamped);
}

} // namespace

void MavCommandQueue::sendCommandWithLambdaFallbackWorker(std::function<void()> lambda, bool commandInt, int compId, MAV_CMD command, MAV_FRAME frame, bool showError, float param1, float param2, float param3, float param4, double param5, double param6, float param7)
{
    auto* instanceData = _vehicle->firmwarePluginInstanceData();
    const auto supported = instanceData ? instanceData->getCommandSupported(command)
                                        : FirmwarePluginInstanceData::CommandSupportedResult::UNKNOWN;

    switch (supported) {
        case FirmwarePluginInstanceData::CommandSupportedResult::UNSUPPORTED:
            lambda();
            break;
        case FirmwarePluginInstanceData::CommandSupportedResult::SUPPORTED:
            if (commandInt) {
                sendCommandInt(compId, command, frame, showError, param1, param2, param3, param4, param5, param6,
                               param7);
            } else {
                sendCommand(compId, command, showError, param1, param2, param3, param4, param5, param6, param7);
            }
            break;
        case FirmwarePluginInstanceData::CommandSupportedResult::UNKNOWN: {
            auto* data = new LambdaFallbackHandlerData{_vehicle, showError, std::move(lambda)};
            const MavCmdAckHandlerInfo_t handlerInfo{
                /* .resultHandler         = */ &lambdaFallbackResultHandler,
                /* .resultHandlerData     = */ data,
                /* .progressHandler       = */ nullptr,
                /* .progressHandlerData   = */ nullptr,
            };
            if (commandInt) {
                sendCommandIntWithHandler(&handlerInfo, compId, command, frame, param1, param2, param3, param4, param5,
                                          param6, param7);
            } else {
                sendCommandWithHandler(&handlerInfo, compId, command, param1, param2, param3, param4, param5, param6,
                                       param7);
            }
            break;
        }
    }
}

void MavCommandQueue::sendCommandWithLambdaFallback(std::function<void()> lambda, int compId, MAV_CMD command, bool showError, float param1, float param2, float param3, float param4, float param5, float param6, float param7)
{
    sendCommandWithLambdaFallbackWorker(std::move(lambda), false /* commandInt */, compId, command, MAV_FRAME_GLOBAL, showError, param1, param2, param3, param4, param5, param6, param7);
}

void MavCommandQueue::sendCommandIntWithLambdaFallback(std::function<void()> lambda, int compId, MAV_CMD command, MAV_FRAME frame, bool showError, float param1, float param2, float param3, float param4, double param5, double param6, float param7)
{
    sendCommandWithLambdaFallbackWorker(std::move(lambda), true /* commandInt */, compId, command, frame, showError, param1, param2, param3, param4, param5, param6, param7);
}

bool MavCommandQueue::isPending(int targetCompId, MAV_CMD command) const
{
    return findEntryIndex(targetCompId, command) != -1;
}

int MavCommandQueue::findEntryIndex(int targetCompId, MAV_CMD command) const
{
    for (int i = 0; i < _list.count(); i++) {
        const MavCommandListEntry_t& entry = _list[i];
        if (entry.targetCompId == targetCompId && entry.command == command) {
            return i;
        }
    }
    return -1;
}

int MavCommandQueue::_responseCheckIntervalMSecs()
{
    // Use shorter check interval during unit tests for faster test execution
    return QGC::runningUnitTests() ? 50 : 500;
}

int MavCommandQueue::_ackTimeoutMSecs()
{
    return _testAckTimeoutOverride.value_or(_ackTimeoutMSecsDefault);
}

void MavCommandQueue::setTestAckTimeoutOverride(std::optional<int> msecs)
{
    if (!QGC::runningUnitTests()) {
        qCWarning(MavCommandQueueLog) << "setTestAckTimeoutOverride called outside unit tests, ignoring";
        return;
    }
    if (msecs.has_value() && *msecs <= 0) {
        qCWarning(MavCommandQueueLog) << "setTestAckTimeoutOverride rejecting non-positive timeout:" << *msecs;
        return;
    }
    _testAckTimeoutOverride = msecs;
}

std::optional<int> MavCommandQueue::testAckTimeoutOverride()
{
    return _testAckTimeoutOverride;
}

bool MavCommandQueue::_shouldRetry(MAV_CMD command)
{
    switch (command) {
#ifdef QT_DEBUG
    // These MockLink commands should be retried so we can create unit tests to test retry code
    case MockLink::MAV_CMD_MOCKLINK_ALWAYS_RESULT_ACCEPTED:
    case MockLink::MAV_CMD_MOCKLINK_ALWAYS_RESULT_FAILED:
    case MockLink::MAV_CMD_MOCKLINK_SECOND_ATTEMPT_RESULT_ACCEPTED:
    case MockLink::MAV_CMD_MOCKLINK_SECOND_ATTEMPT_RESULT_FAILED:
    case MockLink::MAV_CMD_MOCKLINK_NO_RESPONSE:
        return true;
#endif

        // In general we should not retry any commands. This is for safety reasons. For example you don't want an ARM command
        // to timeout with no response over a noisy link twice and then suddenly have the third try work 6 seconds later. At that
        // point the user could have walked up to the vehicle to see what is going wrong.
        //
        // We do retry commands which are part of the initial vehicle connect sequence. This makes this process work better over noisy
        // links where commands could be lost. Also these commands tend to just be requesting status so if they end up being delayed
        // there are no safety concerns that could occur.
    case MAV_CMD_REQUEST_AUTOPILOT_CAPABILITIES:
    case MAV_CMD_REQUEST_MESSAGE:
    case MAV_CMD_PREFLIGHT_STORAGE:
    case MAV_CMD_RUN_PREARM_CHECKS:
        return true;

    default:
        return false;
    }
}

bool MavCommandQueue::_canBeDuplicated(MAV_CMD command)
{
    // For some commands we don't care about response as much as we care about sending them regularly.
    // This test avoids commands not being sent due to an ACK not being received yet.
    // MOTOR_TEST in ardusub is a case where we need a constant stream of commands so it doesn't time out.
    switch (command) {
    case MAV_CMD_DO_MOTOR_TEST:
        return true;
    default:
        return false;
    }
}

QString MavCommandQueue::_formatCommand(MAV_CMD command, float param1)
{
    QString rawName = MissionCommandTree::instance()->rawName(command);
    QString friendlyName = MissionCommandTree::instance()->friendlyName(command);
    QString commandStr = friendlyName.isEmpty() ? rawName : QStringLiteral("%1 (%2)").arg(friendlyName, rawName);

    if (command == MAV_CMD_REQUEST_MESSAGE || command == MAV_CMD_SET_MESSAGE_INTERVAL) {
        const mavlink_message_info_t* info = MAVLinkMessageInfo::byId(static_cast<int>(param1));
        if (info) {
            commandStr += QStringLiteral(" [%1]").arg(info->name);
        }
    }

    return commandStr;
}

void MavCommandQueue::sendWorker(bool commandInt, bool showError, const MavCmdAckHandlerInfo_t* ackHandlerInfo,
                                 int targetCompId, MAV_CMD command, MAV_FRAME frame, float param1, float param2,
                                 float param3, float param4, double param5, double param6, float param7,
                                 MessageIntervalResultHandler intervalResultHandler, MessageIntervalPriority priority)
{
    const bool isIntervalCommand = command == MAV_CMD_SET_MESSAGE_INTERVAL;
    if (_stopped && !isIntervalCommand) {
        return;
    }

    // We can't send commands to compIdAll using this method. The reason being that we would get responses back possibly from multiple components
    // which this code can't handle.
    // We also can't send the majority of commands again if we are already waiting for a response from that same command. If we did that we would not be able to discern
    // which ack was associated with which command.
    if (!isIntervalCommand &&
        ((targetCompId == MAV_COMP_ID_ALL) || (isPending(targetCompId, command) && !_canBeDuplicated(command)))) {
        bool    compIdAll       = targetCompId == MAV_COMP_ID_ALL;
        QString rawCommandName  = MissionCommandTree::instance()->rawName(command);

        qCDebug(MavCommandQueueLog) << QStringLiteral("sendWorker failing %1").arg(compIdAll ? "MAV_COMP_ID_ALL not supported" : "duplicate command") << rawCommandName << param1 << param2 << param3 << param4 << param5 << param6 << param7;

        MavCmdResultFailureCode_t failureCode = compIdAll ? MavCmdResultCommandResultOnly : MavCmdResultFailureDuplicateCommand;
        if (ackHandlerInfo && ackHandlerInfo->resultHandler) {
            mavlink_command_ack_t ack = {};
            ack.result = MAV_RESULT_FAILED;
            (*ackHandlerInfo->resultHandler)(ackHandlerInfo->resultHandlerData, targetCompId, ack, failureCode);
        } else {
            emit commandResult(_vehicle->id(), targetCompId, command, MAV_RESULT_FAILED, failureCode);
        }
        if (showError) {
            QGC::showAppMessage(tr("Unable to send command: %1.").arg(compIdAll ? tr("Internal error - MAV_COMP_ID_ALL not supported") : tr("Waiting on previous response to same command.")));
        }
        return;
    }

    const auto sharedLink =
        isIntervalCommand ? SharedLinkInterfacePtr{} : _vehicle->vehicleLinkManager()->primaryLink().lock();
    if (!isIntervalCommand && !sharedLink) {
        qCDebug(MavCommandQueueLog) << "sendWorker: primary link gone!";

        const MavCmdResultFailureCode_t failureCode = MavCmdResultFailureNoResponseToCommand;
        if (ackHandlerInfo && ackHandlerInfo->resultHandler) {
            mavlink_command_ack_t ack = {};
            ack.command = command;
            ack.result = MAV_RESULT_FAILED;
            (*ackHandlerInfo->resultHandler)(ackHandlerInfo->resultHandlerData, targetCompId, ack, failureCode);
        } else {
            emit commandResult(_vehicle->id(), targetCompId, command, MAV_RESULT_FAILED, failureCode);
        }

        if (showError) {
            QGC::showAppMessage(tr("Unable to send command: Vehicle is not connected."));
        }
        return;
    }

    MavCommandListEntry_t entry;
    entry.useCommandInt     = commandInt;
    entry.targetCompId      = targetCompId;
    entry.command           = command;
    entry.frame             = frame;
    entry.showError         = showError;
    entry.ackHandlerInfo    = {};
    if (ackHandlerInfo) {
        entry.ackHandlerInfo = *ackHandlerInfo;
    }
    entry.rgParam1          = param1;
    entry.rgParam2          = param2;
    entry.rgParam3          = param3;
    entry.rgParam4          = param4;
    entry.rgParam5          = param5;
    entry.rgParam6          = param6;
    entry.rgParam7          = param7;

    if (isIntervalCommand) {
        entry.maxTries = 1;
        entry.intervalPriority = priority;
        if (!intervalResultHandler) {
            intervalResultHandler = [this, targetCompId, handler = entry.ackHandlerInfo](
                                        const mavlink_command_ack_t& ack, MavCmdResultFailureCode_t failureCode, bool) {
                if (handler.resultHandler) {
                    (*handler.resultHandler)(handler.resultHandlerData, targetCompId, ack, failureCode);
                } else {
                    emit commandResult(_vehicle->id(), targetCompId, ack.command, ack.result, failureCode);
                }
            };
        }
        entry.intervalResultHandler = std::move(intervalResultHandler);
        _queueInterval(std::move(entry));
        return;
    }

    entry.maxTries          = _shouldRetry(command) ? kMaxRetryCount : 1;
    entry.ackTimeoutMSecs   = sharedLink->linkConfiguration()->isHighLatency() ? _ackTimeoutMSecsHighLatency : _ackTimeoutMSecs();
    entry.elapsedTimer.start();

    qCDebug(MavCommandQueueLog) << "Sending" << _formatCommand(command, param1) << "param1-7:" << command << param1 << param2 << param3 << param4 << param5 << param6 << param7;

    _list.append(entry);
    _sendFromList(_list.count() - 1);
}

void MavCommandQueue::_queueInterval(MavCommandListEntry_t entry)
{
    const int compId = entry.targetCompId;
    if (_stopped) {
        _finishInterval(entry, MavCmdResultFailureVehicleDestroyed);
        return;
    }
    if (compId <= MAV_COMP_ID_ALL || compId > UINT8_MAX) {
        qCDebug(MavCommandQueueLog) << "Invalid target component for message interval command:" << compId;
        if (entry.showError) {
            QGC::showAppMessage(tr("Unable to set message interval: Invalid target component %1.").arg(compId));
        }
        _finishInterval(entry, MavCmdResultFailureCancelled);
        return;
    }
    const auto link = _vehicle->vehicleLinkManager()->primaryLink().lock();
    if (_vehicle->vehicleLinkManager()->communicationLost() || !link || !link->isConnected()) {
        _finishInterval(entry, MavCmdResultFailureCancelled);
        return;
    }

    qsizetype insertIndex = _list.size();
    std::optional<MavCommandListEntry_t> superseded;
    for (qsizetype i = 0; i < _list.size(); ++i) {
        const auto& waiting = _list.at(i);
        if (waiting.command != entry.command || waiting.targetCompId != compId || waiting.elapsedTimer.isValid()) {
            continue;
        }
        if (entry.intervalPriority == MessageIntervalPriority::Explicit &&
            waiting.intervalPriority == MessageIntervalPriority::Background) {
            insertIndex = qMin(insertIndex, i);
        }
        if (waiting.rgParam1 == entry.rgParam1) {
            if (entry.intervalPriority == MessageIntervalPriority::Background &&
                waiting.intervalPriority == MessageIntervalPriority::Explicit) {
                _finishInterval(entry, MavCmdResultFailureCancelled);
                return;
            }
            insertIndex = qMin(insertIndex, i);
            superseded = _list.takeAt(i);
            break;
        }
    }

    _list.insert(insertIndex, std::move(entry));
    const QPointer guard(this);
    if (superseded) {
        _finishInterval(*superseded, MavCmdResultFailureCancelled);
    }
    if (guard) {
        _startNextInterval(compId);
    }
}

void MavCommandQueue::_startNextInterval(int compId)
{
    const int index = findEntryIndex(compId, MAV_CMD_SET_MESSAGE_INTERVAL);
    if (_stopped || index < 0 || _list[index].elapsedTimer.isValid()) {
        return;
    }

    const auto& quietPeriod = _intervalComponents[compId].quietPeriod;
    if (quietPeriod.isValid() && quietPeriod.elapsed() < INTERVAL_ACK_QUIET_PERIOD_MS) {
        return;
    }

    const auto sharedLink = _vehicle->vehicleLinkManager()->primaryLink().lock();
    if (!sharedLink) {
        cancelMessageIntervals();
        return;
    }
    _list[index].ackTimeoutMSecs =
        sharedLink->linkConfiguration()->isHighLatency() ? _ackTimeoutMSecsHighLatency : _ackTimeoutMSecs();
    _sendFromList(index);
}

void MavCommandQueue::_startIntervalQuietPeriod(int compId)
{
    _intervalComponents[compId].quietPeriod.start();
    QTimer::singleShot(INTERVAL_ACK_QUIET_PERIOD_MS, Qt::PreciseTimer, this,
                       [this, compId] { _startNextInterval(compId); });
}

bool MavCommandQueue::_ignoreIntervalAck(const mavlink_message_t& message, const mavlink_command_ack_t& ack)
{
    const quint32 targetSystem =
        (message.incompat_flags & MAVLINK_IFLAG_TARGET32) ? message.target_sysid : ack.target_system;
    if (message.sysid != _vehicle->id() ||
        (targetSystem && targetSystem != MAVLinkProtocol::instance()->getSystemId()) ||
        (ack.target_component && ack.target_component != MAVLinkProtocol::getComponentId())) {
        return true;
    }

    auto& state = _intervalComponents[message.compid];
    auto& previous = state.recentAcks[message.seq];
    const uint messagesReceived = _vehicle->messagesReceived();
    // Redundant links can deliver the same frame while a later request is already in flight.
    if (previous.receivedAt.isValid() && previous.receivedAt.elapsed() < INTERVAL_ACK_QUIET_PERIOD_MS &&
        messagesReceived - previous.messagesReceived < MAVLINK_SEQUENCE_SPACE &&
        previous.checksum == message.checksum) {
        return true;
    }
    previous.checksum = message.checksum;
    previous.messagesReceived = messagesReceived;
    previous.receivedAt.start();

    return state.quietPeriod.isValid() && state.quietPeriod.elapsed() < INTERVAL_ACK_QUIET_PERIOD_MS;
}

void MavCommandQueue::_finishInterval(const MavCommandListEntry_t& entry, MavCmdResultFailureCode_t failureCode,
                                      const mavlink_command_ack_t* commandAck)
{
    mavlink_command_ack_t failedAck{};
    failedAck.command = MAV_CMD_SET_MESSAGE_INTERVAL;
    failedAck.result = MAV_RESULT_FAILED;
    const auto& ack = commandAck ? *commandAck : failedAck;
    if (entry.showError) {
        if (failureCode == MavCmdResultFailureNoResponseToCommand) {
            QGC::showAppMessage(
                tr("Vehicle did not respond to command: %1").arg(_formatCommand(entry.command, entry.rgParam1)));
        } else if (failureCode == MavCmdResultCommandResultOnly && ack.result != MAV_RESULT_ACCEPTED) {
            QGC::showAppMessage(tr("Vehicle rejected message interval command: %1 (%2)")
                                    .arg(_formatCommand(entry.command, entry.rgParam1),
                                         QGCMAVLink::mavResultToString(static_cast<MAV_RESULT>(ack.result))));
        }
    }

    entry.intervalResultHandler(ack, failureCode, entry.elapsedTimer.isValid());
}

void MavCommandQueue::cancelMessageIntervals()
{
    _cancelIntervals(MavCmdResultFailureCancelled);
}

void MavCommandQueue::_cancelIntervals(MavCmdResultFailureCode_t failureCode)
{
    QList<MavCommandListEntry_t> cancelled;
    for (qsizetype i = _list.size(); i > 0; --i) {
        const auto& entry = _list[i - 1];
        if (entry.command == MAV_CMD_SET_MESSAGE_INTERVAL) {
            if (!_stopped && entry.elapsedTimer.isValid()) {
                _startIntervalQuietPeriod(entry.targetCompId);
            }
            cancelled.prepend(_list.takeAt(i - 1));
        }
    }
    if (_stopped) {
        _list.clear();
    }
    const QPointer guard(this);
    for (const auto& entry : std::as_const(cancelled)) {
        _finishInterval(entry, failureCode);
        if (!guard) {
            return;
        }
    }
}

void MavCommandQueue::_sendFromList(int index)
{
    MavCommandListEntry_t commandEntry = _list[index];

    QString rawCommandName = MissionCommandTree::instance()->rawName(commandEntry.command);
    QString friendlyName = MissionCommandTree::instance()->friendlyName(commandEntry.command);

    if (++_list[index].tryCount > commandEntry.maxTries) {
        if (commandEntry.command == MAV_CMD_SET_MESSAGE_INTERVAL) {
            _startIntervalQuietPeriod(commandEntry.targetCompId);
            _list.removeAt(index);
            qCDebug(MavCommandQueueLog) << "No response to"
                                        << _formatCommand(commandEntry.command, commandEntry.rgParam1);
            _finishInterval(commandEntry, MavCmdResultFailureNoResponseToCommand);
            return;
        }

        QString logMsg = QStringLiteral("Giving up sending command after max retries: %1").arg(rawCommandName);

        // These commands identify their target message in param1.
        if (commandEntry.command == MAV_CMD_REQUEST_MESSAGE) {
            int requestedMsgId = static_cast<int>(commandEntry.rgParam1);
            const mavlink_message_info_t* info = MAVLinkMessageInfo::byId(requestedMsgId);
            logMsg += QStringLiteral(" message: %1").arg(info ? info->name : QString::number(requestedMsgId));
        }

        qCWarning(MavCommandQueueLog) << logMsg;

        _list.removeAt(index);
        if (commandEntry.ackHandlerInfo.resultHandler) {
            mavlink_command_ack_t ack = {};
            ack.result = MAV_RESULT_FAILED;
            (*commandEntry.ackHandlerInfo.resultHandler)(commandEntry.ackHandlerInfo.resultHandlerData, commandEntry.targetCompId, ack, MavCmdResultFailureNoResponseToCommand);
        } else {
            emit commandResult(_vehicle->id(), commandEntry.targetCompId, commandEntry.command, MAV_RESULT_FAILED, MavCmdResultFailureNoResponseToCommand);
        }
        if (commandEntry.showError) {
            QGC::showAppMessage(tr("Vehicle did not respond to command: %1").arg(friendlyName));
        }
        return;
    }

    if (commandEntry.tryCount > 1 && !_vehicle->px4Firmware() && commandEntry.command == MAV_CMD_START_RX_PAIR) {
        // The implementation of this command comes from the IO layer and is shared across stacks. So for other firmwares
        // we aren't really sure whether they are correct or not.
        return;
    }

    qCDebug(MavCommandQueueLog) << "Sending" << _formatCommand(commandEntry.command, commandEntry.rgParam1)
                                << "tryCount:param1-7" << commandEntry.tryCount << commandEntry.rgParam1 << commandEntry.rgParam2 << commandEntry.rgParam3 << commandEntry.rgParam4 << commandEntry.rgParam5 << commandEntry.rgParam6 << commandEntry.rgParam7;

    SharedLinkInterfacePtr sharedLink = _vehicle->vehicleLinkManager()->primaryLink().lock();
    if (!sharedLink) {
        qCDebug(MavCommandQueueLog) << "_sendFromList: primary link gone!";
        return;
    }

    mavlink_message_t msg{};

    if (commandEntry.useCommandInt) {
        mavlink_command_int_t cmd;
        memset(&cmd, 0, sizeof(cmd));
        cmd.target_component =  commandEntry.targetCompId;
        cmd.command =           commandEntry.command;
        cmd.frame =             commandEntry.frame;
        cmd.param1 =            commandEntry.rgParam1;
        cmd.param2 =            commandEntry.rgParam2;
        cmd.param3 =            commandEntry.rgParam3;
        cmd.param4 =            commandEntry.rgParam4;
        cmd.x = commandIntXY(commandEntry.rgParam5, commandEntry.frame);
        cmd.y = commandIntXY(commandEntry.rgParam6, commandEntry.frame);
        cmd.z =                 commandEntry.rgParam7;
        mavlink_msg_command_int_pack_chan(MAVLinkProtocol::instance()->getSystemId(), MAVLinkProtocol::getComponentId(),
                                          sharedLink->mavlinkChannel(), &msg, _vehicle->id(), cmd.target_component,
                                          cmd.frame, cmd.command, cmd.current, cmd.autocontinue, cmd.param1, cmd.param2,
                                          cmd.param3, cmd.param4, cmd.x, cmd.y, cmd.z);
    } else {
        mavlink_command_long_t cmd;
        memset(&cmd, 0, sizeof(cmd));
        cmd.target_component =  commandEntry.targetCompId;
        cmd.command =           commandEntry.command;
        // MAVLink spec: confirmation increments on each resend.
        cmd.confirmation =      static_cast<uint8_t>(qMin(commandEntry.tryCount - 1, 255));
        cmd.param1 =            commandEntry.rgParam1;
        cmd.param2 =            commandEntry.rgParam2;
        cmd.param3 =            commandEntry.rgParam3;
        cmd.param4 =            commandEntry.rgParam4;
        cmd.param5 =            static_cast<float>(commandEntry.rgParam5);
        cmd.param6 =            static_cast<float>(commandEntry.rgParam6);
        cmd.param7 =            commandEntry.rgParam7;
        mavlink_msg_command_long_pack_chan(
            MAVLinkProtocol::instance()->getSystemId(), MAVLinkProtocol::getComponentId(), sharedLink->mavlinkChannel(),
            &msg, _vehicle->id(), cmd.target_component, cmd.command, cmd.confirmation, cmd.param1, cmd.param2,
            cmd.param3, cmd.param4, cmd.param5, cmd.param6, cmd.param7);
    }

    // Each transmission needs a full ACK window, including the final retry.
    _list[index].elapsedTimer.start();
    if (!_vehicle->sendMessageOnLinkThreadSafe(sharedLink.get(), msg) &&
        commandEntry.command == MAV_CMD_SET_MESSAGE_INTERVAL) {
        _list[index].elapsedTimer.invalidate();
        cancelMessageIntervals();
    }
}

void MavCommandQueue::_responseTimeoutCheck()
{
    if (_list.isEmpty()) {
        return;
    }

    // Walk the list backwards since _sendFromList can remove entries. Give-up result
    // handlers invoked from _sendFromList can also re-enter the queue and remove or
    // clear entries (e.g. closing the vehicle from within the callback), so re-validate
    // the stop flag and index on every iteration.
    const QPointer guard(this);
    for (int i = _list.count() - 1; i >= 0; i--) {
        if (_stopped) {
            return;
        }
        if (i >= _list.count()) {
            i = _list.count();  // Handler removed entries below us, clamp (loop decrement follows)
            continue;
        }
        MavCommandListEntry_t& commandEntry = _list[i];
        if (commandEntry.elapsedTimer.isValid() && commandEntry.elapsedTimer.elapsed() > commandEntry.ackTimeoutMSecs) {
            // Try sending command again
            _sendFromList(i);
            if (!guard) {
                return;
            }
        }
    }
}

void MavCommandQueue::showCommandAckError(const mavlink_command_ack_t& ack)
{
    QString rawName      = MissionCommandTree::instance()->rawName(static_cast<MAV_CMD>(ack.command));
    QString friendlyName = MissionCommandTree::instance()->friendlyName(static_cast<MAV_CMD>(ack.command));
    QString commandStr   = friendlyName.isEmpty() ? rawName : QStringLiteral("%1 (%2)").arg(friendlyName, rawName);

    switch (ack.result) {
    case MAV_RESULT_TEMPORARILY_REJECTED:
        QGC::showAppMessage(tr("%1 command temporarily rejected").arg(commandStr));
        break;
    case MAV_RESULT_DENIED:
        QGC::showAppMessage(tr("%1 command denied").arg(commandStr));
        break;
    case MAV_RESULT_UNSUPPORTED:
        QGC::showAppMessage(tr("%1 command not supported").arg(commandStr));
        break;
    case MAV_RESULT_FAILED:
        QGC::showAppMessage(tr("%1 command failed").arg(commandStr));
        break;
    default:
        // Do nothing
        break;
    }
}

void MavCommandQueue::handleCommandAck(const mavlink_message_t& message, const mavlink_command_ack_t& ack)
{
    const bool isIntervalCommand = ack.command == MAV_CMD_SET_MESSAGE_INTERVAL;
    if (isIntervalCommand && (_stopped || _ignoreIntervalAck(message, ack))) {
        return;
    }

    int entryIndex = findEntryIndex(message.compid, static_cast<MAV_CMD>(ack.command));
    if (entryIndex == -1 || (isIntervalCommand && !_list[entryIndex].elapsedTimer.isValid())) {
        QString rawCommandName = MissionCommandTree::instance()->rawName(static_cast<MAV_CMD>(ack.command));
        qCDebug(MavCommandQueueLog) << "handleCommandAck Ack not in list" << rawCommandName;
        return;
    }

    if (ack.result == MAV_RESULT_IN_PROGRESS) {
        MavCommandListEntry_t commandEntry;
        if (_vehicle->px4Firmware() && ack.command == MAV_CMD_DO_AUTOTUNE_ENABLE) {
            // Hack to support PX4 autotune which does not send final result ack and just sends in progress
            commandEntry = _list.takeAt(entryIndex);
        } else {
            // Command has not completed yet, don't remove
            MavCommandListEntry_t& commandEntryRef = _list[entryIndex];
            commandEntryRef.maxTries = 1;         // Vehicle responded to command so don't retry
            if (!isIntervalCommand) {
                commandEntryRef.elapsedTimer.start();
            }
            commandEntry = commandEntryRef;
        }

        if (commandEntry.ackHandlerInfo.progressHandler) {
            (*commandEntry.ackHandlerInfo.progressHandler)(commandEntry.ackHandlerInfo.progressHandlerData, message.compid, ack);
        }
        return;
    }

    MavCommandListEntry_t commandEntry = _list.takeAt(entryIndex);
    if (isIntervalCommand) {
        const QPointer guard(this);
        _finishInterval(commandEntry, MavCmdResultCommandResultOnly, &ack);
        if (guard) {
            _startNextInterval(commandEntry.targetCompId);
        }
    } else if (commandEntry.ackHandlerInfo.resultHandler) {
        (*commandEntry.ackHandlerInfo.resultHandler)(commandEntry.ackHandlerInfo.resultHandlerData, message.compid, ack, MavCmdResultCommandResultOnly);
    } else {
        if (commandEntry.showError) {
            showCommandAckError(ack);
        }
        emit commandResult(_vehicle->id(), message.compid, ack.command, ack.result, MavCmdResultCommandResultOnly);
    }
}

QString MavCommandQueue::failureCodeToString(MavCmdResultFailureCode_t failureCode)
{
    switch (failureCode) {
    case MavCmdResultCommandResultOnly:
        return QStringLiteral("Command Result Only");
    case MavCmdResultFailureNoResponseToCommand:
        return QStringLiteral("No Response To Command");
    case MavCmdResultFailureDuplicateCommand:
        return QStringLiteral("Duplicate Command");
    case MavCmdResultFailureCancelled:
        return QStringLiteral("Cancelled");
    case MavCmdResultFailureVehicleDestroyed:
        return QStringLiteral("Vehicle Destroyed");
    default:
        return QStringLiteral("Unknown (%1)").arg(failureCode);
    }
}
