import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.AnalyzeView

AnalyzePage {
    id:                 exclusionZoneReviewPage
    pageComponent:      pageComponent
    pageDescription:    qsTr("Import perception-derived hazard polygons, review and approve them, " +
                              "then push the approved zones as exclusion fence polygons to a vehicle. " +
                              "Nothing is pushed without an explicit confirmation.")

    property var    _controller:      ExclusionZoneController
    property var    _targetVehicle:   _controller.targetVehicle

    property string _pushResult: ""

    KMLOrSHPFileDialog {
        id: importDialog
        onAcceptedForLoad: (file) => {
            exclusionZoneReviewPage._controller.importFromFile(file)
            close()
        }
    }

    QGCPopupDialogFactory {
        id: pushConfirmDialogFactory
        dialogComponent: pushConfirmDialogComponent
    }

    Component {
        id: pushConfirmDialogComponent

        QGCPopupDialog {
            title:                  qsTr("Push Exclusion Zones")
            buttons:                Dialog.Cancel | Dialog.Ok
            acceptButtonEnabled:    true

            onAccepted: _controller.pushApproved()

            ColumnLayout {
                spacing: ScreenTools.defaultDialogControlSpacing

                QGCLabel {
                    Layout.preferredWidth: ScreenTools.defaultFontPixelWidth * 40
                    wrapMode:               Text.WordWrap
                    text: qsTr("Push %1 approved exclusion zone(s) to Vehicle %2's geofence? This cannot be undone automatically.")
                              .arg(_controller.approvedCount)
                              .arg(_targetVehicle ? _targetVehicle.id : "?")
                }
            }
        }
    }

    Connections {
        target: _controller
        function onPushFinished(success, message) {
            exclusionZoneReviewPage._pushResult = success ? qsTr("Push succeeded.") + "\n" + message
                                                           : qsTr("Push failed: %1").arg(message)
        }
    }

    Component {
        id: pageComponent

        ColumnLayout {
            spacing: ScreenTools.defaultFontPixelHeight

            RowLayout {
                spacing: ScreenTools.defaultFontPixelWidth

                QGCButton {
                    objectName: "importZonesButton"
                    text:       qsTr("Import Zones from File…")
                    onClicked:  importDialog.openForLoad()
                }

                TextEdit {
                    objectName:             "importErrorLabel"
                    Layout.fillWidth:       true
                    visible:                text.length > 0
                    color:                  importErrorPalette.colorRed
                    text:                   _controller.importError
                    readOnly:               true
                    selectByMouse:          true
                    wrapMode:               TextEdit.Wrap
                    font.pointSize:         ScreenTools.defaultFontPointSize
                    font.family:            ScreenTools.normalFontFamily

                    QGCPalette { id: importErrorPalette; colorGroupEnabled: parent.enabled }
                }

                QGCLabel {
                    objectName:             "importSummaryLabel"
                    Layout.fillWidth:       true
                    visible:                text.length > 0
                    text:                   _controller.importSummary
                    wrapMode:               Text.WordWrap
                }
            }

            QGCLabel {
                text:       qsTr("Target vehicle:")
                visible:    QGroundControl.multiVehicleManager.vehicles.count > 0
            }

            RowLayout {
                spacing: ScreenTools.defaultFontPixelWidth
                visible: QGroundControl.multiVehicleManager.vehicles.count > 0

                Repeater {
                    model: QGroundControl.multiVehicleManager.vehicles

                    QGCRadioButton {
                        text:       qsTr("Vehicle %1").arg(object.id)
                        checked:    _targetVehicle === object
                        onClicked:  _controller.targetVehicle = object
                    }
                }
            }

            QGCLabel {
                visible:    QGroundControl.multiVehicleManager.vehicles.count === 0
                text:       qsTr("No vehicles connected.")
            }

            QGCLabel {
                text:       qsTr("Staged zones (%1 approved of %2):").arg(_controller.approvedCount).arg(_controller.stagedZones.count)
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 0

                Repeater {
                    model: _controller.stagedZones

                    RowLayout {
                        Layout.fillWidth: true

                        QGCCheckBox {
                            checked:    object.approved
                            onClicked:  _controller.setApproved(index, checked)
                        }

                        QGCLabel {
                            Layout.fillWidth:   true
                            text:               qsTr("Exclusion zone %1 — %2 vertices").arg(index + 1).arg(object.polygon.path.length)
                        }
                    }
                }
            }

            QGCButton {
                text:       qsTr("Push Approved Zones…")
                enabled:    _controller.approvedCount > 0 && _targetVehicle !== null
                onClicked:  pushConfirmDialogFactory.open()
            }

            QGCLabel {
                objectName: "pushResultLabel"
                text:       exclusionZoneReviewPage._pushResult
                visible:    text.length > 0
                wrapMode:   Text.WordWrap
                Layout.preferredWidth: ScreenTools.defaultFontPixelWidth * 40
            }
        }
    }
}
