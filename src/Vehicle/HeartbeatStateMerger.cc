#include "HeartbeatStateMerger.h"

#include <algorithm>

bool HeartbeatStateMerger::accept(const void* link, uint8_t baseMode, uint32_t customMode, qint64 nowMs)
{
    while (!_replacedStates.empty() && nowMs - _replacedStates.front().replacedAtMs >= kSkewMs) {
        _replacedStates.pop_front();
    }

    const State state{baseMode, customMode};
    if (_appliedState) {
        if (state == *_appliedState) {
            return true;
        }
        if (link != _sourceLink && std::ranges::any_of(_replacedStates, [&state](const ReplacedState& replaced) {
                return state == replaced.state;
            })) {
            return false;
        }

        if (_replacedStates.size() == MAX_REPLACED_STATES) {
            _replacedStates.pop_front();
        }
        _replacedStates.push_back({*_appliedState, nowMs});
    }

    _appliedState = state;
    _sourceLink = link;
    return true;
}
