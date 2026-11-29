#include "MAVLinkStreamConfig.h"

#include "MAVLinkLib.h"

MAVLinkStreamConfig::MAVLinkStreamConfig(const SetMessageIntervalCb& messageIntervalCb)
    : _messageIntervalCb(messageIntervalCb)
{
}

void MAVLinkStreamConfig::setHighRateRateAndAttitude()
{
    static constexpr int requestedRate = static_cast<int>(1000000.0 / 100.0); // 100 Hz in usecs (better set this a bit higher than actually needed,
    // to give it more priority in case of exceeding link bandwidth)

    _nextDesiredRates = QList<DesiredStreamRate>{{
        {MAVLINK_MSG_ID_ATTITUDE_QUATERNION, requestedRate},
        {MAVLINK_MSG_ID_ATTITUDE_TARGET, requestedRate},
    }};
    // we could check if we're already configured as requested

    setNextState(State::Configuring);
}

void MAVLinkStreamConfig::setHighRateVelAndPos()
{
    static constexpr int requestedRate = static_cast<int>(1000000.0 / 100.0);
    _nextDesiredRates = QList<DesiredStreamRate>{{
        {MAVLINK_MSG_ID_LOCAL_POSITION_NED, requestedRate},
        {MAVLINK_MSG_ID_POSITION_TARGET_LOCAL_NED, requestedRate},
    }};
    setNextState(State::Configuring);
}

void MAVLinkStreamConfig::setHighRateAltAirspeed()
{
    static constexpr int requestedRate = static_cast<int>(1000000.0 / 100.0);
    _nextDesiredRates = QList<DesiredStreamRate>{{
        {MAVLINK_MSG_ID_NAV_CONTROLLER_OUTPUT, requestedRate},
        {MAVLINK_MSG_ID_VFR_HUD, requestedRate},
    }};
    setNextState(State::Configuring);
}

void MAVLinkStreamConfig::_handleTuningResult(int id, const mavlink_command_ack_t& ack,
                                              MavCmdResultFailureCode_t failureCode, bool sent)
{
    if (sent) {
        _changedIds.append(id);
    }

    if (failureCode == MavCmdResultFailureVehicleDestroyed) {
        _restorePending = !_changedIds.isEmpty();
        _state = _nextState = State::Idle;
        return;
    }

    if (ack.result != MAV_RESULT_ACCEPTED || failureCode != MavCmdResultCommandResultOnly) {
        _desiredRates.clear();
        _nextDesiredRates.clear();
        _nextState = State::Idle;
        _beginRestore(false);
        return;
    }

    nextDesiredRate();
}

void MAVLinkStreamConfig::setNextState(State state)
{
    _nextState = state;
    if (_state == State::Idle) {
        _beginRestore(true);
    }
}

void MAVLinkStreamConfig::nextDesiredRate()
{
    if (_nextState != State::Idle) { // allow state to be interrupted by a new request
        _desiredRates.clear();
        _beginRestore(true);
        return;
    }

    if (_desiredRates.empty()) {
        _state = State::Idle;
        return;
    }

    const DesiredStreamRate rate = _desiredRates.takeLast();
    _messageIntervalCb(rate.messageId, rate.rate, true,
                       [this, id = rate.messageId](const mavlink_command_ack_t& ack, MavCmdResultFailureCode_t failure,
                                                   bool sent) { _handleTuningResult(id, ack, failure, sent); });
}

void MAVLinkStreamConfig::restoreDefaults()
{
    setNextState(State::RestoringDefaults);
}

void MAVLinkStreamConfig::retryPendingRestores()
{
    if (_restorePending && _state == State::Idle) {
        _beginRestore(false);
    }
}

void MAVLinkStreamConfig::_beginRestore(bool showError)
{
    _state = State::RestoringDefaults;
    _showRestoreError = showError;
    // Each opportunity gets one attempt per ID, even if a result handler runs inline.
    _remainingRestores = _changedIds;
    _restoreNextDefault();
}

void MAVLinkStreamConfig::_restoreNextDefault()
{
    if (_remainingRestores.isEmpty()) {
        _restorePending = !_changedIds.isEmpty();
        const State next = _nextState;
        _state = _nextState = State::Idle;
        if (!_restorePending && next == State::Configuring) {
            _state = State::Configuring;
            _desiredRates.swap(_nextDesiredRates);
            nextDesiredRate();
        }
        return;
    }

    const int id = _remainingRestores.takeLast();
    _messageIntervalCb(id, 0, _showRestoreError,
                       [this, id](const mavlink_command_ack_t& ack, MavCmdResultFailureCode_t failure, bool) {
                           if (ack.result == MAV_RESULT_ACCEPTED && failure == MavCmdResultCommandResultOnly) {
                               _changedIds.removeOne(id);
                           }
                           if (failure == MavCmdResultFailureVehicleDestroyed) {
                               _remainingRestores.clear();
                               _nextState = State::Idle;
                           }
                           _restoreNextDefault();
                       });
}
