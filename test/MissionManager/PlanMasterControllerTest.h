#pragma once

#include <cstdint>

#include <QtCore/QList>
#include <QtCore/QPointer>

#include "BaseClasses/VehicleTest.h"

class PlanMasterController;

class PlanMasterControllerTest : public VehicleTest
{
    Q_OBJECT

private slots:
    void init() final;
    void cleanup() final;

    void _testMissionPlannerFileLoad();
    void _testManualTestPlansLoad_data();
    void _testManualTestPlansLoad();
    void _testTakeoffTextFileLoad_data();
    void _testTakeoffTextFileLoad();
    void _testActiveVehicleChanged();
    void _testUploadInterruptedByVehicleChange_data();
    void _testUploadInterruptedByVehicleChange();
    void _testEditDuringUploadKeepsDirty_data();
    void _testEditDuringUploadKeepsDirty();
    void _testEditDuringDownloadKeepsDirty_data();
    void _testEditDuringDownloadKeepsDirty();
    void _testDirtyFlagsMatrix_data();
    void _testDirtyFlagsMatrix();

    // File name property tests
    void _testFileAssociationSetOnLoad();
    void _testFileAssociationClearedOnRemoveAll();
    void _testFileAssociationClearedOnRemoveAllFromVehicle();
    void _testRemoveAllFromVehicleCompletedOnSuccess();
    void _testRemoveAllFromVehicleCompletedOnFailure();
    void _testRemoveAllFromVehicleCompletedOnVehicleDisconnect();
    void _testRemoveAllFromVehicleCompletedFromVehicleAcks();
    void _testRemoveAllFromVehicleRejectsOverlappingRequest();
    void _testRemoveAllFromVehicleFollowsRequestedVehicle();
    void _testRemoveAllFromVehicleSupersededOnOtherVehicle();
    void _testRemoveAllFromVehicleUnderFleetChurn();
    void _testSaveUpdatesFileName();
    void _testFailedLoadClearsFileAssociation();
    void _testDownloadClearsFileAssociation();
    void _testBackgroundSyncPreservesFileAssociation();
    void _testUnrequestedSendCompletePreservesDirtyForUpload();
    void _testVerifiedFenceMerge();
    void _testVerifiedFenceRequireReload();
    void _testVerifiedFenceVehicleIsolation();
    void _testVerifiedFenceMergeUsesWireIdentity_data();
    void _testVerifiedFenceMergeUsesWireIdentity();
    void _testDegreesToWire_data();
    void _testDegreesToWire();
    void _testDegreesToWireRecoversSampledWireIntegers();
    void _testSameWirePosition_data();
    void _testSameWirePosition();
    void _testSameWireRing_data();
    void _testSameWireRing();
    void _testFenceRoundTripKeepsWireIntegers();
    void _testMissionFrameParamsToWire_data();
    void _testMissionFrameParamsToWire();
    void _testStaleInitialPlanLoadRallyCompletePreservesPlan();
    void _testShowPlanFromVehicleClearsFileAssociation();

    // showCreateFromTemplate tests — template selection mode
    void _testTemplateModeHidesTemplatesOnPlanCreatorSelection();
    void _testTemplateModeHidesTemplatesOnFileLoad();
    void _testTemplateModeRestoredOnRemoveAll();
    void _testTemplateModeRestoredOnIndividualItemRemoval();

    // showCreateFromTemplate tests — manual creation mode
    void _testManualCreationHidesTemplates();
    void _testManualCreationRestoredOnRemoveAll();
    void _testManualCreationRestoredOnIndividualItemRemoval();

    void _testPlanCreatorsFiltered();

    void _testEditMarksDirtyForSave_data();
    void _testEditMarksDirtyForSave();
    void _testRallyPointFileFrames_data();
    void _testRallyPointFileFrames();
    void _testRallyPointFramesSurviveSave();
    void _testRallyPointDefaultAltitude_data();
    void _testRallyPointDefaultAltitude();
    void _testRallyPointFramesSurviveVehicleRoundTrip();
    void _testPendingRallyTerrainBlocksSaveAndUpload();

    void _testPlanVehicleIdOfflineAndNotify();
    void _testPlanVehicleIdInitialAdoption();
    void _testPlanVehicleIdKeepAndLoad();
    void _testPlanVehicleIdDirtyDisconnectKeepsAssociation();
    void _testPlanVehicleIdExplicitDownloads();
    void _testPlanVehicleIdEditDuringDownload_data();
    void _testPlanVehicleIdEditDuringDownload();
    void _testPlanVehicleIdCachedShowWaitsForReplacement();
    void _testPlanVehicleIdPartialSectionAdoption_data();
    void _testPlanVehicleIdPartialSectionAdoption();
    void _testPlanVehicleIdStaleDownloadKeepsAssociation();
    void _testPlanVehicleIdPendingDownloadDisconnectKeepsAssociation();
    void _testPlanVehicleIdFileLoad_data();
    void _testPlanVehicleIdFileLoad();
    void _testPlanVehicleIdNewBuffer_data();
    void _testPlanVehicleIdNewBuffer();
    void _testPlanVehicleIdFailedDownloadClearsAssociation_data();
    void _testPlanVehicleIdFailedDownloadClearsAssociation();
    void _testPlanVehicleIdUpload_data();
    void _testPlanVehicleIdUpload();
    void _testPlanVehicleIdUploadRetryAfterFailure_data();
    void _testPlanVehicleIdUploadRetryAfterFailure();
    void _testUploadTokenReleasedOnVehicleChange();
    void _testPlanVehicleIdStaticVehicle();

private:
    /// Connects an additional PX4 MockLink vehicle (tracked in _extraLinks) and waits for its initial connect
    Vehicle* _connectExtraVehicle(bool withMission = false);
    void _populatePlanForIdentityTransfer();

    /// The first `count` integers from `first` whose 1e-7 decode does not truncate back to themselves.
    static QList<int32_t> _driftingWireIntegers(int32_t first, int count);

    enum DirtyScenario
    {
        UploadPreservesSaveDirty,
        UploadFalseOnPlanClear,
        UploadTrueWhenSaveTrue,
        UploadTrueOnNewPlanLoad,
        SaveToFilePreservesUploadDirty,
        SaveFalseOnSuccessfulLoad,
        ClearSaveDirtyPreservesUpload,
        DownloadWithItemsNotDirtyForSave,
        DownloadEmptyNotDirtyForSave,
    };

    enum DirtyState {
        DirtyStateFalse,
        DirtyStateTrue,
        DirtyStateUnchanged
    };

    PlanMasterController* _masterController = nullptr;
    QList<QPointer<MockLink>> _extraLinks;
};
