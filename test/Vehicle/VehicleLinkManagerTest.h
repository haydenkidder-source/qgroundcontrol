#pragma once

#include "BaseClasses/CommsTest.h"
#include "LinkConfiguration.h"
#include "LinkInterface.h"
#include "MockLink.h"

class VehicleLinkManagerTest : public CommsTest
{
    Q_OBJECT

private slots:
    void _simpleLinkTest();
    void _simpleCommLossTest();
    void _multiLinkSingleVehicleTest();
    void _multiLinkTotalCommLossRecoveryTest();
    void _linkLiveness_data();
    void _linkLiveness();
    void _linkAttachment_data();
    void _linkAttachment();
    void _heartbeatStateMerge_data();
    void _heartbeatStateMerge();
    void _connectionRemovedTest();
    void _highLatencyLinkTest();

private:
    void _startMockLink(int mockIndex, bool highLatency, bool incrementVehicleId,
                        SharedLinkConfigurationPtr& sharedConfig, SharedLinkInterfacePtr& mockLink,
                        bool startWithCommLost = false);
    static void _receiveMessage(LinkInterface* link, const mavlink_message_t& message);

    static constexpr const char* _primaryLinkChangedSignalName = "primaryLinkChanged";
    static constexpr const char* _allLinksRemovedSignalName = "allLinksRemoved";
    static constexpr const char* _communicationLostChangedSignalName = "communicationLostChanged";
    static constexpr const char* _communicationLostEnabledChangedSignalName = "communicationLostEnabledChanged";
    static constexpr const char* _linkNamesChangedSignalName = "linkNamesChanged";
    static constexpr const char* _linkStatusesChangedSignalName = "linkStatusesChanged";
};
