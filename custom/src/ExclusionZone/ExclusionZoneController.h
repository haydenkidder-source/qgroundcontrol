#pragma once

#include <QtCore/QJsonArray>
#include <QtCore/QList>
#include <QtCore/QMetaObject>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtPositioning/QGeoCoordinate>
#include <QtQmlIntegration/QtQmlIntegration>

#include "PlanMasterController.h"

class GeoFenceManager;
class QmlObjectListModel;
class StagedExclusionZone;
class Vehicle;

/// \brief Stages perception-derived exclusion polygons (imported from KML/SHP) for operator
/// review/approval, then merges approved zones into a specific vehicle's existing geofence.
///
/// Approved zones are merged with the target vehicle's current fence - freshly loaded from the
/// vehicle, not a stale cache - before being sent: GeoFenceManager::sendToVehicle() replaces the
/// entire fence with whatever it's given, so pushing the approved zones by themselves would
/// silently delete the vehicle's inclusion polygon, any other zones, and its breach-return point.
/// When new rings are present, the merged fence is written under ExclusionZoneApprovals as
/// exclusion-zone-approval-<UTC yyyyMMdd'T'HHmmsszzz'Z'>-sys<vehicle id>-<UUID>.json and re-read before sending.
/// The approval uses the GeoFenceController save schema. When a push that wrote an approval ends,
/// the controller attempts to write a matching -outcome.json. The operator's completion message
/// reports any failure to write it.
/// The push itself goes directly through the target Vehicle's own GeoFenceManager rather than a
/// throwaway PlanMasterController/GeoFenceController: driving the latter's send would either leak
/// the throwaway controller or risk overwriting the target vehicle's live mission (its send
/// cascade is Mission -> GeoFence -> RallyPoints).
class ExclusionZoneController : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_MOC_INCLUDE("QmlObjectListModel.h")
    Q_MOC_INCLUDE("Vehicle.h")

    Q_PROPERTY(QmlObjectListModel* stagedZones READ stagedZones CONSTANT)
    Q_PROPERTY(Vehicle* targetVehicle READ targetVehicle WRITE setTargetVehicle NOTIFY targetVehicleChanged)
    Q_PROPERTY(int approvedCount READ approvedCount NOTIFY approvedCountChanged)
    Q_PROPERTY(QString importError READ importError NOTIFY importErrorChanged)
    Q_PROPERTY(QString importSummary READ importSummary NOTIFY importSummaryChanged)

public:
    explicit ExclusionZoneController(QObject* parent = nullptr);
    ~ExclusionZoneController();

    QmlObjectListModel* stagedZones() const { return _stagedZones; }

    Vehicle* targetVehicle() const;

    void setTargetVehicle(Vehicle* vehicle);

    int approvedCount() const;

    QString importError() const { return _importError; }

    QString importSummary() const { return _importSummary; }

    /// Imports polygons from a KML/SHP file, staging one exclusion zone per polygon found.
    /// @return true if at least one polygon was imported.
    Q_INVOKABLE bool importFromFile(const QString& file);

    /// Marks a staged zone's approval state by its index in stagedZones.
    Q_INVOKABLE void setApproved(int index, bool approved);

    /// Loads targetVehicle's current fence and reconciles the approved zones against it. When new
    /// rings are present, audits and uploads the merged fence and verifies a fresh vehicle readback.
    /// Requires targetVehicle to be set and approvedCount > 0.
    /// @return true if the push was started (completion is reported via pushFinished).
    Q_INVOKABLE bool pushApproved();

signals:
    void targetVehicleChanged(Vehicle* targetVehicle);
    void approvedCountChanged();
    void importErrorChanged();
    void importSummaryChanged();
    /// Fired once the push attempt concludes, successfully or not.
    void pushFinished(bool success, QString message);

private:
    bool _approvedZonesChanged() const;

    enum class PushPhase
    {
        Idle,
        Loading,
        Sending,
        VerificationPending,
        Verifying
    };

    // Verified means readback matched the sent fence. Unverified means sending began and the
    // vehicle may hold the zones. Failed means the push stopped after approval and before sending.
    enum class PushOutcome
    {
        Verified,
        Unverified,
        Failed
    };

    struct PushAudit
    {
        QString approvalPath;
        int vehicleSysId = 0;
        int alreadyInstalled = 0;
        int repeated = 0;
        qsizetype zonesSent = 0;
    };

    struct FenceItem
    {
        int command;
        int frame;
        double parameter;
        QGeoCoordinate coordinate;
    };

    struct FenceShape
    {
        int command;
        double parameter;
        QList<QGeoCoordinate> vertices;
    };

    static bool _readFenceItems(GeoFenceManager* fenceMgr, QList<FenceItem>& items);
    static bool _parseFence(const QList<FenceItem>& items, QList<FenceShape>& shapes);
    static PlanMasterController::VerifiedFence _verifiedFence(const QList<FenceShape>& shapes);
    void _mergeAndSend(GeoFenceManager* fenceMgr, const QList<FenceShape>& loadedShapes);
    void _startVerification(quint64 transactionId);
    void _completeVerified(const PlanMasterController::VerifiedFence& snapshot, bool noOp);
    bool _fenceMatches(GeoFenceManager* fenceMgr) const;
    void _failTransaction(const QString& reason, bool addContext = true);
    [[nodiscard]] static bool _writeOutcome(const PushAudit& audit, PushOutcome outcome, const QString& message,
                                            QString& outcomePath);
    void _clearTransaction();

    QmlObjectListModel* _stagedZones = nullptr;
    QString _importError;
    QString _importSummary;
    QPointer<Vehicle> _targetVehicle;
    QPointer<Vehicle> _transactionVehicle;
    bool _pushInProgress = false;
    PushPhase _pushPhase = PushPhase::Idle;
    quint64 _transactionId = 0;
    bool _recoveryRequiresReadback = false;
    QPointer<GeoFenceManager> _transactionFenceManager;
    QList<FenceItem> _expectedFence;
    QList<QPointer<StagedExclusionZone>> _approvedZones;
    QJsonArray _approvedPolygons;
    QList<QList<QGeoCoordinate>> _approvedRings;
    PushAudit _pushAudit;
    QTimer _transactionTimer;
    QMetaObject::Connection _targetDestroyedConnection;
    QMetaObject::Connection _transactionDestroyedConnection;
    QMetaObject::Connection _transactionLinkConnection;
    QMetaObject::Connection _transactionCommunicationConnection;
    QMetaObject::Connection _fenceRemoveConnection;

    QMetaObject::Connection _fenceLoadCompleteConnection;
    QMetaObject::Connection _fenceLoadErrorConnection;
    QMetaObject::Connection _fenceErrorConnection;
    QMetaObject::Connection _fenceSendCompleteConnection;
};
