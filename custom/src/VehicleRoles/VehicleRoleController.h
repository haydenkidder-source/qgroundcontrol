#pragma once

#include <functional>

#include <QtCore/QHash>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QMap>
#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtQmlIntegration/QtQmlIntegration>

class LinkConfiguration;
class LinkPreferenceController;
class QmlObjectListModel;
class Vehicle;

/// \brief A single named link association within a VehicleRoleEntry (e.g. "RFD900x" pointing at
/// the LinkConfiguration named "Rover RFD900x").
///
/// Association is by LinkConfiguration::name() rather than by holding a LinkConfiguration
/// pointer directly: configurations are recreated during editing (see
/// LinkManager::endConfigurationEditing()), and this needs to survive that as well as round-trip
/// through JSON. linkConfigName() is empty until the operator attaches (or creates) a real link
/// configuration for this association.
///
/// Mutated only through VehicleRoleController (same controller-owns-mutation style as
/// VehicleRoleEntry) so every change goes through one place that also persists it.
class VehicleRoleLinkEntry : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Created by VehicleRoleController")

    Q_PROPERTY(QString label READ label NOTIFY labelChanged)
    Q_PROPERTY(QString linkConfigName READ linkConfigName NOTIFY linkConfigNameChanged)
    Q_PROPERTY(bool preferred READ preferred NOTIFY preferredChanged)

public:
    VehicleRoleLinkEntry(const QString& label, const QString& linkConfigName, QObject* parent = nullptr);

    QString label() const { return _label; }

    QString linkConfigName() const { return _linkConfigName; }

    bool preferred() const { return _preferred; }

    void setPreferred(bool preferred);
    void setLabel(const QString& label);
    void setLinkConfigName(const QString& linkConfigName);

signals:
    void preferredChanged(bool preferred);
    void labelChanged(QString label);
    void linkConfigNameChanged(QString linkConfigName);

private:
    bool _preferred = false;
    QString _label;
    QString _linkConfigName;
};

/// \brief A single sysid -> role/nickname assignment, plus its named link associations.
///
/// Mutated only through VehicleRoleController (mirrors StagedExclusionZone's
/// controller-owns-mutation style) so every change goes through one place that also persists it.
class VehicleRoleEntry : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Created by VehicleRoleController")
    Q_MOC_INCLUDE("QmlObjectListModel.h")

    Q_PROPERTY(quint32 sysid READ sysid CONSTANT)
    Q_PROPERTY(QString role READ role NOTIFY roleChanged)
    Q_PROPERTY(QString name READ name NOTIFY nameChanged)
    Q_PROPERTY(int port READ port NOTIFY portChanged)
    Q_PROPERTY(QmlObjectListModel* links READ links CONSTANT)

public:
    VehicleRoleEntry(quint32 sysid, const QString& role, const QString& name, int port, QObject* parent = nullptr);

    quint32 sysid() const { return _sysid; }

    QString role() const { return _role; }

    QString name() const { return _name; }

    /// The vehicle's assigned ground-station UDP port, for reference only (see
    /// custom/FIELD_RADIO_SETUP.md) - 0 means unassigned. Setting this does not create, modify or
    /// look up any actual comm link; the UDP port is a setting of the vehicle's link. Superseded by
    /// links() (see VehicleRoleLinkEntry): no page edits it any more, but it is still saved and
    /// loaded so existing files round-trip.
    int port() const { return _port; }

    /// This entry's named link associations (e.g. "RFD900x", "Microhard 2450", "WFB-NG"), each
    /// optionally pointing at a real LinkConfiguration. See VehicleRoleLinkEntry.
    QmlObjectListModel* links() const { return _links; }

    void setRole(const QString& role);
    void setName(const QString& name);
    void setPort(int port);

signals:
    void roleChanged(QString role);
    void nameChanged(QString name);
    void portChanged(int port);

private:
    quint32 _sysid = 0;
    QString _role;
    QString _name;
    int _port = 0;
    QmlObjectListModel* _links = nullptr;
};

