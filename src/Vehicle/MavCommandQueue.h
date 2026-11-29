#pragma once

#include <functional>
#include <optional>

#include <QtCore/QElapsedTimer>
#include <QtCore/QHash>
#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QTimer>

#include "VehicleTypes.h"

class Vehicle;

/// \brief Owns the COMMAND_LONG / COMMAND_INT send/retry/ack pipeline for a single Vehicle.
///
/// Each outbound command is appended to a per-vehicle queue with its retry policy
/// and ack timeout. A periodic timer resends entries whose ack window has expired;
/// incoming COMMAND_ACK messages are matched by (compId, command) and either complete
/// the entry or refresh its timer on MAV_RESULT_IN_PROGRESS (except for interval commands).
///
class MavCommandQueue : public QObject, public VehicleTypes
{
    Q_OBJECT

public:
    explicit MavCommandQueue(Vehicle* vehicle);
    ~MavCommandQueue();

    // Public send API — mirrors Vehicle's historical sendMavCommand* surface.
    void sendCommand           (int compId, MAV_CMD command, bool showError, float param1 = 0.0f, float param2 = 0.0f, float param3 = 0.0f, float param4 = 0.0f, float param5 = 0.0f, float param6 = 0.0f, float param7 = 0.0f);
    void sendCommandDelayed    (int compId, MAV_CMD command, bool showError, int milliseconds, float param1 = 0.0f, float param2 = 0.0f, float param3 = 0.0f, float param4 = 0.0f, float param5 = 0.0f, float param6 = 0.0f, float param7 = 0.0f);
    void sendCommandInt        (int compId, MAV_CMD command, MAV_FRAME frame, bool showError, float param1, float param2, float param3, float param4, double param5, double param6, float param7);

    void sendCommandWithHandler    (const MavCmdAckHandlerInfo_t* ackHandlerInfo, int compId, MAV_CMD command, float param1 = 0.0f, float param2 = 0.0f, float param3 = 0.0f, float param4 = 0.0f, float param5 = 0.0f, float param6 = 0.0f, float param7 = 0.0f);
    void sendCommandIntWithHandler (const MavCmdAckHandlerInfo_t* ackHandlerInfo, int compId, MAV_CMD command, MAV_FRAME frame, float param1 = 0.0f, float param2 = 0.0f, float param3 = 0.0f, float param4 = 0.0f, double param5 = 0.0, double param6 = 0.0, float param7 = 0.0f);

    /// Result handlers can run inline from setMessageInterval/sendWorker (including on a stopped
    /// queue or during communication loss), and from stop(). Retry on a later opportunity.
    void setMessageInterval(int compId, int messageId, float intervalUs, bool showError,
                            MessageIntervalResultHandler resultHandler = {},
                            MessageIntervalPriority priority = MessageIntervalPriority::Explicit);
    void cancelMessageIntervals();

    void sendCommandWithLambdaFallback(std::function<void()> lambda, int compId, MAV_CMD command, bool showError, float param1 = 0.0f, float param2 = 0.0f, float param3 = 0.0f, float param4 = 0.0f, float param5 = 0.0f, float param6 = 0.0f, float param7 = 0.0f);
    void sendCommandIntWithLambdaFallback(std::function<void()> lambda, int compId, MAV_CMD command, MAV_FRAME frame, bool showError, float param1 = 0.0f, float param2 = 0.0f, float param3 = 0.0f, float param4 = 0.0f, double param5 = 0.0, double param6 = 0.0, float param7 = 0.0f);

    /// Full-control entry point used by higher-level coordinators (e.g. RequestMessageCoordinator)
    /// that need to set commandInt/frame/handlers explicitly. Consumers should prefer the
    /// typed send* wrappers above.
    void sendWorker(bool commandInt, bool showError, const MavCmdAckHandlerInfo_t* ackHandlerInfo, int compId,
                    MAV_CMD command, MAV_FRAME frame, float param1, float param2, float param3, float param4,
                    double param5, double param6, float param7, MessageIntervalResultHandler intervalResultHandler = {},
                    MessageIntervalPriority priority = MessageIntervalPriority::Explicit);

    /// True if a matching (targetCompId, command) is already queued or awaiting ack.
    bool isPending(int targetCompId, MAV_CMD command) const;

    /// Index of a matching entry in the pending queue, or -1. Exposed for test use.
    int findEntryIndex(int targetCompId, MAV_CMD command) const;

