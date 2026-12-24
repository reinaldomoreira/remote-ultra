import QtQuick 2.15
import QtQuick.Controls 2.2

import Account 1.0

GroupBox {
    visible: Account.available
    width: parent.width - (parent.leftPadding + parent.rightPadding)
    padding: 12
    title: "<font color=\"skyblue\">" + qsTr("Account") + "</font>"
    font.pointSize: 12

    Column {
        anchors.fill: parent
        spacing: 5

        Label {
            width: parent.width
            text: Account.state === "none" ?
                      qsTr("Your computers appear in the list by themselves, also away from home. Without e-mail or password.") :
                      qsTr("Your devices, new words, and leaving the account.")
            font.pointSize: 12
            wrapMode: Text.Wrap
        }

        Button {
            objectName: "openAccount"
            text: qsTr("Open Account")
            font.pointSize: 12
            onClicked: stackView.push("qrc:/gui/AccountPage.qml")
            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()
        }
    }
}