/// \brief Remembers which MAVLink system ID (sysid) corresponds to which of the program's
/// permanent vehicles, identified by ArduPilot vehicle type (role) plus an optional operator
/// nickname (name).
///
/// QGC already reads each vehicle's sysid from its heartbeat (Vehicle::id(), set on the vehicle
/// side by the ArduPilot SYSID_THISMAV parameter, the same value Mission Planner uses to
/// deconflict autopilots on a shared link) but has no persisted concept of which sysid means
/// which vehicle, and no way to show an operator-facing name anywhere. This is presentation-layer
/// bookkeeping only - it does not gate any safety-relevant behavior (rover takeover continues to
/// use Vehicle::rover()/MAV_TYPE, unchanged).
class VehicleRoleController : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_MOC_INCLUDE("QmlObjectListModel.h")
    Q_MOC_INCLUDE("Vehicle.h")

    Q_PROPERTY(QmlObjectListModel* roleEntries READ roleEntries CONSTANT)
    Q_PROPERTY(QStringList availableRoles READ availableRoles CONSTANT)
    Q_PROPERTY(
        int failbackHoldSeconds READ failbackHoldSeconds WRITE setFailbackHoldSeconds NOTIFY failbackHoldSecondsChanged)
    Q_PROPERTY(int linkReturnStatusRevision READ linkReturnStatusRevision NOTIFY linkReturnStatusChanged)
    Q_PROPERTY(QString persistenceError READ persistenceError NOTIFY persistenceErrorChanged)
    Q_PROPERTY(QString persistenceNotice READ persistenceNotice NOTIFY persistenceNoticeChanged)

public:
    explicit VehicleRoleController(QObject* parent = nullptr);

    int failbackHoldSeconds() const { return _failbackHoldSeconds; }

    void setFailbackHoldSeconds(int seconds);

    int linkReturnStatusRevision() const { return _linkReturnStatusRevision; }

    QString persistenceError() const { return _persistenceError; }

    QString persistenceNotice() const { return _persistenceNotice; }

    Q_INVOKABLE QString linkReturnStatus(quint32 sysid) const;

    QmlObjectListModel* roleEntries() const { return _roleEntries; }

    /// The fixed set of ArduPilot vehicle types entries can be grouped under. Not user-extensible:
    /// this is ArduPilot's own set of distinct vehicle firmwares/products, independent of which
    /// specific vehicles this program happens to fly.
    QStringList availableRoles() const
    {
        return {QStringLiteral("Copter"), QStringLiteral("Plane"),   QStringLiteral("Rover"),
                QStringLiteral("Sub"),    QStringLiteral("Tracker"), QStringLiteral("Blimp")};
    }

    /// Adds a new sysid/role/name/port assignment, or updates the existing entry for that sysid if
    /// one is already present. Ignored if sysid is outside the valid system ID range [1,4294967295], role
    /// isn't one of availableRoles(), port is outside [0,65535] (0 means unassigned), or name is
    /// already another vehicle's nickname (see isNicknameTaken()).
    Q_INVOKABLE void addEntry(quint32 sysid, const QString& role, const QString& name, int port);

    Q_INVOKABLE bool hasEntry(quint32 sysid) const { return _indexForSysid(sysid) >= 0; }

    Q_INVOKABLE bool addEntryIfNew(quint32 sysid, const QString& role, const QString& name, int port);

    Q_INVOKABLE void removeEntry(int index);
    Q_INVOKABLE void setRole(int index, const QString& role);
    Q_INVOKABLE void setName(int index, const QString& name);
    Q_INVOKABLE void setPort(int index, int port);

    /// The ArduPilot vehicle type that best matches a connected vehicle's own MAV_TYPE, offered as the default when its
    /// sysid has no entry yet. Empty if vehicle is null or its type is not one availableRoles() can be inferred from;
    /// the operator picks one then. The operator can always override the suggestion.
    Q_INVOKABLE QString suggestedRole(Vehicle* vehicle) const;

    /// suggestedRole() for a bare MAV_TYPE value.
    static QString roleForMavType(int mavType);

    /// True if a vehicle other than exceptSysid already has this nickname, ignoring case and
    /// surrounding whitespace. Nicknames identify vehicles to the operator, so each must be
    /// distinct. An empty nickname is never taken. Callers editing a vehicle's own nickname pass
    /// its sysid as exceptSysid.
    Q_INVOKABLE bool isNicknameTaken(const QString& name, quint32 exceptSysid) const;

    /// Returns the assigned name for sysid, or an empty string if unassigned. Callers should fall
    /// back to a generic label.
    Q_INVOKABLE QString nameForSysid(quint32 sysid) const;
    /// Returns the assigned role for sysid, or an empty string if unassigned.
    Q_INVOKABLE QString roleForSysid(quint32 sysid) const;

    /// Returns the assigned port for sysid, or 0 (unassigned) if sysid has no entry.
    Q_INVOKABLE int portForSysid(quint32 sysid) const;

    /// Returns the link associations for sysid, or nullptr if sysid has no entry.
    Q_INVOKABLE QmlObjectListModel* linksForSysid(quint32 sysid) const;

    /// Adds a new named link association (e.g. "RFD900x") to the entry at index, optionally
    /// already pointing at an existing LinkConfiguration by name - pass an empty string to leave
    /// it unattached for now, the operator can attach or create one later with
    /// setLinkConfigName(). Ignored (returns -1) if index is out of range or label is empty.
    /// Returns the new link's index within that entry's links list.
    Q_INVOKABLE int addLink(int index, const QString& label, const QString& linkConfigName);

    Q_INVOKABLE void removeLink(int index, int linkIndex);
    Q_INVOKABLE void setLinkLabel(int index, int linkIndex, const QString& label);
    Q_INVOKABLE void setLinkConfigName(int index, int linkIndex, const QString& linkConfigName);

    Q_INVOKABLE void setLinkPreferred(int index, int linkIndex, bool preferred);
    Q_INVOKABLE QString preferredLinkConfigNameForSysid(quint32 sysid) const;

    /// True if a live LinkInterface exists right now for a LinkConfiguration with this name - i.e.
    /// the link is actually connected, not merely configured or pending auto-reconnect. An empty
    /// linkConfigName (an association not yet pointed at a real link) is never connected.
    Q_INVOKABLE bool isLinkConfigConnected(const QString& linkConfigName) const;

