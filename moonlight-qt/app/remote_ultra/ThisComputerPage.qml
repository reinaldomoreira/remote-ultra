import QtQuick 2.15
import QtQuick.Controls 2.5
import QtQuick.Layouts 1.3
import QtQuick.Window 2.2

import Product 1.0
import SdlGamepadKeyNavigation 1.0
import SystemProperties 1.0
import ThisComputer 1.0

// Lets this computer be controlled, and by whom. The names come from other devices: plain text only
FocusScope {
    id: page
    objectName: qsTr("This computer")

    readonly property string hostState: ThisComputer.state
    readonly property bool managed: hostState === "on" && ThisComputer.allowed
    readonly property bool busy: ThisComputer.busy
    // Not used as ThisComputer.pairings[i], which copies the whole list each time
    readonly property var pairings: ThisComputer.pairings
    readonly property var devices: ThisComputer.devices
    readonly property bool streaming: ThisComputer.streaming
    // The web page needs a password, and a stream keeps anyone from choosing one
    readonly property bool webPageOpens: SystemProperties.hasBrowser && (!streaming || ThisComputer.username !== "")

    // The request that the person chose, by its id: another one under the same name must not take its place
    property string chosen: ""
    readonly property var request: pairings.find(pairing => pairing.id === chosen) || null
    readonly property bool invited: request !== null && request.invitation === true
    readonly property bool guest: who.currentIndex === 2

    // How the last request and the last password ended
    property string pairingStatus: ""
    property var answering: ({})
    property string passwordStatus: ""

    property var removing: ({})
    // Where the keys were
    property Item lastControl: null
    property Item lastSection: null
    property string lastRow: ""
    property string lastAction: ""

    property bool shown: false
    readonly property bool watching: shown && page.Window.visibility !== Window.Hidden && page.Window.visibility !== Window.Minimized
    onWatchingChanged: ThisComputer.watch(watching)

    StackView.onActivated: {
        SdlGamepadKeyNavigation.setUiNavMode(true)
        shown = true
        focusFirst()
    }

    StackView.onDeactivating: {
        SdlGamepadKeyNavigation.setUiNavMode(false)
        shown = false
        choose("")
        pairingStatus = passwordStatus = ""
    }

    onHostStateChanged: Qt.callLater(focusAgain)
    onActiveFocusChanged: Qt.callLater(focusAgain)
    onDevicesChanged: Qt.callLater(focusAgain)
    onManagedChanged: {
        if (!managed) {
            choose("")
            pairingStatus = passwordStatus = ""
        }
        Qt.callLater(focusAgain)
    }
    onBusyChanged: Qt.callLater(focusAgain)
    onPairingsChanged: {
        if (chosen && !request) {
            choose("")
            pairingStatus = qsTr("The request had already ended.")
        }
        Qt.callLater(focusAgain)
    }
    onStreamingChanged: {
        pin.text = newPassword.text = repeated.text = ""
        Qt.callLater(focusAgain)
    }

    // When no control has the keys
    Keys.onDownPressed: focusFirst()

    Keys.onEscapePressed: (event) => {
        event.accepted = chosen !== ""
        choose("")
    }

    function holds(item) {
        for (let parent = item; parent; parent = parent.parent) {
            if (parent === page) {
                return item !== page
            }
        }
        return false
    }

    function isIn(item, parent) {
        for (; item; item = item.parent) {
            if (item === parent) {
                return true
            }
        }
        return false
    }

    function focusFirst() {
        if (page.StackView.status !== StackView.Active) {
            return // another page is over this one
        }
        const first = content.nextItemInFocusChain(true)
        if (holds(first)) {
            first.forceActiveFocus(Qt.TabFocusReason)
        }
        else {
            page.forceActiveFocus()
        }
    }

    function findControl(from, fits) {
        if (!from || !from.visible || !from.enabled) {
            return null
        }
        if (from.activeFocusOnTab && fits(from)) {
            return from
        }
        for (let i = 0; i < from.children.length; i++) { // Qt 6.2, which Linux builds with, has no for-of for it
            const found = findControl(from.children[i], fits)
            if (found) {
                return found
            }
        }
        return null
    }

    function remember(item) {
        lastControl = item
        lastRow = item.rowId || ""
        lastAction = item.rowAction || ""
        lastSection = isIn(item, requestSection) ? requestSection : isIn(item, deviceSection) ? deviceSection : isIn(item, webSection) ? webSection : null
    }

    // Controls are off while something runs, and the rows are made again with each other length of a list. Whoever presses once
    // more must not hit another device, nor what takes effect at once and was not chosen
    function focusAgain() {
        if (!page.activeFocus) {
            return // a dialog or the toolbar has it
        }
        const item = page.Window.activeFocusItem
        const sameRow = lastControl && (lastControl.rowId || "") === lastRow
        if (holds(item) && item.visible && item.enabled && (item !== lastControl || sameRow)) {
            return // nothing was lost
        }
        const harmless = control => control !== turnOffButton && control.rowAction !== "refuse"
        const next = (lastRow ? findControl(lastSection, control => control.rowId === lastRow && control.rowAction === lastAction) :
                                findControl(lastControl, control => true)) ||
                     (busy ? null : findControl(lastSection, harmless) || findControl(content, harmless))
        if (next) {
            next.forceActiveFocus(Qt.TabFocusReason)
        }
        else {
            page.forceActiveFocus()
        }
    }

    // What was typed and chosen belongs to one request
    function choose(id) {
        if (!id && isIn(lastControl, requestForm)) { // back to where the request was chosen
            lastSection = requestSection
            lastRow = chosen
            lastAction = "choose"
            Qt.callLater(focusAgain)
        }
        chosen = id
        pin.text = ""
        who.currentIndex = invited ? 2 : 0
        level.currentIndex = 0
        duration.currentIndex = 0
        if (id) {
            pairingStatus = ""
            Qt.callLater(() => pin.forceActiveFocus(Qt.TabFocusReason))
        }
    }

    function approve() {
        if (!pair.enabled) {
            return
        }
        answering = { name: request.name, invited: invited }
        ThisComputer.approve(chosen, pin.text, request.name, guest ? level.currentValue : "full", guest ? duration.currentValue : 0)
        choose("")
        pairingStatus = qsTr("Pairing...")
    }

    function savePassword() {
        const user = userName.text || ThisComputer.username
        if (!user || !newPassword.text) {
            passwordStatus = qsTr("Type a user name and a password.")
        }
        else if (newPassword.text !== repeated.text) {
            passwordStatus = qsTr("The two passwords are not the same.")
        }
        else {
            passwordStatus = ""
            ThisComputer.setPassword(user, newPassword.text)
        }
    }

    function accessOf(device) {
        if (device.enabled === false) {
            return qsTr("Switched off")
        }
        if (device.expired) {
            return qsTr("Access ended")
        }
        const access = device.access === "view" ? qsTr("View only") : device.access === "gamepad" ? qsTr("Gamepad only") : qsTr("Full control")
        return device.expires_at ? qsTr("%1, until %2").arg(access).arg(new Date(device.expires_at * 1000).toLocaleString(Qt.locale(), Locale.ShortFormat)) : access
    }

    // Only its entry keeps it limited if this computer joins its account again
    function losesLimits(device) {
        return device.before_leaving !== undefined && (!device.before_leaving || device.access !== "full" || device.expires_at !== 0)
    }

    Connections {
        target: ThisComputer
        function onStockFound() {
            stockDialog.open()
        }
        function onApproved(ok) {
            pairingStatus = ok ? qsTr("%1 is paired.").arg(answering.name) :
                            streaming ? "" : // the page says why
                            answering.invited ? qsTr("Not approved, and the request ended. If your friend's app says that it was approved, it is at another computer, and your friend should close it.") :
                                                qsTr("Not paired. The PIN was wrong or the device stopped answering. Start pairing again on the device.")
        }
        function onPasswordSet(ok) {
            passwordStatus = ok ? qsTr("The password is saved.") :
                             streaming ? "" : // the page says why
                                         qsTr("The password could not be saved.")
            if (ok) {
                userName.text = newPassword.text = repeated.text = ""
            }
        }
        function onFailed(reason) {
            failedDialog.reason = reason
            failedDialog.open()
        }
    }

    component PageButton: AccountPage.PageButton {
        property string rowId: "" // of the device that it is about
        property string rowAction: ""
        enabled: !ThisComputer.busy
    }

    component SecretField: AccountPage.SecretField {
        enabled: !ThisComputer.busy && !ThisComputer.streaming
    }

    component Choice: AutoResizingComboBox {
        enabled: !ThisComputer.busy
        font.pointSize: 12
        Component.onCompleted: recalculateWidth()
    }

    Flickable {
        id: flickable
        anchors.fill: parent
        contentWidth: width
        contentHeight: content.height + 40
        boundsBehavior: Flickable.OvershootBounds
        ScrollBar.vertical: ScrollBar {}

        // Keeps the focused control in sight
        Connections {
            target: page.Window.window
            function onActiveFocusItemChanged() {
                const item = page.Window.activeFocusItem
                if (!item || !page.activeFocus || !page.holds(item)) {
                    return
                }
                page.remember(item)
                const top = item.mapToItem(flickable.contentItem, 0, 0).y
                if (top - 50 < flickable.contentY) {
                    flickable.contentY = Math.max(0, top - 50)
                }
                else if (top + item.height + 50 > flickable.contentY + flickable.height) {
                    flickable.contentY = Math.max(0, Math.min(top + item.height + 50, flickable.contentHeight) - flickable.height)
                }
            }
        }

        ColumnLayout {
            id: content
            y: 20
            width: Math.min(parent.width - 40, 760)
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 12

            RowLayout {
                visible: busy || hostState === "starting" || hostState === "on" && !managed && !ThisComputer.asksToAllow
                BusyIndicator {
                    running: parent.visible
                    Layout.preferredHeight: 40
                    Layout.preferredWidth: 40
                }
                AccountPage.Paragraph {
                    text: hostState === "starting" ? qsTr("Turning on...") : qsTr("One moment…")
                }
            }

            AccountPage.Paragraph {
                objectName: "stateText"
                visible: text !== ""
                text: hostState === "off" ? qsTr("Other devices can't control this computer.") :
                      hostState === "on" ? qsTr("Your devices can control this computer.") :
                      hostState === "needsApproval" ? qsTr("This computer can't be controlled because its background item is turned off in Login Items. Open System Settings to allow it?") :
                      hostState === "noAnswer" ? qsTr("Control is on, but this computer doesn't answer. Turn it off and on again.") : ""
            }
            AccountPage.Paragraph {
                objectName: "onceText"
                visible: hostState === "on" && ThisComputer.startsItself !== "yes"
                text: ThisComputer.startsItself === "needsApproval" ?
                          qsTr("But only until it is restarted or you sign out, because its background item is turned off in Login Items. Open System Settings to allow it.") :
                          qsTr("But only until it is restarted or you sign out. Turn it on here to keep it on.")
            }
            AccountPage.Buttons {
                visible: hostState !== "starting" && hostState !== "unavailable"
                PageButton {
                    objectName: "turnOn"
                    visible: hostState === "off" || hostState === "on" && ThisComputer.startsItself === "no"
                    highlighted: true
                    text: qsTr("Turn on")
                    // macOS shares the pairings with a stock Sunshine and can't tell whether there is one
                    onClicked: SystemProperties.isDarwin ? macDialog.open() : ThisComputer.turnOn(false)
                }
                PageButton {
                    id: turnOffButton
                    objectName: "turnOff"
                    visible: hostState === "on" || hostState === "noAnswer"
                    text: qsTr("Turn off")
                    onClicked: turnOffDialog.open()
                }
                PageButton {
                    objectName: "openApproval"
                    visible: hostState === "needsApproval" || hostState === "on" && ThisComputer.startsItself === "needsApproval"
                    highlighted: true
                    text: qsTr("Open System Settings")
                    onClicked: ThisComputer.openApproval()
                }
            }

            AccountPage.Section {
                visible: hostState === "on" && !ThisComputer.allowed && ThisComputer.asksToAllow

                AccountPage.Paragraph {
                    text: qsTr("Windows asks for an administrator before you can manage devices here.")
                }
                PageButton {
                    objectName: "allow"
                    highlighted: true
                    text: qsTr("Manage devices")
                    onClicked: ThisComputer.allow()
                }
            }

            // Who asks
            AccountPage.Section {
                id: requestSection
                visible: managed

                AccountPage.Heading {
                    text: qsTr("Devices asking to pair")
                }
                AccountPage.Paragraph {
                    visible: pairings.length === 0
                    text: qsTr("None now. Start pairing on the other device, and it appears here.")
                }
                AccountPage.Paragraph {
                    objectName: "streamingText"
                    visible: streaming
                    text: !webPageOpens ? qsTr("Devices cannot be paired here while this computer is being streamed. End the stream first.") :
                                          qsTr("Devices cannot be paired here while this computer is being streamed. End the stream, or use the PIN page of the web UI, which \"More settings\" below opens.")
                }
                Repeater {
                    // The length, so that news about a device doesn't take the focus from its button
                    model: pairings.length
                    RowLayout {
                        readonly property var pairing: pairings[index] || {}
                        spacing: 10

                        ColumnLayout {
                            spacing: 2
                            AccountPage.Paragraph {
                                font.bold: true
                                text: pairing.name || ""
                                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                            }
                            AccountPage.Paragraph {
                                text: pairing.invitation ? qsTr("Invitation link") : pairing.address || ""
                            }
                        }
                        PageButton {
                            objectName: "choose" + index
                            rowId: pairing.id || ""
                            rowAction: "choose"
                            enabled: !busy && !streaming
                            highlighted: pairing.id !== chosen
                            text: qsTr("Choose")
                            Accessible.name: text + " " + pairing.name
                            onClicked: choose(pairing.id)
                        }
                        PageButton {
                            objectName: "refuse" + index
                            rowId: pairing.id || ""
                            rowAction: "refuse"
                            text: qsTr("Reject")
                            Accessible.name: text + " " + pairing.name
                            onClicked: ThisComputer.refuse(pairing.id)
                        }
                    }
                }

                AccountPage.Section {
                    id: requestForm
                    visible: request !== null
                    enabled: !streaming

                    AccountPage.Paragraph {
                        text: invited ? qsTr("Type the four digits that your friend tells you, best in a call: their app shows them.\nAnyone who has the link can send a request under any name.") :
                                        qsTr("Type the PIN that the device shows.\nAny device on the network can send a request under any name: check the address.")
                    }
                    AccountPage.Paragraph {
                        visible: request !== null && request.pairedAs !== ""
                        text: qsTr("This device is already paired as \"%1\". Approving replaces its name, what it may do and until when.").arg(request ? request.pairedAs : "")
                    }
                    SecretField {
                        id: pin
                        objectName: "pin"
                        placeholderText: qsTr("PIN of %1").arg(request ? request.name : "")
                        maximumLength: 4
                        validator: RegularExpressionValidator { regularExpression: /[0-9]{4}/ }
                        inputMethodHints: Qt.ImhDigitsOnly | Qt.ImhSensitiveData
                        onEntered: who.currentIndex > 0 ? approve() : who.forceActiveFocus(Qt.TabFocusReason)
                    }
                    AccountPage.Buttons {
                        Choice {
                            id: who
                            objectName: "who"
                            enabled: !busy && !invited
                            Accessible.name: qsTr("Who is pairing")
                            model: [qsTr("Whose device is it?"), qsTr("My device: full control, always"), qsTr("A guest")]
                        }
                        Choice {
                            id: level
                            objectName: "level"
                            visible: guest
                            Accessible.name: qsTr("What the guest may do")
                            textRole: "text"
                            valueRole: "value"
                            // A Mac takes no gamepads
                            model: [{ text: qsTr("View only"), value: "view" }]
                                   .concat(SystemProperties.isDarwin ? [] : [{ text: qsTr("Gamepad only"), value: "gamepad" }],
                                           [{ text: qsTr("Full control"), value: "full" }])
                        }
                        Choice {
                            id: duration
                            objectName: "duration"
                            visible: guest
                            Accessible.name: qsTr("How long the guest has access")
                            textRole: "text"
                            valueRole: "value"
                            model: [
                                { text: qsTr("For 2 hours"), value: 2 * 60 * 60 },
                                { text: qsTr("For 1 day"), value: 24 * 60 * 60 },
                                { text: qsTr("For 1 week"), value: 7 * 24 * 60 * 60 },
                                { text: qsTr("Until I remove it"), value: 0 }
                            ]
                        }
                    }
                    AccountPage.Paragraph {
                        visible: guest && level.currentValue !== "view"
                        text: level.currentValue === "full" ? qsTr("This person can do anything you can, including approving other devices.") :
                                                              qsTr("A gamepad can also reach the desktop where Steam or Game Bar accept one.")
                    }
                    AccountPage.Buttons {
                        PageButton {
                            id: pair
                            objectName: "pair"
                            enabled: !busy && !streaming && request !== null && pin.acceptableInput && who.currentIndex > 0
                            highlighted: true
                            text: qsTr("Pair")
                            onClicked: approve()
                        }
                        PageButton {
                            objectName: "cancelRequest"
                            text: qsTr("Cancel")
                            onClicked: choose("")
                        }
                    }
                }
                AccountPage.Paragraph {
                    objectName: "pairingStatus"
                    visible: text !== ""
                    text: pairingStatus
                }
            }

            // Who may
            AccountPage.Section {
                id: deviceSection
                visible: managed

                AccountPage.Heading {
                    text: qsTr("Devices that can control this computer")
                }
                AccountPage.Paragraph {
                    visible: devices.length === 0
                    text: qsTr("None yet.")
                }
                Repeater {
                    model: devices.length
                    RowLayout {
                        readonly property var device: devices[index] || {}
                        spacing: 10

                        ColumnLayout {
                            spacing: 2
                            AccountPage.Paragraph {
                                font.bold: true
                                text: device.name || ""
                                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                            }
                            AccountPage.Paragraph {
                                text: accessOf(device)
                            }
                        }
                        PageButton {
                            objectName: "remove" + index
                            rowId: device.uuid || ""
                            rowAction: "remove"
                            text: qsTr("Remove")
                            Accessible.name: text + " " + device.name
                            onClicked: {
                                removing = device
                                removeDialog.open()
                            }
                        }
                    }
                }
            }

            // The web page
            AccountPage.Section {
                id: webSection
                visible: managed

                AccountPage.Heading {
                    text: qsTr("Web page of this computer")
                }
                AccountPage.Paragraph {
                    text: ThisComputer.username ? qsTr("It has all other settings and asks for this user name and password. Here you can change them.") :
                          streaming ? qsTr("It has all other settings. You can choose its user name and password here once the stream has ended.") :
                                                  qsTr("It has all other settings. To open it, first choose a user name and a password here.")
                }
                AccountPage.Paragraph {
                    visible: streaming && ThisComputer.username !== ""
                    text: qsTr("The user name and the password can't be changed while this computer is being streamed.")
                }
                SecretField {
                    id: userName
                    objectName: "userName"
                    placeholderText: ThisComputer.username ? qsTr("User name (now: %1)").arg(ThisComputer.username) : qsTr("User name")
                    onEntered: newPassword.forceActiveFocus(Qt.TabFocusReason)
                }
                SecretField {
                    id: newPassword
                    objectName: "newPassword"
                    echoMode: TextInput.Password
                    placeholderText: qsTr("New password")
                    onEntered: repeated.forceActiveFocus(Qt.TabFocusReason)
                }
                SecretField {
                    id: repeated
                    objectName: "repeated"
                    echoMode: TextInput.Password
                    placeholderText: qsTr("New password again")
                    onEntered: savePassword()
                }
                AccountPage.Paragraph {
                    objectName: "passwordStatus"
                    visible: text !== ""
                    text: passwordStatus
                }
                AccountPage.Buttons {
                    PageButton {
                        objectName: "savePassword"
                        enabled: !busy && !streaming
                        text: qsTr("Save the password")
                        onClicked: savePassword()
                    }
                    PageButton {
                        objectName: "moreSettings"
                        visible: webPageOpens
                        text: qsTr("More settings")
                        onClicked: {
                            if (ThisComputer.username) {
                                ThisComputer.openWebPage()
                            }
                            else {
                                passwordStatus = qsTr("Type a user name and a password.")
                                userName.forceActiveFocus(Qt.TabFocusReason)
                            }
                        }
                    }
                }
            }
        }
    }

    // Some systems put Yes last, where the keys start
    component Question: NavigableMessageDialog {
        standardButtons: Dialog.Yes | Dialog.No
        onOpened: footer.standardButton(Dialog.No).forceActiveFocus(Qt.TabFocusReason)
    }

    Question {
        id: turnOffDialog
        objectName: "turnOffDialog"
        text: qsTr("Turn off control of this computer? Devices that are connected now are cut off, and none can connect until you turn it on again here.")
        onAccepted: ThisComputer.turnOff()
    }

    Question {
        id: stockDialog
        objectName: "stockDialog"
        // The name is an argument because the translator would replace it
        text: qsTr("%1 is on this computer and uses the same connection. Replace it? Its settings are copied and its service is turned off.").arg("Sunshine")
        onAccepted: ThisComputer.turnOn(true)
    }

    Question {
        id: macDialog
        objectName: "macDialog"
        text: qsTr("Let this computer be controlled? Devices paired with it, also those paired earlier with %1, can then connect, and it starts at every login.").arg("Sunshine") +
              // One that was opened by hand is ended first
              (hostState === "on" ? "\n\n" + qsTr("Devices that are connected now are cut off.") : "")
        onAccepted: ThisComputer.turnOn(false)
    }

    Question {
        id: removeDialog
        objectName: "removeDialog"
        text: qsTr("Remove \"%1\"? It can then no longer control this computer.").arg(removing.name || "") +
              (losesLimits(removing) ? "\n\n" + qsTr("If this computer joins the account again, the device comes back with full access, because what you chose for it is deleted too. To keep it, leave the device in the list.") : "")
        onAccepted: ThisComputer.remove(removing.uuid)
    }

    NavigableMessageDialog {
        id: failedDialog
        objectName: "failedDialog"
        property string reason: ""
        // What the page behind it explains
        readonly property bool canHelp: Qt.platform.os === "windows" && (reason === "turnOn" || reason === "notCopied")
        standardButtons: Dialog.Ok | (canHelp && SystemProperties.hasBrowser ? Dialog.Help : 0)
        helpUrl: Product.homepage + "#turn-on-failed"
        text: reason === "notRestored" ? qsTr("The change failed, and the earlier state could not be restored. Restart this computer, then try again.") :
              // The name is an argument because the translator would replace it
              reason === "notCopied" ? qsTr("The settings of %1 could not be copied, so nothing was changed.").arg("Sunshine") :
              SystemProperties.isDarwin && !managed ? qsTr("macOS did not make the change. Check Login Items in System Settings.") :
                                                      qsTr("That did not work. Try again.")
    }
}
