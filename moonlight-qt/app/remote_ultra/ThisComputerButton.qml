import QtQuick 2.15
import QtQuick.Controls 2.2

import Product 1.0
import SystemProperties 1.0

// Opens the settings page of the host on this computer. On macOS it also turns the host on and off.
NavigableToolButton {
    visible: Product.hostInstalled && SystemProperties.hasBrowser && stackView.currentItem instanceof PcView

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
        function onHostIsOff() {
            hostOffDialog.open()
        }
        function onHostIsOn() {
            hostOnDialog.open()
        }
        function onHostNeedsApproval() {
            hostApprovalDialog.open()
        }
        function onHostNotChanged() {
            hostNotChangedDialog.open()
        }
    }

    NavigableMessageDialog {
        id: hostFailedDialog
        standardButtons: Dialog.Ok
        text: qsTr("The settings page of this computer did not answer. If it uses another port, open the page from the host's tray menu.")
    }

    NavigableMessageDialog {
        id: hostOffDialog
        standardButtons: Dialog.Yes | Dialog.No
        text: qsTr("Let this computer be controlled? Devices that you paired with it before, also with %1, can connect right away; new ones must be paired first. It starts now and at every login, until you turn it off here.").arg("Sunshine")
        onAccepted: Product.turnHostOn()
    }

    NavigableMessageDialog {
        id: hostApprovalDialog
        standardButtons: Dialog.Yes | Dialog.No
        text: qsTr("This computer can't be controlled because its background item is turned off in Login Items. Open System Settings to allow it?")
        onAccepted: Product.openHostApproval()
    }

    NavigableMessageDialog {
        id: hostNotChangedDialog
        standardButtons: Dialog.Ok
        text: qsTr("macOS did not make the change. Check Login Items in System Settings.")
    }

    NavigableDialog {
        id: hostOnDialog
        onOpened: openPageButton.forceActiveFocus(Qt.TabFocus)

        Label {
            text: qsTr("Control of this computer is turned on.")
        }

        footer: DialogButtonBox {
            Button {
                DialogButtonBox.buttonRole: DialogButtonBox.DestructiveRole
                flat: true
                text: qsTr("Turn off")
                onClicked: {
                    hostOnDialog.close()
                    Product.turnHostOff()
                }

                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                Keys.onRightPressed: nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocus)
                Keys.onLeftPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.TabFocus)
            }
            Button {
                id: openPageButton
                DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
                flat: true
                text: qsTr("Settings")
                // Starts it too, if it was quit
                onClicked: Product.turnHostOn()

                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                Keys.onRightPressed: nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocus)
                Keys.onLeftPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.TabFocus)
            }
        }
    }
}
