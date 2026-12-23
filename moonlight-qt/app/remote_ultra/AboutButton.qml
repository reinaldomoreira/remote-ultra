import QtQuick 2.9
import QtQuick.Controls 2.2
import QtQuick.Layouts 1.3

import Product 1.0
import SystemProperties 1.0

NavigableToolButton {
    visible: stackView.currentItem instanceof SettingsView

    iconSource: "qrc:/remote_ultra/info.svg"

    Accessible.name: ToolTip.text
    ToolTip.delay: 1000
    ToolTip.timeout: 3000
    ToolTip.visible: hovered
    ToolTip.text: qsTr("About")

    onClicked: aboutDialog.open()

    Keys.onDownPressed: {
        stackView.currentItem.forceActiveFocus(Qt.TabFocus)
    }

    NavigableDialog {
        id: aboutDialog
        title: Qt.application.name + " " + SystemProperties.versionString

        onOpened: closeButton.forceActiveFocus(Qt.TabFocus)

        // The names are arguments because the translator would replace them
        RowLayout {
            Label {
                Layout.maximumWidth: 500
                wrapMode: Text.Wrap
                text: qsTr("Based on %1 and %2, but not affiliated with them:").arg("Moonlight").arg("Sunshine") +
                      "\nhttps://github.com/moonlight-stream/moonlight-qt" +
                      "\nhttps://github.com/SunshineStream/Sunshine" +
                      "\n\n" + qsTr("Free software under the GNU General Public License, version 3. Source code:") +
                      "\n" + Product.homepage +
                      "\n\n" + qsTr("Privacy:") + "\n" + Product.homepage + "/blob/main/PRIVACY.md"
            }
        }

        footer: DialogButtonBox {
            Button {
                DialogButtonBox.buttonRole: DialogButtonBox.ActionRole
                visible: SystemProperties.hasBrowser
                flat: true
                text: qsTr("Source code")
                onClicked: Qt.openUrlExternally(Product.homepage)

                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                Keys.onRightPressed: closeButton.forceActiveFocus(Qt.TabFocus)
            }
            Button {
                id: closeButton
                DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
                flat: true
                text: qsTr("Close")

                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                Keys.onLeftPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.TabFocus)
            }
        }
    }
}
