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
            progressDialog.failed = true
            progressDialog.close()
        }
    }

    NavigableMessageDialog {
        id: offerDialog
        property bool wanted: false
        standardButtons: Dialog.Yes | Dialog.No | Dialog.Help
        text: qsTr("%1 %2 is available. Do you want to install it now? The app closes, and Windows asks for your permission.")
                .arg(Qt.application.name).arg(Updater.version)
        helpText: qsTr("Click the Help button to see what is new.")
        helpUrl: Product.homepage + "/releases/tag/v" + Updater.version
        onHelpRequested: Qt.callLater(open)
        onAccepted: wanted = true
        // Not in onAccepted: closing takes the focus from a dialog that is already open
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
        standardButtons: Dialog.Cancel
        closePolicy: Popup.CloseOnEscape
        text: qsTr("Downloading %1 %2: %3%").arg(Qt.application.name).arg(Updater.version).arg(Updater.percent)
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
        standardButtons: Dialog.Ok
        text: streaming ?
                  qsTr("The update has to wait until nobody uses this computer from another one and all stream windows are closed. It will be offered again.") :
                  qsTr("The update could not be installed. It will be offered again.")
    }
}