    /// Process a COMMAND_ACK — match it to a pending entry and fire callbacks.
    void handleCommandAck(const mavlink_message_t& message, const mavlink_command_ack_t& ack);

    /// Stop processing and deliver terminal results for pending interval requests.
    void stop();

    static QString failureCodeToString(MavCmdResultFailureCode_t failureCode);
    static void showCommandAckError(const mavlink_command_ack_t& ack);

    static constexpr int kMaxRetryCount = 3;

    /// Test-only: shorten the ack timeout for tests whose outcome depends on at least one ack window
    /// expiring (no ack, or ack only after a retry). Tests where every command is acked on first send
    /// must leave this unset so they run against the production timeout.
    static void setTestAckTimeoutOverride(std::optional<int> msecs);
    static std::optional<int> testAckTimeoutOverride();

signals:
    /// Emitted for terminal ACKs and synthesized failures (including timeout and interval cancellation)
    /// when there is no user-provided result handler.
    void commandResult(quint32 vehicleId, int targetComponent, int command, int ackResult, int failureCode);

private slots:
    void _responseTimeoutCheck();

private:
#ifdef QGC_UNITTEST_BUILD
    friend class MessageIntervalCommandTest;
#endif

    typedef struct MavCommandListEntry {
        int                     targetCompId        = 0;
        bool                    useCommandInt       = false;
        MAV_CMD                 command;
        MAV_FRAME               frame;
        float                   rgParam1            = 0;
        float                   rgParam2            = 0;
        float                   rgParam3            = 0;
        float                   rgParam4            = 0;
        double                  rgParam5            = 0;
        double                  rgParam6            = 0;
        float                   rgParam7            = 0;
        bool                    showError           = true;
        MavCmdAckHandlerInfo_t  ackHandlerInfo;
        int                     maxTries            = kMaxRetryCount;
        int                     tryCount            = 0;
        QElapsedTimer elapsedTimer;  // Invalid while an interval command waits to be sent.
        int                     ackTimeoutMSecs     = 0;
        MessageIntervalResultHandler intervalResultHandler;
        MessageIntervalPriority intervalPriority = MessageIntervalPriority::Explicit;
    } MavCommandListEntry_t;

    struct IntervalAck
    {
        uint16_t checksum = 0;
        uint messagesReceived = 0;
        QElapsedTimer receivedAt;
    };

    struct IntervalComponentState
    {
        QElapsedTimer quietPeriod;
        QHash<uint8_t, IntervalAck> recentAcks;
    };

    void sendCommandWithLambdaFallbackWorker(std::function<void()> lambda, bool commandInt, int compId, MAV_CMD command, MAV_FRAME frame, bool showError, float param1, float param2, float param3, float param4, double param5, double param6, float param7);

    void _sendFromList(int index);
    void _queueInterval(MavCommandListEntry_t entry);
    void _startNextInterval(int compId);
    void _startIntervalQuietPeriod(int compId);
    bool _ignoreIntervalAck(const mavlink_message_t& message, const mavlink_command_ack_t& ack);
    void _finishInterval(const MavCommandListEntry_t& entry, MavCmdResultFailureCode_t failureCode,
                         const mavlink_command_ack_t* commandAck = nullptr);
    void _cancelIntervals(MavCmdResultFailureCode_t failureCode);
    static bool _shouldRetry(MAV_CMD command);
    static bool _canBeDuplicated(MAV_CMD command);
    static int _responseCheckIntervalMSecs();
    static int _ackTimeoutMSecs();
    static QString _formatCommand(MAV_CMD command, float param1);

    Vehicle*                         _vehicle = nullptr;
    QList<MavCommandListEntry_t>     _list;
    QHash<int, IntervalComponentState> _intervalComponents;
    QTimer                           _responseCheckTimer;
    bool                             _stopped = false;  // set by stop(), gates all send paths

    static constexpr int _ackTimeoutMSecsDefault     = 1200;
    static constexpr int _ackTimeoutMSecsHighLatency = 120000;
    // COMMAND_ACK carries no requested message ID. This window reduces the chance of matching a late ACK.
    static constexpr int INTERVAL_ACK_QUIET_PERIOD_MS = 4000;
    static constexpr uint MAVLINK_SEQUENCE_SPACE = 256;
    static std::optional<int>        _testAckTimeoutOverride;
};
