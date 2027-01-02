import QtQuick 2.15
import QtQuick.Controls 2.2

import ThisComputer 1.0

// Opens the page that lets this computer be controlled. Only where a host is installed with the app
NavigableToolButton {
    objectName: "openThisComputer"
    visible: ThisComputer.state !== "unavailable" && stackView.currentItem instanceof PcView

    iconSource: "qrc:/res/desktop_windows-48px.svg"

    Accessible.name: ToolTip.text
    ToolTip.delay: 1000
    ToolTip.timeout: 3000
    ToolTip.visible: hovered
    ToolTip.text: qsTr("This computer")

    onClicked: navigateTo("qrc:/gui/ThisComputerPage.qml", ThisComputerPage)

    Keys.onDownPressed: {
        stackView.currentItem.forceActiveFocus(Qt.TabFocus)
    }
}
