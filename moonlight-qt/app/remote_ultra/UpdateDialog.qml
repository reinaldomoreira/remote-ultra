import QtQuick 2.15
import QtQuick.Controls 2.5

import Product 1.0
import Updater 1.0

// Offers a newer version in the list of computers: a stream window has none
Item {
    Timer {
        // Also whenever the user comes back to the list. Updater knows whether a day has passed
        running: Updater.available && window.visible && stackView.currentItem instanceof PcView
        interval: 60 * 60 * 1000
        repeat: true
        triggeredOnStart: true
        onTriggered: Updater.check()
    }

    Connections {
        target: Updater
        function onFound() {
            if (window.visible && stackView.currentItem instanceof PcView) {
                offerDialog.open()
            }
        }
        function onStarted() {
            Qt.quit()
        }
        function onFailed(controlled) {
            progressDialog.close()
            failedDialog.controlled = controlled
            failedDialog.open()
        }
    }

    NavigableMessageDialog {
        id: offerDialog
        standardButtons: Dialog.Yes | Dialog.No | Dialog.Help
        text: qsTr("%1 %2 is available. Do you want to install it now? This closes the app and its stream windows.")
                .arg(Qt.application.name).arg(Updater.version)
        helpText: qsTr("Click the Help button to see what is new.")
        helpUrl: Product.homepage + "/releases/tag/v" + Updater.version
        onHelpRequested: Qt.callLater(open)
        onAccepted: {
            progressDialog.open()
            Updater.install()
        }
    }

    NavigableMessageDialog {
        id: progressDialog
        showSpinner: true
        standardButtons: Dialog.Cancel
        closePolicy: Popup.CloseOnEscape
        text: qsTr("Downloading %1 %2: %3%").arg(Qt.application.name).arg(Updater.version).arg(Updater.percent)
        onRejected: Updater.cancel()
    }

    NavigableMessageDialog {
        id: failedDialog
        property bool controlled: false
        standardButtons: Dialog.Ok
        text: controlled ?
                  qsTr("Somebody is using this computer from another one, so the update has to wait. It will be offered again.") :
                  qsTr("The update could not be installed. It will be offered again.")
    }
}
