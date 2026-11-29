import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGC
import QGroundControl
import QGroundControl.Controls
import QGroundControl.AnalyzeView

AnalyzePage {
    id:                 vehicleLinksPage
    objectName:         "vehicleLinksPage"
    pageComponent:      pageComponent
    pageDescription:    qsTr("Set up each vehicle and its radio links in one place. A vehicle is its MAVLink " +
                              "system ID (sysid), an ArduPilot type and an optional nickname; QGC reads the " +
                              "sysid from the vehicle itself, so adding it here only remembers which sysid is " +
                              "which vehicle for labels and tabs. Each vehicle can have several named links " +
                              "(e.g. \"RFD900x\", \"Microhard 2450\"). Pick an existing link configuration or " +
                              "create a new one, then connect or disconnect it here. Give every vehicle its own " +
                              "UDP port so the telemetry of two vehicles never shares a socket.")

    property var _controller:   VehicleRoleController
    property var _linkManager:  QGroundControl.linkManager
    property var _vehicles:     QGroundControl.multiVehicleManager.vehicles

    // Declared once at file scope (rather than per-row) so every nested Repeater delegate below
    // can reference the same "qgcPal" id - ids declared inside a delegate are local to that one
    // instance and are not visible from sibling rows or from the enclosing entry section.
    QGCPalette { id: qgcPal }

    // Recomputed whenever the link manager's configuration list changes (add/remove/rename), so
    // every row's picker stays in sync without each row re-scanning the list itself.
    property var _linkConfigNames: {
        const names = []
        const configs = _linkManager.linkConfigurations
        for (let i = 0; i < configs.count; i++) {
            if (!configs.get(i).dynamic) {
                names.push(configs.get(i).name)
            }
        }
        return names
    }

    // Connected vehicles whose sysid has no saved entry yet, each with the type detected from its
    // own MAV_TYPE. Re-evaluated when a vehicle connects or goes away and when entries are added or
    // removed; an entry's sysid never changes, so those are the only inputs.
    property var _vehiclesToSetUp: {
        const saved = {}
        for (let i = 0; i < _controller.roleEntries.count; i++) {
            saved[_controller.roleEntries.get(i).sysid] = true
        }
        const result = []
        for (let i = 0; i < _vehicles.count; i++) {
            const vehicle = _vehicles.get(i)
            if (vehicle && !saved[vehicle.id]) {
                result.push({ sysid: vehicle.id, suggestedRole: _controller.suggestedRole(vehicle) })
            }
        }
        return result
    }

    readonly property string _unlinkedChoice:  qsTr("(unlinked)")
    readonly property string _createNewChoice: qsTr("Create New Link…")
    readonly property string _pickTypeText:    qsTr("Pick a type…")

    function _configCount(name) {
        if (!name) {
            return 0
        }
        const configs = _linkManager.linkConfigurations
        let count = 0
        for (let i = 0; i < configs.count; i++) {
            if (configs.get(i).name === name) {
                count++
            }
        }
        return count
    }

    function _configForName(name) {
        if (_configCount(name) !== 1) {
            return null
        }
        const configs = _linkManager.linkConfigurations
        for (let i = 0; i < configs.count; i++) {
            if (configs.get(i).name === name) {
                return configs.get(i)
            }
        }
        return null
    }

    function _vehiclesUsingLink(name) {
        const result = []
        for (let i = 0; i < _vehicles.count; i++) {
            const vehicle = _vehicles.get(i)
            if (vehicle && vehicle.vehicleLinkManager && vehicle.vehicleLinkManager.linkNames.indexOf(name) >= 0) {
                const label = _controller.nameForSysid(vehicle.id)
                result.push(label ? label + " (" + vehicle.id + ")" : qsTr("Vehicle %1").arg(vehicle.id))
            }
        }
        return result
    }

    function _vehicleForSysid(sysid) {
        for (let i = 0; i < _vehicles.count; i++) {
            const vehicle = _vehicles.get(i)
            if (vehicle && vehicle.id === sysid) {
                return vehicle
            }
        }
        return null
    }

    function _openCreateLinkDialog(entryIndex, linkIndex, entryLabel, linkLabel) {
        const suggestedName = (entryLabel + " " + linkLabel).trim()
        const editingConfig = _linkManager.createConfiguration(
                    ScreenTools.isSerialAvailable ? LinkConfiguration.TypeSerial : LinkConfiguration.TypeUdp,
                    suggestedName)
        newLinkDialogFactory.open({ entryIndex: entryIndex, linkIndex: linkIndex, editingConfig: editingConfig })
    }

    Component {
        id: pageComponent

        QGCFlickable {
            objectName:         "vehicleLinksFlickable"
            width:              vehicleLinksPage.availableWidth
            height:             vehicleLinksPage.availableHeight
            contentWidth:       width
            contentHeight:      pageColumn.height + ScreenTools.defaultFontPixelHeight
            flickableDirection: Flickable.VerticalFlick

            ColumnLayout {
                id:         pageColumn
                width:      parent.width
                spacing:    ScreenTools.defaultFontPixelHeight

                QGCLabel {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: qgcPal.warningText
                    text: _controller.persistenceError
                    visible: text !== ""
                }

                QGCLabel {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: qgcPal.warningText
                    text: _controller.persistenceNotice
                    visible: text !== ""
                }

                RowLayout {
                    spacing: ScreenTools.defaultFontPixelWidth

                    QGCLabel { text: qsTr("Wait before returning (seconds):") }

                    QGCTextField {
                        objectName:             "failbackHoldSeconds"
                        Layout.preferredWidth:  ScreenTools.defaultFontPixelWidth * 6
                        text:                   _controller.failbackHoldSeconds.toString()
                        inputMethodHints:       Qt.ImhDigitsOnly
                        validator:              IntValidator { bottom: 5; top: 300 }
                        onEditingFinished: {
                            if (acceptableInput) {
                                _controller.failbackHoldSeconds = Number(text)
                            }
                            text = Qt.binding(function() { return _controller.failbackHoldSeconds.toString() })
                        }
                    }
                }

                QGCLabel {
                    objectName:         "noVehiclesConnectedHint"
                    Layout.fillWidth:   true
                    wrapMode:           Text.WordWrap
                    visible:            _vehicles.count === 0
                    text:               qsTr("No vehicles connected.")
                }

                // One-click add for vehicles that are already talking to QGC but not remembered yet.
                ColumnLayout {
                    objectName:         "vehiclesToSetUp"
                    Layout.fillWidth:   true
                    spacing:            ScreenTools.defaultFontPixelHeight / 2
                    visible:            _vehiclesToSetUp.length > 0

                    QGCLabel {
                        font.bold:  true
                        text:       qsTr("Connected vehicles not set up yet")
                    }

                    Repeater {
                        model: _vehiclesToSetUp

                        RowLayout {
                            id:                 setUpRow
                            required property var modelData
                            objectName:         "setUpRow_" + modelData.sysid
                            Layout.fillWidth:   true
                            Layout.leftMargin:  ScreenTools.defaultFontPixelWidth * 2
                            spacing:            ScreenTools.defaultFontPixelWidth

                            QGCLabel {
                                Layout.preferredWidth:  ScreenTools.defaultFontPixelWidth * 10
                                text:                   qsTr("sysid %1").arg(setUpRow.modelData.sysid)
                            }

                            QGCComboBox {
                                id:             setUpRoleCombo
                                objectName:     "setUpRole_" + setUpRow.modelData.sysid
                                model:          _controller.availableRoles
                                currentIndex:   _controller.availableRoles.indexOf(setUpRow.modelData.suggestedRole)
                                displayText:    currentIndex === -1 ? vehicleLinksPage._pickTypeText : currentText
                            }

                            QGCTextField {
                                id:                     setUpNameField
                                objectName:             "setUpNickname_" + setUpRow.modelData.sysid
                                readonly property bool taken: _controller.isNicknameTaken(text, setUpRow.modelData.sysid)
                                Layout.preferredWidth:  ScreenTools.defaultFontPixelWidth * 20
                                placeholderText:        qsTr("Nickname (optional)")
                            }

                            QGCButton {
                                objectName: "setUpAdd_" + setUpRow.modelData.sysid
                                text:       qsTr("Add Vehicle")
                                enabled:    setUpRoleCombo.currentIndex >= 0 && !setUpNameField.taken
                                onClicked:  _controller.addEntryIfNew(setUpRow.modelData.sysid, setUpRoleCombo.currentText,
                                                                      setUpNameField.text, 0)
                            }

                            QGCLabel {
                                visible:    setUpNameField.taken
                                color:      QGroundControl.globalPalette.errorText
                                text:       qsTr("Nickname already used by another vehicle")
                            }
                        }
                    }
                }

                QGCLabel {
                    objectName:         "noVehiclesSetUpHint"
                    Layout.fillWidth:   true
                    wrapMode:           Text.WordWrap
                    visible:            _controller.roleEntries.count === 0
                    text:               qsTr("No vehicles set up yet. Add each vehicle below, then give it a link.")
                }

                Repeater {
                    model: _controller.roleEntries

                    ColumnLayout {
                        id:                 entrySection
                        objectName:         "vehicleCard_" + _entry.sysid
                        Layout.fillWidth:   true
                        spacing:            ScreenTools.defaultFontPixelHeight / 2

                        property int  _entryIndex: index
                        property var  _entry:      object
                        readonly property var _vehicle: vehicleLinksPage._vehicleForSysid(_entry.sysid)
                        readonly property var _vehicleLinks: _vehicle ? _vehicle.vehicleLinkManager : null
                        property var _linkState: ({ names: [], statuses: [], primary: "" })

                        function _refreshLinkState() {
                            _linkState = _vehicleLinks
                                ? { names: _vehicleLinks.linkNames, statuses: _vehicleLinks.linkStatuses,
                                    primary: _vehicleLinks.primaryLinkName }
                                : { names: [], statuses: [], primary: "" }
                        }

                        on_VehicleLinksChanged: Qt.callLater(_refreshLinkState)

                        Rectangle {
                            Layout.fillWidth:   true
                            height:             1
                            color:              qgcPal.colorGrey
                            opacity:            0.5
                        }

                        RowLayout {
                            Layout.fillWidth:   true
                            spacing:            ScreenTools.defaultFontPixelWidth

                            QGCLabel {
                                font.bold:  true
                                text:       qsTr("sysid %1").arg(_entry.sysid)
                            }

                            QGCComboBox {
                                objectName:     "vehicleRole_" + _entry.sysid
                                model:          _controller.availableRoles
                                currentIndex:   _controller.availableRoles.indexOf(_entry.role)
                                displayText:    currentIndex === -1 ? vehicleLinksPage._pickTypeText : currentText
                                onActivated:    (index) => _controller.setRole(_entryIndex, model[index])
                            }

                            QGCTextField {
                                id:                     entryNameField
                                objectName:             "vehicleNickname_" + _entry.sysid
                                readonly property bool taken: _controller.isNicknameTaken(text, _entry.sysid)
                                Layout.preferredWidth:  ScreenTools.defaultFontPixelWidth * 20
                                text:                   _entry.name
                                placeholderText:        qsTr("Nickname (optional)")
                                onEditingFinished:      { if (!taken) { _controller.setName(_entryIndex, text) } }
                            }

                            QGCLabel {
                                objectName: "vehicleConnection_" + _entry.sysid
                                color:      !_vehicle ? qgcPal.colorGrey :
                                                (_vehicleLinks && _vehicleLinks.communicationLost ? qgcPal.warningText : qgcPal.colorGreen)
                                text:       !_vehicle ? qsTr("Vehicle not connected") :
                                                (_vehicleLinks && _vehicleLinks.communicationLost ? qsTr("Communication lost") : qsTr("Vehicle connected"))
                            }

                            Item { Layout.fillWidth: true }

                            QGCButton {
                                objectName: "vehicleRemove_" + _entry.sysid
                                text:       qsTr("Remove Vehicle")
                                onClicked:  _controller.removeEntry(_entryIndex)
                            }
                        }

                        QGCLabel {
                            Layout.fillWidth:   true
                            wrapMode:           Text.WordWrap
                            visible:            entryNameField.taken
                            color:              QGroundControl.globalPalette.errorText
                            text:               qsTr("Nickname already used by another vehicle")
                        }

                        ColumnLayout {
                            Layout.fillWidth:   true
                            Layout.leftMargin:  ScreenTools.defaultFontPixelWidth * 2

                            Repeater {
                                model: _entry.links

                                RowLayout {
                                    Layout.fillWidth:   true
                                    spacing:            ScreenTools.defaultFontPixelWidth

                                    property int  _linkIndex:      index
                                    property var  _linkObject:     object
                                    property var  _resolvedConfig: vehicleLinksPage._configForName(
                                                                        _linkObject.linkConfigName)
                                    property bool _ambiguous: vehicleLinksPage._configCount(_linkObject.linkConfigName) > 1 ||
                                                              entrySection._linkState.names.filter(
                                                                  name => name === _linkObject.linkConfigName).length > 1
                                    property bool _linkActive:     linkState.state !== VehicleLinkState.Disconnected
                                    readonly property int _attachedIndex: entrySection._linkState.names.indexOf(
                                                                              _linkObject.linkConfigName)

                                    VehicleLinkState {
                                        id: linkState
                                        configuration: _resolvedConfig
                                    }

                                    QGCLabel {
                                        Layout.preferredWidth:  ScreenTools.defaultFontPixelWidth * 16
                                        text:                   _linkObject.label
                                    }

                                    QGCComboBox {
                                        Layout.preferredWidth:  ScreenTools.defaultFontPixelWidth * 26
                                        model:                  [vehicleLinksPage._unlinkedChoice].concat(
                                                                     vehicleLinksPage._linkConfigNames).concat(
                                                                     [vehicleLinksPage._createNewChoice])
                                        currentIndex: {
                                            const configIndex = vehicleLinksPage._linkConfigNames.indexOf(
                                                                     _linkObject.linkConfigName)
                                            return configIndex >= 0 ? configIndex + 1 : 0
                                        }
                                        onActivated: (idx) => {
                                            const choice = model[idx]
                                            if (choice === vehicleLinksPage._createNewChoice) {
                                                vehicleLinksPage._openCreateLinkDialog(
                                                            _entryIndex, _linkIndex, _entry.role, _linkObject.label)
                                            } else if (choice === vehicleLinksPage._unlinkedChoice) {
                                                _controller.setLinkConfigName(_entryIndex, _linkIndex, "")
                                            } else {
                                                _controller.setLinkConfigName(_entryIndex, _linkIndex, choice)
                                            }
                                        }
                                    }

                                    QGCLabel {
                                        objectName:             "vehicleLinkStatus_" + _entry.sysid + "_" + _linkIndex
                                        Layout.preferredWidth:  ScreenTools.defaultFontPixelWidth * 12
                                        color:                  _ambiguous ? qgcPal.colorGrey :
                                                                    (linkState.state === VehicleLinkState.Connected ? qgcPal.colorGreen :
                                                                     linkState.state === VehicleLinkState.Connecting || linkState.state === VehicleLinkState.Retrying ? qgcPal.warningText : qgcPal.colorGrey)
                                        text:                   _ambiguous ? qsTr("Ambiguous name") :
                                                                    (linkState.state === VehicleLinkState.Connected ? qsTr("Connected") :
                                                                     linkState.state === VehicleLinkState.Connecting ? qsTr("Connecting…") :
                                                                     linkState.state === VehicleLinkState.Retrying ? qsTr("Retrying…") : qsTr("Disconnected"))
                                    }

                                    QGCButton {
                                        objectName: "vehicleLinkAction_" + _entry.sysid + "_" + _linkIndex
                                        text:       _linkActive ? qsTr("Disconnect link") : qsTr("Connect")
                                        enabled:    _resolvedConfig !== null && !_ambiguous
                                        onClicked: {
                                            if (_linkActive) {
                                                const vehicles = vehicleLinksPage._vehiclesUsingLink(_linkObject.linkConfigName)
                                                if (vehicles.length > 1) {
                                                    const config = _resolvedConfig
                                                    QGroundControl.showMessageDialog(vehicleLinksPage, qsTr("Disconnect link"),
                                                        qsTr("Disconnect this link for %1?").arg(vehicles.join(", ")),
                                                        Dialog.Ok | Dialog.Cancel,
                                                        function() { _linkManager.disconnectLinkConfiguration(config) })
                                                } else {
                                                    _linkManager.disconnectLinkConfiguration(_resolvedConfig)
                                                }
                                            } else {
                                                _linkManager.createConnectedLink(_resolvedConfig)
                                            }
                                        }
                                    }

                                    QGCCheckBox {
                                        objectName: "vehiclePreferLink_" + _entry.sysid + "_" + _linkIndex
                                        text:       qsTr("Preferred")
                                        checked:    _linkObject.preferred
                                        enabled:    _linkObject.linkConfigName !== ""
                                        onClicked:  _controller.setLinkPreferred(_entryIndex, _linkIndex, checked)
                                    }

                                    ColumnLayout {
                                        QGCLabel {
                                            objectName: "vehicleLinkNotAttached_" + _entry.sysid + "_" + _linkIndex
                                            text:       qsTr("Not connected to this vehicle")
                                            color:      qgcPal.warningText
                                            visible:    !_ambiguous && _linkObject.preferred && _vehicle !== null && _attachedIndex < 0
                                        }

                                        QGCLabel {
                                            objectName: "vehicleLinkPrimary_" + _entry.sysid + "_" + _linkIndex
                                            text:       qsTr("Primary")
                                            color:      qgcPal.colorGreen
                                            visible:    !_ambiguous && _attachedIndex >= 0 &&
                                                        entrySection._linkState.primary === _linkObject.linkConfigName
                                        }

                                        QGCLabel {
                                            objectName: "vehicleLinkLost_" + _entry.sysid + "_" + _linkIndex
                                            text:       qsTr("Comm lost")
                                            color:      qgcPal.warningText
                                            visible:    !_ambiguous && _attachedIndex >= 0 &&
                                                        _attachedIndex < entrySection._linkState.statuses.length &&
                                                        entrySection._linkState.statuses[_attachedIndex] !== ""
                                        }
                                    }

                                    QGCButton {
                                        objectName: "vehicleRemoveLink_" + _entry.sysid + "_" + _linkIndex
                                        text:       qsTr("Remove")
                                        onClicked:  _controller.removeLink(_entryIndex, _linkIndex)
                                    }
                                }
                            }

                            QGCLabel {
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                text: qsTr("The preferred link always wins once it has been steady for the wait " +
                                           "set at the top of this page (60 seconds by default). A link that drops " +
                                           "again soon after a return makes the next wait longer. Picking another " +
                                           "link by hand does not stick, even during an outage. Nothing happens " +
                                           "until a link is ticked Preferred.")
                            }

                            QGCLabel {
                                objectName: "vehicleReturnStatus_" + _entry.sysid
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                text: {
                                    _controller.linkReturnStatusRevision
                                    return _controller.linkReturnStatus(_entry.sysid)
                                }
                                visible: _entry.links.count >= 2 && text !== ""
                            }

                            RowLayout {
                                spacing: ScreenTools.defaultFontPixelWidth

                                QGCTextField {
                                    id:                     newLinkLabelField
                                    objectName:             "vehicleNewLinkName_" + _entry.sysid
                                    Layout.preferredWidth:  ScreenTools.defaultFontPixelWidth * 20
                                    placeholderText:        qsTr("New link name (e.g. RFD900x)")
                                }

                                QGCButton {
                                    objectName: "vehicleAddLink_" + _entry.sysid
                                    text:       qsTr("Add Link")
                                    enabled:    newLinkLabelField.text !== ""
                                    onClicked: {
                                        _controller.addLink(_entryIndex, newLinkLabelField.text, "")
                                        newLinkLabelField.text = ""
                                    }
                                }
                            }
                        }

                        Connections {
                            target: entrySection._vehicleLinks

                            // Stock signals before erasing a removed link; read all three values afterward.
                            function onLinkNamesChanged() { Qt.callLater(entrySection._refreshLinkState) }
                            function onLinkStatusesChanged() { Qt.callLater(entrySection._refreshLinkState) }
                            function onPrimaryLinkChanged() { Qt.callLater(entrySection._refreshLinkState) }
                        }

                        Connections {
                            target: _controller
                            function onLinkConfigurationRenamed() { Qt.callLater(entrySection._refreshLinkState) }
                        }

                        Component.onCompleted: Qt.callLater(_refreshLinkState)
                    }
                }

                Rectangle {
                    Layout.fillWidth:   true
                    height:             1
                    color:              qgcPal.colorGrey
                            opacity:            0.5
                }

                // For vehicles that are not connected yet, e.g. one that has not been built or powered up.
                RowLayout {
                    Layout.fillWidth:   true
                    spacing:            ScreenTools.defaultFontPixelWidth

                    QGCLabel { text: qsTr("Add a vehicle:") }

                    QGCTextField {
                        id:                     newSysidField
                        objectName:             "newVehicleSysid"
                        Layout.preferredWidth:  ScreenTools.defaultFontPixelWidth * 12
                        placeholderText:        qsTr("sysid")
                        validator: DoubleValidator {
                            bottom: 1
                            top: 4294967295
                            decimals: 0
                            notation: DoubleValidator.StandardNotation
                            locale: "C"
                        }
                        readonly property real sysid: Number(text)
                        readonly property bool taken: {
                            _controller.roleEntries.count
                            return validSysid && _controller.hasEntry(sysid)
                        }
                        readonly property bool validSysid: acceptableInput && Number.isInteger(sysid)
                                                          && sysid >= 1 && sysid <= 4294967295
                    }

                    QGCComboBox {
                        id:         newRoleCombo
                        objectName: "newVehicleRole"
                        model:      _controller.availableRoles
                    }

                    QGCTextField {
                        id:                     newNameField
                        objectName:             "newVehicleNickname"
                        readonly property bool taken: _controller.isNicknameTaken(
                                                          text, newSysidField.validSysid ? newSysidField.sysid : 0)
                        Layout.preferredWidth:  ScreenTools.defaultFontPixelWidth * 20
                        placeholderText:        qsTr("Nickname (optional)")
                    }

                    QGCButton {
                        objectName: "newVehicleAdd"
                        text:       qsTr("Add Vehicle")
                        enabled:    newSysidField.validSysid && !newSysidField.taken && !newNameField.taken
                        onClicked: {
                            if (_controller.addEntryIfNew(newSysidField.sysid, newRoleCombo.currentText,
                                                          newNameField.text, 0)) {
                                newSysidField.text = ""
                                newNameField.text = ""
                            }
                        }
                    }

                    QGCLabel {
                        objectName: "newVehicleSysidTaken"
                        visible:    newSysidField.taken
                        color:      QGroundControl.globalPalette.errorText
                        text:       qsTr("System ID already configured")
                    }

                    QGCLabel {
                        visible:    newNameField.taken
                        color:      QGroundControl.globalPalette.errorText
                        text:       qsTr("Nickname already used by another vehicle")
                    }
                }
            }
        }
    }

    QGCPopupDialogFactory {
        id: newLinkDialogFactory

        dialogComponent: newLinkDialogComponent
    }

    Component {
        id: newLinkDialogComponent

        QGCPopupDialog {
            id:                     linkDialog
            title:                  qsTr("New Link Configuration")
            buttons:                Dialog.Save | Dialog.Cancel
            acceptButtonEnabled:    nameField.text !== "" && nameValid && linkSettingsLoader.status === Loader.Ready

            property int entryIndex
            property int linkIndex
            property var editingConfig
            readonly property bool nameValid: {
                const configs = _linkManager.linkConfigurations
                // Track renames as well as changes to the configuration list.
                for (let i = 0; i < configs.count; i++) {
                    configs.get(i).name
                }
                return _linkManager.isConfigurationNameValid(nameField.text, null)
            }

            onAccepted: {
                if (!editingConfig || !linkSettingsLoader.item) {
                    preventClose = true
                    return
                }
                linkSettingsLoader.item.saveSettings()
                editingConfig.name = nameField.text
                editingConfig.dynamic = false
                const name = editingConfig.name
                if (_linkManager.endCreateConfiguration(editingConfig)) {
                    linkSettingsLoader.active = false
                    editingConfig = null
                    _controller.setLinkConfigName(entryIndex, linkIndex, name)
                } else {
                    preventClose = true
                }
            }

            onRejected: {
                const config = editingConfig
                linkSettingsLoader.active = false
                editingConfig = null
                Qt.callLater(function() { QGroundControl.linkManager.cancelConfigurationEditing(config) })
            }

            ColumnLayout {
                spacing: ScreenTools.defaultFontPixelHeight / 2

                RowLayout {
                    Layout.fillWidth:   true
                    spacing:            ScreenTools.defaultFontPixelWidth

                    QGCLabel { text: qsTr("Name") }
                    QGCTextField {
                        id:                 nameField
                        objectName:         "customLinkName"
                        property var dialog: linkDialog
                        Layout.fillWidth:   true
                        text:               editingConfig ? editingConfig.name : ""
                        placeholderText:    qsTr("Enter name")
                    }
                }

                QGCLabel {
                    objectName: "customLinkNameTaken"
                    visible: nameField.text !== "" && !nameValid
                    color: QGroundControl.globalPalette.errorText
                    text: qsTr("Name already in use")
                }

                QGCCheckBoxSlider {
                    Layout.fillWidth:   true
                    text:               qsTr("Automatically Connect on Start")
                    checked:            editingConfig ? editingConfig.autoConnect : false
                    onCheckedChanged:   { if (editingConfig) editingConfig.autoConnect = checked }
                }

                LabelledComboBox {
                    objectName:             "customLinkType"
                    label:                  qsTr("Type")
                    model:                  QGroundControl.linkManager.linkTypeStrings
                    Component.onCompleted:  comboBox.currentIndex = editingConfig.linkType

                    onActivated: (index) => {
                        if (index !== editingConfig.linkType) {
                            const previousConfig = editingConfig
                            linkSettingsLoader.active = false
                            editingConfig = QGroundControl.linkManager.createConfiguration(index, nameField.text)
                            linkSettingsLoader.active = true
                            Qt.callLater(function() { QGroundControl.linkManager.cancelConfigurationEditing(previousConfig) })
                        }
                    }
                }

                Loader {
                    id:             linkSettingsLoader
                    objectName:     "customLinkSettingsLoader"
                    source:         editingConfig && editingConfig.settingsURL ?
                                        "qrc:/qml/QGroundControl/AppSettings/" + editingConfig.settingsURL : ""
                    // Let deactivation clear a completed item's bindings before editingConfig changes.
                    asynchronous:   false

                    property var subEditConfig:         editingConfig
                    property int _firstColumnWidth:     ScreenTools.defaultFontPixelWidth * 12
                    property int _secondColumnWidth:    ScreenTools.defaultFontPixelWidth * 30
                    property int _rowSpacing:           ScreenTools.defaultFontPixelHeight / 2
                    property int _colSpacing:           ScreenTools.defaultFontPixelWidth / 2

                    onStatusChanged: {
                        if (status === Loader.Error) {
                            console.warn("Failed to load link settings page:", source)
                        }
                    }
                }
            }
        }
    }
}
