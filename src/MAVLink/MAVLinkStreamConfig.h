#pragma once

#include <functional>

#include <QtCore/QList>

#include "VehicleTypes.h"

/// \brief Allows to configure a set of mavlink streams to a specific rate, and restore back to default.
///
/// Note that only one set is active at a time.

class MAVLinkStreamConfig : private VehicleTypes
{
public:
    using SetMessageIntervalCb =
        std::function<void(int messageId, int intervalUs, bool showError, MessageIntervalResultHandler resultHandler)>;

    explicit MAVLinkStreamConfig(const SetMessageIntervalCb& messageIntervalCb);

    void setHighRateRateAndAttitude();
    void setHighRateVelAndPos();
    void setHighRateAltAirspeed();

    void restoreDefaults();
    void retryPendingRestores();

private:
    enum class State {
        Idle,
        RestoringDefaults,
        Configuring
    };

    struct DesiredStreamRate {
        const int messageId = 0;
        const int rate = 0;
    };

    void _beginRestore(bool showError);
    void _restoreNextDefault();
    void nextDesiredRate();
    void setNextState(State state);
    void _handleTuningResult(int id, const mavlink_command_ack_t& ack, MavCmdResultFailureCode_t failureCode,
                             bool sent);

    State _state{State::Idle};
    bool _restorePending = false;
    bool _showRestoreError = false;
    QList<DesiredStreamRate> _desiredRates;
    QList<int> _changedIds;
    QList<int> _remainingRestores;

    State _nextState{State::Idle};
    QList<DesiredStreamRate> _nextDesiredRates;

    const SetMessageIntervalCb _messageIntervalCb;
};
