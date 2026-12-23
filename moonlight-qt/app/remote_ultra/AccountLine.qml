import QtQuick 2.15
import QtQuick.Controls 2.2

import Account 1.0

// In the list of computers while it is empty
Button {
    objectName: "accountLine"
    anchors.centerIn: parent
    anchors.verticalCenterOffset: 80
    visible: Account.available && pcGrid.count === 0
    focus: visible
    flat: true
    font.pointSize: 14
    text: Account.state === "none" ? qsTr("Or use an account, and your computers appear here") : qsTr("Or add a computer to your account")
    onClicked: stackView.push("qrc:/gui/AccountPage.qml")

    Keys.onReturnPressed: clicked()
    Keys.onEnterPressed: clicked()
    Keys.onUpPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.TabFocusReason)
}
