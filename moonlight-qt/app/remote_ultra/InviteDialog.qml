import QtQuick 2.15
import QtQuick.Controls 2.5
import QtQuick.Layouts 1.3

import Invite 1.0
import InviteOpener 1.0
import Product 1.0
import SystemProperties 1.0

// Asks for access to the computer that an invitation link is of. It opens for a link that the user opened or pasted
NavigableDialog {
    id: dialog
    objectName: "inviteDialog"

    // Other launches only stream
    readonly property var invite: isGuiLaunch ? Invite : null
    readonly property bool available: invite !== null && invite.available
    readonly property string step: available ? invite.state : "none"
    readonly property string number: available ? invite.number : "" // four digits
    readonly property bool running: step === "asking" || step === "connecting"
    // Of a link that was opened. The window is hidden during a stream, and the tool bar around it
    readonly property string link: available && window.visible && toolBar.visible ? InviteOpener.code : ""
    readonly property string addPcLabel: available ? qsTr("Enter the IP address of your host PC, or paste an invitation link:") : ""

    // False if the text is no invitation
    function take(text) {
        if (!available || !invite.take(text)) {
            return false
        }
        open()
        return true
    }

    function takeLink() {
        // Any website can send one: it must not end a request, nor take the place of what the user is reading
        if (link && (!visible || !running && step !== "ready")) {
            const code = link
            InviteOpener.clear()
            take(code)
        }
    }

    function message() {
        switch (step) {
        case "ready":
            return qsTr("This invitation is for the computer of whoever sent it to you: you will see their computer, not one of yours. Go on only if you know who sent it.")
        case "asking":
            return !number ? qsTr("Asking the computer...") : qsTr("Tell this number to the computer's owner, who has to type it there:")
        case "connecting":
            return qsTr("\"%1\" let you in. Looking for it...").arg(invite.name)
        case "connected":
            return qsTr("Done: \"%1\" is in your list of computers.").arg(invite.name)
        case "unreachable":
            return qsTr("\"%1\" let you in and is in your list of computers, but it can't be reached from here.").arg(invite.name) + "\n\n" + invite.reason
        case "no_address":
            return qsTr("\"%1\" let you in, but it has no address that can be reached from here, so it was not added to your list of computers.").arg(invite.name) +
                "\n\n" + invite.reason
        case "other_certificate":
            return qsTr("\"%1\" let you in, but it could not be added: your list already has this computer with another key, and that was not changed. If you trust the invitation, delete the computer from the list and ask for a new one.").arg(invite.name)
        case "bad_code":
            return qsTr("This invitation link is not complete. Copy the whole link and try again.")
        case "unknown_version":
            return qsTr("This invitation needs a newer version of the app. Update the app and open the link again.")
        case "internet_off":
            return qsTr("Invitations need the internet. In the settings, turn on \"Contact servers on the internet\" and open the link again.")
        case "offline":
            return qsTr("The computer did not answer. It is off, or the invitation is over: one lasts 24 hours at most. Ask its owner.")
        case "refused":
            return qsTr("You were not let in. The number may have been wrong, or the invitation is over. Ask the computer's owner.")
        case "busy":
            return qsTr("Too many people are asking for access to this computer now. Try again in a few minutes.")
        case "gave_up":
            return qsTr("Nobody let you in within 5 minutes. Talk to the computer's owner and try again.")
        case "ended":
            return qsTr("The computer gave an answer that can't be trusted, so the request was ended. Ask its owner for a new invitation.")
        }
        return ""
    }

    // On a text, so that a key that was meant for something else presses nothing, and a screen reader says it
    function focusText() {
        if (opened) {
            (numberLabel.visible ? numberLabel : messageLabel).forceActiveFocus(Qt.TabFocusReason)
        }
    }

    function leaveText(event) {
        if ([Qt.Key_Tab, Qt.Key_Backtab, Qt.Key_Down, Qt.Key_Up, Qt.Key_Right, Qt.Key_Left].includes(event.key)) {
            event.accepted = true
            closeButton.forceActiveFocus(Qt.TabFocusReason)
        }
    }

    title: qsTr("Invitation")
    closePolicy: Popup.CloseOnEscape

    onLinkChanged: Qt.callLater(takeLink)
    onStepChanged: Qt.callLater(focusText)
    onNumberChanged: Qt.callLater(focusText)
    onOpened: focusText()
    onClosed: {
        invite.leave()
        Qt.callLater(takeLink)
    }

    // A page that comes up behind this takes the keys
    Connections {
        target: stackView
        function onActiveFocusChanged() {
            if (stackView.activeFocus) {
                Qt.callLater(focusText)
            }
        }
    }

    component DialogButton: Button {
        flat: true
        Keys.onReturnPressed: (event) => { if (!event.isAutoRepeat) clicked() }
        Keys.onEnterPressed: (event) => { if (!event.isAutoRepeat) clicked() }
        Keys.onRightPressed: nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocusReason)
        Keys.onLeftPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.TabFocusReason)
        Keys.onDownPressed: nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocusReason)
        Keys.onUpPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.TabFocusReason)
    }

    component Paragraph: Label {
        Layout.fillWidth: true
        Layout.preferredWidth: 560
        wrapMode: Text.Wrap
        font.pointSize: 12
        textFormat: Text.PlainText // it can hold words of the host
    }

    ColumnLayout {
        spacing: 12

        Paragraph {
            id: messageLabel
            objectName: "inviteMessage"
            text: message()
            // All that the user has to know before asking
            Accessible.name: warning.visible ? text + " " + warning.text : text
            Keys.onPressed: (event) => leaveText(event)
        }
        Paragraph {
            id: warning
            visible: step === "ready"
            text: qsTr("If you ask for access, the computer's owner sees the name of this device, your internet address and what you type there. If they give you full control, also what you copy.")
        }
        Label {
            id: numberLabel
            objectName: "inviteNumber"
            visible: number !== ""
            Layout.alignment: Qt.AlignHCenter
            text: number
            font.pointSize: 40
            font.bold: true
            Accessible.name: messageLabel.text + " " + text.split("").join(" ")
            Keys.onPressed: (event) => leaveText(event)
        }
        Paragraph {
            visible: numberLabel.visible
            text: qsTr("Keep this window open until they let you in. The number is valid for 5 minutes.")
        }
        BusyIndicator {
            objectName: "inviteBusy"
            visible: dialog.running && !numberLabel.visible
            Layout.alignment: Qt.AlignHCenter
        }

        RowLayout {
            Layout.alignment: Qt.AlignRight

            DialogButton {
                id: closeButton
                objectName: "inviteClose"
                text: step === "ready" || step === "asking" ? qsTr("Cancel") : qsTr("Close")
                onClicked: close()
            }
            DialogButton {
                objectName: "inviteGuide"
                visible: (step === "unreachable" || step === "no_address") && SystemProperties.hasBrowser
                text: qsTr("How to use a VPN")
                onClicked: Qt.openUrlExternally(Product.homepage + "/blob/main/docs/remote-access.md")
            }
            DialogButton {
                objectName: "inviteAsk"
                visible: ["ready", "offline", "refused", "busy", "gave_up", "ended"].includes(step)
                text: step === "ready" ? qsTr("Ask") : qsTr("Ask again")
                onClicked: invite.ask()
            }
        }
    }
}
