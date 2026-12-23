import QtQuick 2.15
import QtQuick.Controls 2.2

import Product 1.0
import SystemProperties 1.0

// Opens the settings page of the host on this computer
NavigableToolButton {
    visible: Product.hostInstalled && SystemProperties.hasBrowser && stackView.currentItem instanceof PcView
    enabled: !Product.openingHost

    iconSource: "qrc:/res/desktop_windows-48px.svg"

    Accessible.name: ToolTip.text
    ToolTip.delay: 1000
    ToolTip.timeout: 3000
    ToolTip.visible: hovered
    ToolTip.text: qsTr("This computer")

    onClicked: Product.openHost()

    Keys.onDownPressed: {
        stackView.currentItem.forceActiveFocus(Qt.TabFocus)
    }

    Connections {
        target: Product
        function onHostFailed() {
            hostFailedDialog.open()
        }
    }

    NavigableMessageDialog {
        id: hostFailedDialog
        standardButtons: Dialog.Ok
        text: qsTr("The settings page of this computer did not answer. If it uses another port, open the page from the host's tray menu.")
    }
}