signals:
    void linkPreferencesChanged();
    void linkConfigurationRenamed(const QString& oldName, const QString& newName, bool unambiguous);
    void failbackHoldSecondsChanged();
    void linkReturnStatusChanged();
    void persistenceErrorChanged();
    void persistenceNoticeChanged();

private:
#ifdef QGC_UNITTEST_BUILD
    friend class VehicleRoleControllerTest;
#endif
    bool _writeBytes(const QString& path, const QByteArray& bytes, QString* error);
    bool _readBytes(const QString& path, QByteArray* bytes, QString* error);
    bool _renameFile(const QString& from, const QString& to);
    void _setPersistenceError(const QString& error);
    void _load();
    void _save();
    void _watchLinkConfiguration(LinkConfiguration* config);
    void _linkConfigurationRenamed(const QString& oldName, const QString& newName);
    int _indexForSysid(quint32 sysid) const;
    VehicleRoleLinkEntry* _linkAt(int index, int linkIndex) const;

    QmlObjectListModel* _roleEntries = nullptr;
    int _failbackHoldSeconds = 60;
    LinkPreferenceController* _linkPreference = nullptr;
    int _linkReturnStatusRevision = 0;
    QString _persistenceError;
    bool _persistenceReadOnly = false;
    bool _dirty = false;
    QString _persistenceNotice;
    QHash<const QObject*, QJsonObject> _rawObjects;
    QMap<int, QJsonValue> _extraRoles;
    QHash<const VehicleRoleEntry*, QMap<int, QJsonValue>> _extraLinks;
#ifdef QGC_UNITTEST_BUILD
    std::function<bool(const QString&, const QByteArray&, QString*)> _writeForTesting;
    std::function<bool(const QString&, QByteArray*, QString*)> _readForTesting;
    std::function<bool(const QString&, const QString&)> _renameForTesting;
#endif
};
