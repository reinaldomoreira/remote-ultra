import QtQuick 2.15
import QtQuick.Controls 2.5

import Product 1.0
import Updater 1.0

// Offers a newer version in the list of computers: a stream window has none
Item {
    // Found while the user was elsewhere: offered when they come back
    property bool pending: false

    Timer {
        id: timer
        // Also whenever the user comes back to the list. Updater knows whether a day has passed
        running: Updater.available && window.visible && stackView.currentItem instanceof PcView && !offerDialog.visible
        interval: 60 * 60 * 1000
        repeat: true
        triggeredOnStart: true
        onTriggered: {
            if (pending) {
                pending = false
                offerDialog.open()
            }
            else {
                Updater.check()
            }
        }
    }

    Connections {
        target: Updater
        function onFound() {
            pending = true
            if (timer.running) {
                timer.restart()
            }
        }
        function onStarted() {
            Qt.quit()
        }
        function onFailed(streaming) {
            failedDialog.streaming = streaming
            failedDialog.problem = Updater.problem
            if (!progressDialog.visible) {
                failedDialog.open() // of the update before this start
                return
            }
            progressDialog.failed = true
            progressDialog.close()
        }
    }

    NavigableMessageDialog {
        id: offerDialog
        property bool wanted: false
        property bool resetsPermissions: false
        readonly property string question: !Updater.canInstall ?
                qsTr("%1 %2 is available, but this copy can't update itself. Download the new version and put it in the place of this one.") :
            Qt.platform.os !== "osx" ?
                qsTr("%1 %2 is available. Do you want to install it now? The app closes, and Windows asks for your permission.") :
                qsTr("%1 %2 is available. Do you want to install it now? The app closes and opens again.")
        standardButtons: Updater.canInstall ? Dialog.Yes | Dialog.No | Dialog.Help : Dialog.Ok | Dialog.Help
        text: question.arg(Qt.application.name).arg(Updater.version) + (resetsPermissions ? "\n\n" +
                // The host records the screen in the name of the app around it, but controls the Mac in its own
                qsTr("macOS then forgets that this computer may be controlled. In its Privacy & Security settings, remove %1 from Screen Recording and %2 from Accessibility, then allow both there again. Until then, nobody can see or control this computer.")
                    .arg(Qt.application.name).arg(Qt.application.name + " Host") : "")
        helpText: Updater.canInstall ? qsTr("Click the Help button to see what is new.") :
                                       qsTr("Click the Help button to see what is new and download it.")
        helpUrl: Product.homepage + "/releases/tag/v" + Updater.version
        onHelpRequested: Qt.callLater(open)
        onAboutToShow: resetsPermissions = Updater.resetsHostPermissions() // also when the user replaces the app
        onAccepted: wanted = Updater.canInstall
        // Not in onAccepted: the two would be on screen together while this one fades out
        onClosed: {
            if (wanted) {
                wanted = false
                progressDialog.open()
                Updater.install()
            }
        }
    }

    NavigableMessageDialog {
        id: progressDialog
        property bool failed: false
        showSpinner: true
        // On macOS the last part takes a while, and nothing would stop it
        readonly property bool downloading: Qt.platform.os !== "osx" || Updater.percent < 100
        standardButtons: downloading ? Dialog.Cancel : Dialog.NoButton
        closePolicy: downloading ? Popup.CloseOnEscape : Popup.NoAutoClose
        text: downloading ?
                  qsTr("Downloading %1 %2: %3%").arg(Qt.application.name).arg(Updater.version).arg(Updater.percent) :
                  qsTr("Installing %1 %2").arg(Qt.application.name).arg(Updater.version)
        onRejected: Updater.cancel()
        onClosed: {
            if (failed) {
                failed = false
                failedDialog.open()
            }
        }
    }

    NavigableMessageDialog {
        id: failedDialog
        property bool streaming: false
        property string problem: ""
        standardButtons: problem ? Dialog.Ok | Dialog.Help : Dialog.Ok
        helpUrl: offerDialog.helpUrl
        text: problem ? problem : streaming ?
                  qsTr("The update has to wait until nobody uses this computer from another one and all stream windows are closed. It will be offered again.") :
                  qsTr("The update could not be installed. It will be offered again.")
    }
}
