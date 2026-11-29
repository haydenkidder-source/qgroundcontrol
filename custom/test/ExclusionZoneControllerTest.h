#pragma once

#include <QtCore/QPointer>
#include <QtCore/QTemporaryDir>
#include <QtPositioning/QGeoCoordinate>

#include "VehicleTestManualConnect.h"

class ExclusionZoneController;

class ExclusionZoneControllerTest : public VehicleTestManualConnect
{
    Q_OBJECT

private slots:
    void init() override;
    void cleanup() override;
    void _importKml();
    void _importFailurePreservesZones();
    void _importShp();
    void _importMissingAndUnsupported();
    void _exclusiveToken();
    void _pushRejectedWhileExclusive();
    void _testPushRejectedDuringPlanUpload();
    void _testPlanUploadRejectedDuringPush();
    void _verifiedPushUpdatesPlan_data();
    void _verifiedPushUpdatesPlan();
    void _verifiedPushPlanAlreadyMatches();
    void _verifiedPushPreservesPlanFile();
    void _failedVerificationPreservesPlan();
    void _pushVerification_data();
    void _pushVerification();
    void _pushWireVerification_data();
    void _pushWireVerification();
    void _initialFenceValidation_data();
    void _initialFenceValidation();
    void _reconciliation_data();
    void _reconciliation();
    void _retryAfterUnverifiedPush();
    void _approvalCreationFailure_data();
    void _approvalCreationFailure();
    void _uploadRejectedAuditOutcome();
    void _destroyedDuringUploadAuditOutcome();
    void _existingOutcomePreserved_data();
    void _existingOutcomePreserved();
    void _stagedZoneLifetime_data();
    void _stagedZoneLifetime();

private:
    void _seedFence(bool unspecifiedAltitude);
    void _stageZone(ExclusionZoneController& controller);
    void _stageZone(ExclusionZoneController& controller, const QList<QGeoCoordinate>& vertices);
    void _connectOtherVehicle();
    void _expectFenceError(int errorCode, const QString& message);

    QTemporaryDir _directory;
    QVariant _savePath;
    QVariant _audioMuted;
    QPointer<MockLink> _otherLink;
};
