import QtQuick 2.15
import QtQuick.Controls 2.5
import QtQuick.Layouts 1.3
import QtQuick.Window 2.2

import Account 1.0
import SdlGamepadKeyNavigation 1.0
import StreamingPreferences 1.0

// AccountDialogs shows how each change ended, and the recovery sheet
FocusScope {
    id: page
    objectName: qsTr("Account")

    // What the person is doing: "" for the list of devices, "add", "join", "recover", "remove", "words" or "merge"
    property string step: ""
    property var removing: ({})
    property bool recovered: false
    property int secondsLeft: 0

    readonly property string accountState: Account.state
    readonly property string joinState: Account.join.state || ""
    // Not used as Account.devices[i], which reads the whole account each time
    readonly property var devices: Account.devices
    readonly property var unconfirmed: Account.unconfirmed
    readonly property var questions: Account.questions
    // They are asked before the code is shown. A computer that joins now may let in what was removed elsewhere
    readonly property string unreached: Account.join.unreached ?
                                            qsTr("None of your computers answered, so this device may not have the newest list. If you removed a device elsewhere, what you add now may still let it in until they have compared. It is safer to cancel, turn on one of your computers and start again.") : ""
    readonly property bool hasComputer: devices.some(device => device.kind === "host")

    StackView.onActivated: {
        SdlGamepadKeyNavigation.setUiNavMode(true)
        // A join goes on without this page, see leaveJoin()
        if (joinState && joinState !== "approved") {
            step = accountState === "none" || joinState === "joined" ? "join" : "add"
        }
        focusFirst()
    }

    StackView.onDeactivating: {
        SdlGamepadKeyNavigation.setUiNavMode(false)
        clearWords()
        leaveJoin()
    }

    onAccountStateChanged: leaveStep()
    onStepChanged: Qt.callLater(focusFirst)
    onJoinStateChanged: {
        if (joinState === "code") {
            secondsLeft = 600
        }
        else if (!joinState && step === "add" && !Account.busy) {
            step = "" // the time to answer the new device is over
        }
        Qt.callLater(focusFirst)
    }

    Keys.onEscapePressed: (event) => {
        event.accepted = step !== ""
        // What is running goes on, and its end needs this step
        if (step && (!Account.busy || joinState === "connecting")) {
            back()
        }
    }

    // While something runs the state may be back in a moment
    function leaveStep() {
        if (!Account.busy && accountState !== "member" && step !== "join" && step !== "recover") {
            step = ""
        }
    }

    function focusFirst() {
        if (page.StackView.status !== StackView.Active) {
            return // another page is over this one
        }
        // The digits come at any moment, and a key that was meant for what was there before must not confirm them
        const first = step === "join" && joinState === "compare" ? joinBack : content.nextItemInFocusChain(true)
        for (let item = first; item; item = item.parent) {
            if (item === page) {
                first.forceActiveFocus(Qt.TabFocusReason)
                return
            }
        }
        page.forceActiveFocus()
    }

    function go(to) {
        recovered = false
        step = to
    }

    function back() {
        if (step === "join" || step === "add" && joinState !== "approved") {
            Account.cancelJoin()
        }
        step = ""
    }

    // What the person already agreed to goes on. The new device may still need the answer
    function leaveJoin() {
        if (joinState && joinState !== "waiting" && joinState !== "approved") {
            Account.cancelJoin()
        }
    }

    function clearWords() {
        for (const field of [approveWords, recoverWords, removeWords, oldWords, mergeWords, theirWords]) {
            field.text = "" // unlike clear(), it can't be undone
        }
    }

    function failure(reason) {
        switch (reason) {
        case "expired":
            return qsTr("The code was valid for 10 minutes, and they are over. Start again with a new code.")
        case "interrupted":
            return step === "join" ?
                        qsTr("The other device ended this, or the connection was disturbed. Look there: if this device was added anyway, remove it. Then start again with a new code, and show it to nobody.") :
                        qsTr("Another device used the same code, or the connection was disturbed. Nothing was added. Start again with a new code, and show it to nobody.")
        case "check_device":
            return qsTr("After you added \"%1\", another device used the same code. Check that \"%1\" works. If it doesn't, or you don't know it, remove it and get new words.").arg(Account.join.name)
        case "account_changed":
            return qsTr("The account was changed on another device in the meantime. Nothing was added. Start again with a new code.")
        case "used_key":
            return qsTr("That device was in the account before and was removed. Cancel there, and start again with a new code.")
        case "nobody":
            return qsTr("No device waits for this code. Check it on the other device. If its time is over, get a new one there.")
        case "no_answer":
            return qsTr("The other device did not answer. Check that it still shows the code and is connected to the internet, then try again.")
        case "no_mailbox":
            return qsTr("The account's server did not answer. Check the internet connection of this device and try again.")
        case "not_saved":
            return qsTr("The account could not be saved on this device. Check that the disk is not full. Then remove this device on the other one and add it again.")
        }
        return qsTr("That did not work (%1). Start again with a new code.").arg(reason)
    }

    // Why a computer doesn't have the newest list
    function hostProblem(code, removed) {
        switch (code) {
        case "":
        case "accepted":
        case "same":
        case "current":
        case "ring_ok":
        case "older":
        case "replay":
        case "busy":
            return removed ? "" : qsTr("The app tries again each time you open the list of computers.")
        case "offline":
        case "no_answer":
            return qsTr("It is off or not connected to the internet.")
        case "limited":
        case "no_mailbox":
            return qsTr("The account's server can't be reached now.")
        case "clock":
            return qsTr("The date or time of that computer is wrong. Correct it there.")
        case "newer_format":
        case "unknown_type":
            return qsTr("It has another version of the app. Update both.")
        case "not_allowed":
            return qsTr("Access for this device is turned off there.")
        case "unknown_sender":
            return removed ? qsTr("It doesn't know this device. Leave the account at that computer too.") :
                             qsTr("It doesn't know this device. Look on another device of the account whether this one was removed.")
        case "conflict":
            return qsTr("It has other changes. Choose \"Compare the changes\".")
        }
        return removed ? qsTr("If this stays, leave the account at that computer too.") :
                         qsTr("If this stays, leave the account at that computer and add it again.")
    }

    Connections {
        target: Account
        function onFinished(code) {
            clearWords()
            leaveStep()
            if (!code && (step === "recover" || step === "remove" || step === "words" || step === "merge")) {
                recovered = step === "recover"
                step = ""
            }
            else if (code && step === "add" && !joinState) {
                step = "" // there is no code to show
            }
            // Its controls were off until now
            Qt.callLater(focusFirst)
        }
    }

    Timer {
        interval: 1000
        repeat: true
        running: joinState === "code"
        onTriggered: secondsLeft = Math.max(0, secondsLeft - 1)
    }

    component Paragraph: Label {
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
        font.pointSize: 12
    }

    component Heading: Paragraph {
        font.pointSize: 16
        font.bold: true
    }

    component PageButton: Button {
        enabled: !Account.busy
        font.pointSize: 12
        // A key that is held down goes on when the page under it changes
        Keys.onReturnPressed: (event) => { if (!event.isAutoRepeat) clicked() }
        Keys.onEnterPressed: (event) => { if (!event.isAutoRepeat) clicked() }
        Keys.onDownPressed: nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocusReason)
        Keys.onUpPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.TabFocusReason)
        Keys.onRightPressed: nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocusReason)
        Keys.onLeftPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.TabFocusReason)
    }

    component SecretField: TextField {
        signal entered()

        Layout.fillWidth: true
        enabled: !Account.busy
        font.pointSize: 12
        inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
        Accessible.name: placeholderText
        onVisibleChanged: text = ""
        Keys.onReturnPressed: (event) => { if (!event.isAutoRepeat) entered() }
        Keys.onEnterPressed: (event) => { if (!event.isAutoRepeat) entered() }
        Keys.onDownPressed: nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocusReason)
        Keys.onUpPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.TabFocusReason)
    }

    component Section: ColumnLayout {
        Layout.fillWidth: true
        spacing: 12
    }

    component Buttons: Flow {
        Layout.fillWidth: true
        spacing: 10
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
                if (!item || !page.activeFocus || item === page) {
                    return
                }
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
                visible: Account.busy
                BusyIndicator {
                    running: Account.busy
                    Layout.preferredHeight: 40
                    Layout.preferredWidth: 40
                }
                Paragraph {
                    text: qsTr("One moment…")
                }
            }

            Paragraph {
                visible: step === "" && !StreamingPreferences.contactInternet && (accountState === "none" || accountState === "member")
                text: qsTr("\"Contact servers on the internet\" is turned off in the settings. While it is off, the account can't reach your devices.")
            }

            // Without an account
            Section {
                visible: step === "" && accountState === "none"

                Heading {
                    text: qsTr("Your computers, wherever you are")
                }
                Paragraph {
                    text: qsTr("With an account, your computers appear in the list on all your devices, also away from home, without typing addresses or PINs. There is no e-mail and no password: five words on paper protect it.")
                }
                Paragraph {
                    text: qsTr("It is optional. Our server only helps your devices find each other. It can't read what they tell each other, and picture and sound never go through it.")
                }
                Buttons {
                    PageButton {
                        objectName: "create"
                        highlighted: true
                        text: qsTr("Create an account")
                        onClicked: Account.create()
                    }
                    PageButton {
                        objectName: "join"
                        text: qsTr("Add this device to my account")
                        onClicked: go("join")
                    }
                    PageButton {
                        objectName: "recover"
                        text: qsTr("I lost my devices")
                        onClicked: go("recover")
                    }
                }
            }

            // The account can't be used as it is
            Section {
                visible: step === "" && (accountState === "damaged" || accountState === "rejoin" || accountState === "maybe_removed")

                Heading {
                    text: accountState === "damaged" ? qsTr("The account on this device can't be read") :
                          accountState === "rejoin" ? qsTr("This device has to join again") : qsTr("This device may have been removed")
                }
                Paragraph {
                    text: accountState === "damaged" ?
                              qsTr("What was saved here is damaged. Your other devices still have the account. Leave it here, then add this device again from another one. If there is no other one, choose \"I lost my devices\" after leaving.") :
                          accountState === "rejoin" ?
                              qsTr("The account was changed in a way that this device can't follow. It still finds your computers, but can't change the account. Leave the account here, then add this device again from another one.") :
                              qsTr("\"%1\" doesn't know this device any more. Open Account on another device that is in your account and look for this one in the list. If it isn't there, leave the account here. If it is, turn on your other computers and open the list of computers again. Until one of them confirms this device, it can't change the account.").arg(Account.doubtedBy)
                }
                Paragraph {
                    visible: accountState === "maybe_removed"
                    text: qsTr("If you have no other device or computer, don't leave. Turn \"%1\" off, close this app, open it again and remove that computer from the account. Then turn it on and leave the account there too, as someone else may have changed it.").arg(Account.doubtedBy)
                }
                Buttons {
                    PageButton {
                        objectName: "leaveBroken"
                        highlighted: accountState !== "maybe_removed"
                        text: qsTr("Leave the account")
                        onClicked: leaveDialog.open()
                    }
                }
            }

            // The account
            Section {
                visible: step === "" && accountState === "member"

                Paragraph {
                    visible: recovered
                    text: qsTr("Your account is back. Now remove the devices you lost: until then, whoever has them can control your computers.")
                }
                Paragraph {
                    visible: !hasComputer
                    text: qsTr("Now add your first computer, the one that you want to control.")
                }
                Buttons {
                    PageButton {
                        objectName: "add"
                        highlighted: true
                        text: qsTr("Add a computer or device")
                        onClicked: {
                            go("add")
                            Account.showCode()
                        }
                    }
                    PageButton {
                        objectName: "words"
                        text: qsTr("Get new words")
                        onClicked: go("words")
                    }
                    PageButton {
                        objectName: "leave"
                        text: qsTr("Leave the account")
                        onClicked: leaveDialog.open()
                    }
                }

                Section {
                    visible: Account.conflict

                    Heading {
                        text: qsTr("Changed on two devices")
                    }
                    Paragraph {
                        text: qsTr("One of your computers has a list of devices that doesn't fit this one. Usually two of your devices changed the account at the same time.")
                    }
                    Paragraph {
                        text: qsTr("It is on: %1").arg(Account.conflictWith.join(", "))
                    }
                    PageButton {
                        objectName: "merge"
                        text: qsTr("Compare the changes")
                        onClicked: go("merge")
                    }
                }

                Heading {
                    text: qsTr("Devices in the account")
                }
                Repeater {
                    // The length, so that news about a device doesn't take the focus from its button
                    model: devices.length
                    RowLayout {
                        readonly property var device: devices[index] || {}
                        spacing: 10

                        ColumnLayout {
                            spacing: 2
                            Paragraph {
                                font.bold: true
                                text: device.name || qsTr("Without a name")
                                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                            }
                            Paragraph {
                                text: device.self ? qsTr("This device") :
                                      device.kind === "client" ? qsTr("Device that can control your computers") :
                                      device.kind !== "host" ? qsTr("Another kind of device. Update the app to see more.") :
                                      device.confirmed ? qsTr("Computer you can control. Up to date.") : qsTr("Computer you can control. Not up to date yet.")
                            }
                            Paragraph {
                                visible: device.otherCertificate === true
                                text: qsTr("In the list of computers there is an older entry for it, with another identity. If you installed that computer again, delete that entry: the new one then appears by itself. If you did not, someone may be posing as it.")
                            }
                        }
                        PageButton {
                            objectName: "remove" + index
                            visible: !device.self
                            text: qsTr("Remove")
                            Accessible.name: qsTr("Remove") + " " + device.name
                            onClicked: {
                                removing = device
                                go("remove")
                            }
                        }
                    }
                }

                Heading {
                    visible: unconfirmed.length > 0
                    text: qsTr("Not up to date yet")
                }
                Repeater {
                    model: unconfirmed.length
                    RowLayout {
                        readonly property var computer: unconfirmed[index] || {}
                        spacing: 10

                        Paragraph {
                            text: (computer.removed ?
                                       qsTr("\"%1\" was removed, but doesn't know it yet. Until it is on and has the new list, it still lets in the devices it knew, also removed ones. The app tries to tell it each time you open the list of computers, even if you hide this notice.") :
                                       qsTr("\"%1\" doesn't have the newest list of devices yet. Until it is on and has it, it still lets in devices that you removed.")).arg(computer.name || "") +
                                  " " + hostProblem(computer.code || "", computer.removed === true)
                        }
                        PageButton {
                            objectName: "dismiss" + index
                            visible: computer.removed === true
                            text: qsTr("Hide")
                            Accessible.name: qsTr("Hide") + " " + computer.name
                            onClicked: Account.dismiss(computer.key)
                        }
                    }
                }
            }

            // Adding another device
            Section {
                visible: step === "add"

                Heading {
                    text: qsTr("Add a computer or device")
                }
                Paragraph {
                    visible: joinState === "connecting"
                    text: qsTr("Getting a code… If this takes long, check the internet connection of this device.")
                }

                Paragraph {
                    visible: (joinState === "code" || joinState === "compare") && unreached !== ""
                    text: unreached
                }
                Paragraph {
                    visible: joinState === "code"
                    text: qsTr("On a computer that you want to control, choose \"This computer\" at the top of the app, open \"Troubleshooting\" and look for Account. On any other device, open Account in the settings of the app. Then type this code there:")
                }
                Label {
                    objectName: "code"
                    visible: joinState === "code"
                    Layout.alignment: Qt.AlignHCenter
                    text: Account.join.code || ""
                    font.pointSize: 24
                    font.bold: true
                }
                Paragraph {
                    visible: joinState === "code"
                    text: qsTr("Valid for %1. Show it to nobody else.").arg(Math.floor(secondsLeft / 60) + ":" + String(secondsLeft % 60).padStart(2, "0"))
                }

                Paragraph {
                    visible: joinState === "opening"
                    text: qsTr("A device used the code. Connecting to it…")
                }

                Paragraph {
                    visible: joinState === "compare"
                    text: (Account.join.kind === "host" ? qsTr("The computer \"%1\" wants to join. Does it show these same digits?") :
                                                          qsTr("The device \"%1\" wants to join and control your computers. Does it show these same digits?")).arg(Account.join.name || "")
                }
                Label {
                    objectName: "digits"
                    visible: joinState === "compare"
                    Layout.alignment: Qt.AlignHCenter
                    text: digits(Account.join.digits)
                    font.pointSize: 32
                    font.bold: true
                }
                Paragraph {
                    visible: joinState === "compare" && Boolean(Account.join.replaces)
                    text: qsTr("It is already in the account as \"%1\". The new entry replaces that one.").arg(Account.join.replaces || "")
                }
                Paragraph {
                    visible: joinState === "compare"
                    text: qsTr("If they are the same, confirm it on that device and type your five words here. If not, cancel: someone else may have used the code.")
                }
                SecretField {
                    id: approveWords
                    objectName: "approveWords"
                    visible: step === "add" && joinState === "compare"
                    placeholderText: qsTr("Your five words")
                    onEntered: Account.approve(text)
                }

                Paragraph {
                    visible: joinState === "approved"
                    text: (Account.join.adding ? qsTr("\"%1\" is being added. Leave it on: in a moment it appears in the list of computers.") :
                           Account.join.kind === "host" ? qsTr("\"%1\" is in your account. You find it in the list of computers.") :
                                                          qsTr("\"%1\" is in your account and can control your computers.")).arg(Account.join.name || "")
                }
                Paragraph {
                    visible: joinState === "failed"
                    text: failure(Account.join.reason)
                }

                Buttons {
                    PageButton {
                        objectName: "approve"
                        visible: joinState === "compare"
                        highlighted: true
                        text: qsTr("They are the same, add it")
                        onClicked: Account.approve(approveWords.text)
                    }
                    PageButton {
                        objectName: "newCode"
                        visible: joinState === "failed"
                        highlighted: true
                        text: qsTr("New code")
                        onClicked: Account.showCode()
                    }
                    PageButton {
                        objectName: "addBack"
                        enabled: !Account.busy || joinState === "connecting"
                        text: joinState === "approved" ? qsTr("Done") : joinState === "failed" ? qsTr("Back") : qsTr("Cancel")
                        onClicked: back()
                    }
                }
            }

            // Adding this device
            Section {
                visible: step === "join"

                Heading {
                    text: qsTr("Add this device to your account")
                }
                Paragraph {
                    visible: joinState === ""
                    text: qsTr("On a device that is already in your account, open Account in the settings, choose \"Add a computer or device\" and type here the code that it shows.")
                }
                SecretField {
                    id: joinCode
                    objectName: "joinCode"
                    visible: step === "join" && joinState === ""
                    inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhPreferUppercase
                    placeholderText: qsTr("Code, such as %1").arg("7KQM-4XWT-9RBC-2HNP-VD5E")
                    onEntered: Account.enterCode(text)
                }

                Paragraph {
                    visible: joinState === "looking"
                    text: qsTr("Looking for the other device…")
                }

                Paragraph {
                    visible: joinState === "compare"
                    text: qsTr("Does the other device show these same digits?")
                }
                Label {
                    visible: joinState === "compare"
                    Layout.alignment: Qt.AlignHCenter
                    text: digits(Account.join.digits)
                    font.pointSize: 32
                    font.bold: true
                }
                Paragraph {
                    visible: joinState === "compare"
                    text: qsTr("If not, cancel: someone else may have used the code.")
                }

                Paragraph {
                    visible: joinState === "waiting"
                    text: qsTr("Now type your five words on the other device.")
                }
                Paragraph {
                    visible: joinState === "joined"
                    text: qsTr("This device is in your account. Your computers appear in the list when they are on.")
                }
                Paragraph {
                    visible: joinState === "failed"
                    text: failure(Account.join.reason)
                }

                Buttons {
                    PageButton {
                        objectName: "enterCode"
                        visible: joinState === ""
                        highlighted: true
                        text: qsTr("Continue")
                        onClicked: Account.enterCode(joinCode.text)
                    }
                    PageButton {
                        objectName: "confirmDigits"
                        visible: joinState === "compare"
                        highlighted: true
                        text: qsTr("They are the same")
                        onClicked: Account.confirmDigits()
                    }
                    PageButton {
                        objectName: "tryAgain"
                        visible: joinState === "failed"
                        highlighted: true
                        text: qsTr("Type another code")
                        onClicked: Account.cancelJoin()
                    }
                    PageButton {
                        id: joinBack
                        objectName: "joinBack"
                        text: joinState === "joined" ? qsTr("Done") : joinState === "failed" ? qsTr("Back") : qsTr("Cancel")
                        onClicked: back()
                    }
                }
            }

            // Recovery
            Section {
                visible: step === "recover"

                Heading {
                    text: qsTr("Get your account back")
                }
                Paragraph {
                    text: qsTr("You need the recovery code from your sheet, your five words, and one of your computers turned on and connected to the internet. If one of your devices still works, don't use this: add this device from there.")
                }
                SecretField {
                    id: recoverCode
                    objectName: "recoverCode"
                    inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhPreferUppercase
                    placeholderText: qsTr("Recovery code")
                    onEntered: recoverWords.forceActiveFocus(Qt.TabFocusReason)
                }
                SecretField {
                    id: recoverWords
                    objectName: "recoverWords"
                    placeholderText: qsTr("Your five words")
                    onEntered: Account.recover(recoverCode.text, text)
                }
                Buttons {
                    PageButton {
                        objectName: "recoverNow"
                        highlighted: true
                        text: qsTr("Get it back")
                        onClicked: Account.recover(recoverCode.text, recoverWords.text)
                    }
                    PageButton {
                        text: qsTr("Cancel")
                        onClicked: back()
                    }
                }
            }

            // Removing a device
            Section {
                visible: step === "remove"

                Heading {
                    text: qsTr("Remove \"%1\"?").arg(removing.name || "")
                }
                Paragraph {
                    text: removing.kind === "host" ?
                              qsTr("The devices that the account added there can then no longer control this computer, and what they are using now ends. Devices paired with a PIN still can.") :
                              qsTr("This device can then no longer control your computers. If it is using one now, that ends.")
                }
                Paragraph {
                    text: qsTr("Your words stay the same, but you get a new recovery code to keep. If you want to change your words too, do it afterwards.")
                }
                SecretField {
                    id: removeWords
                    objectName: "removeWords"
                    placeholderText: qsTr("Your five words")
                    onEntered: Account.remove(removing.key, text)
                }
                Buttons {
                    PageButton {
                        objectName: "removeNow"
                        highlighted: true
                        text: qsTr("Remove")
                        onClicked: Account.remove(removing.key, removeWords.text)
                    }
                    PageButton {
                        text: qsTr("Cancel")
                        onClicked: back()
                    }
                }
            }

            // New words
            Section {
                visible: step === "words"

                Heading {
                    text: qsTr("Get new words")
                }
                Paragraph {
                    text: qsTr("Do this if someone may know your words. You get five new ones and a new recovery code. Have paper and a pen at hand.")
                }
                SecretField {
                    id: oldWords
                    objectName: "oldWords"
                    placeholderText: qsTr("The five words you have now")
                    onEntered: Account.changeWords(text)
                }
                Buttons {
                    PageButton {
                        objectName: "wordsNow"
                        highlighted: true
                        text: qsTr("Continue")
                        onClicked: Account.changeWords(oldWords.text)
                    }
                    PageButton {
                        text: qsTr("Cancel")
                        onClicked: back()
                    }
                }
            }

            // Two edits at once
            Section {
                visible: step === "merge"

                Heading {
                    text: qsTr("Compare the changes")
                }
                Paragraph {
                    visible: questions.length === 0
                    text: qsTr("Type your words, so that the app can check that the other list is really yours. It then asks you about each difference.")
                }
                Paragraph {
                    visible: questions.length > 0
                    text: qsTr("Answer for each device. If you don't know one, don't keep it, and get new words afterwards.")
                }
                Repeater {
                    model: questions.length
                    ColumnLayout {
                        readonly property var question: questions[index] || {}
                        spacing: 2

                        Paragraph {
                            text: (question.replaces ? qsTr("\"%1\" joined the account again, in place of \"%2\". Did you do that?") :
                                   question.added && question.kind === "host" ? qsTr("The computer \"%1\" was added on another device. Keep it?") :
                                   question.added ? qsTr("The device \"%1\" was added on another device and could control your computers. Keep it?") :
                                                    qsTr("\"%1\" was removed on another device. Keep it anyway?"))
                                      .replace(/%[12]/g, mark => mark === "%1" ? question.name : question.replaces)
                        }
                        RowLayout {
                            RadioButton {
                                objectName: "keep" + index
                                enabled: !Account.busy
                                font.pointSize: 12
                                checked: question.stays === true
                                text: qsTr("Yes")
                                Accessible.name: text + ", " + question.name
                                onClicked: Account.answer(question.key, true)
                                Keys.onReturnPressed: clicked()
                                Keys.onEnterPressed: clicked()
                            }
                            RadioButton {
                                objectName: "drop" + index
                                enabled: !Account.busy
                                font.pointSize: 12
                                checked: question.stays === false
                                text: qsTr("No")
                                Accessible.name: text + ", " + question.name
                                onClicked: Account.answer(question.key, false)
                                Keys.onReturnPressed: clicked()
                                Keys.onEnterPressed: clicked()
                            }
                        }
                    }
                }
                SecretField {
                    id: mergeWords
                    objectName: "mergeWords"
                    placeholderText: qsTr("The five words you know on this device")
                    onEntered: theirWords.forceActiveFocus(Qt.TabFocusReason)
                }
                SecretField {
                    id: theirWords
                    objectName: "theirWords"
                    placeholderText: qsTr("The other five words, only if you changed them on another device")
                    onEntered: Account.merge(mergeWords.text, text)
                }
                Buttons {
                    PageButton {
                        objectName: "mergeNow"
                        highlighted: true
                        text: qsTr("Continue")
                        onClicked: Account.merge(mergeWords.text, theirWords.text)
                    }
                    PageButton {
                        text: qsTr("Cancel")
                        onClicked: back()
                    }
                }
            }
        }
    }

    function digits(six) {
        return six ? six.slice(0, 3) + " " + six.slice(3) : ""
    }

    NavigableMessageDialog {
        id: leaveDialog
        objectName: "leaveDialog"
        standardButtons: Dialog.Yes | Dialog.No
        text: qsTr("Leave the account on this device? Your other devices keep it.") + "\n\n" +
              qsTr("Your computers still let this device in. To stop that, remove it on another device instead.") +
              (!hasComputer && accountState === "member" ? "\n\n" + qsTr("If no other device has it, the account is then gone.") :
               (accountState === "member" || accountState === "maybe_removed") && !devices.some(device => device.kind === "client" && !device.self) ?
                   "\n\n" + qsTr("No other device of yours can change the account. Without this one, only the recovery code together with your five words gets it back.") : "") +
              // A computer that doesn't know this device may have a newer list than this one
              (Account.hiddenUnconfirmed || unconfirmed.some(computer => computer.code !== "unknown_sender") ? "\n\n" + qsTr("Some of your computers may not have the newest list yet. If you leave, this device stops sending it to them. Until another device of yours does, they still let in devices that you removed.") : "")
        // Some systems put Yes last, where the keys start. Once more at the end, as the dialog has that focus while it fades in again
        onOpened: footer.standardButton(Dialog.No).forceActiveFocus(Qt.TabFocusReason)
        onAboutToHide: footer.standardButton(Dialog.No).forceActiveFocus()
        onAccepted: Account.leave()
    }
}
