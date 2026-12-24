import QtQuick 2.15
import QtQuick.Controls 2.5
import QtQuick.Layouts 1.3

import Account 1.0
import SystemProperties 1.0

// What the account has to say on any page: how a change ended, who came or went, and the recovery sheet
Item {
    id: accountDialogs

    // Other launches only stream, and need no account
    readonly property var account: isGuiLaunch ? Account : null
    readonly property bool listOpen: isGuiLaunch && window.visible && stackView.currentItem instanceof PcView
    property bool started: false
    property bool newWordsInUse: true // false from the person's yes until they are
    property var messages: []
    readonly property var notices: account ? account.notices : []

    onListOpenChanged: {
        if (!listOpen || !account.available) {
            return
        }
        account.refresh()
        if (!started && account.unsavedCode) {
            sheetDialog.show("", account.unsavedCode, true)
        }
        started = true
        next()
    }

    onNoticesChanged: next()

    function say(message) {
        messages.push(message)
        next()
    }

    function next() {
        if (!started || messageDialog.visible || noticeDialog.visible || sheetDialog.visible) {
            return
        }
        if (messages.length > 0) {
            messageDialog.text = messages.shift()
            messageDialog.open()
        }
        else if (notices.length > 0) {
            noticeDialog.notice = notices[0]
            noticeDialog.open()
        }
    }

    function noticeText(notice) {
        if (notice.what === "removed") {
            return qsTr("This device was removed from your account on another device. Your computers don't let it in any more, unless you pair it with them again.")
        }
        if (notice.what === "used_code") {
            return qsTr("After you added \"%1\", another device used the same code. Check that \"%1\" works. If it doesn't, or you don't know it, open Account in the settings, remove it and get new words.").arg(notice.name || "")
        }
        return (notice.kind === "host" ? qsTr("The computer \"%1\" was added to your account on another device.") :
                                         qsTr("The device \"%1\" was added to your account on another device. It can now control your computers.")).arg(notice.name || "") +
            "\n\n" + qsTr("If that was not you, open Account in the settings, remove it and then get new words.")
    }

    // A page that comes up behind one of these takes the keys
    function keepFocus() {
        if (stackView.activeFocus && sheetDialog.opened) {
            sheetDialog.focusStep()
        }
        else if (stackView.activeFocus && messageDialog.opened) {
            messageDialog.footer.itemAt(0).forceActiveFocus(Qt.TabFocusReason)
        }
        else if (stackView.activeFocus && noticeDialog.opened) {
            noticeLabel.forceActiveFocus(Qt.TabFocusReason)
        }
    }

    Connections {
        target: stackView
        function onActiveFocusChanged() {
            Qt.callLater(keepFocus)
        }
    }

    function problem(code) {
        switch (code) {
        case "bad_words":
            return qsTr("These are not five words of an account. Check the spelling, and leave a space between the words.")
        case "wrong_words":
            return account.state === "none" ?
                        qsTr("These words don't fit this recovery code, or somebody is interfering. Check both on your papers and try again.") :
                        qsTr("These are not the words of your account. Nothing was changed. Check them on your paper and try again.")
        case "bad_code":
            return qsTr("There is a mistake in the code. Check it and try again.")
        case "offline":
        case "no_answer":
            return qsTr("None of your computers answered. Turn one of them on, connect it to the internet and try again. If you have more than one recovery sheet, try the others too.")
        case "limited":
            return qsTr("Too many attempts. Wait a few minutes and try again.")
        case "no_mailbox":
            return qsTr("The account's server did not answer. Check the internet connection of this device and try again.")
        case "internet_off":
            return qsTr("The account needs the internet. In the settings, turn on \"Contact servers on the internet\" and try again.")
        case "busy":
            return qsTr("The app is still working on the last change. Wait a moment and try again.")
        case "joining":
            return qsTr("This device is being added to an account. Finish that, or cancel it, and try again.")
        case "unavailable":
            return qsTr("This version of the app has no account.")
        case "damaged":
            return qsTr("The account saved on this device can't be read. Open Account in the settings to leave it, then add this device again.")
        case "no_account":
            return qsTr("This device is not in an account any more. Open Account in the settings to add it again.")
        case "has_account":
            return qsTr("This device is already in an account. Leave that one first.")
        case "maybe_removed":
            return qsTr("One of your computers doesn't know this device any more, so nothing was changed. Open Account in the settings to see what to do.")
        case "rejoin":
            return qsTr("This device can't change the account any more. Leave the account here, then add this device again from another one.")
        case "merge_first":
            return qsTr("The account was changed on two devices at the same time. Choose \"Compare the changes\" first, then try again.")
        case "list_changed":
            return qsTr("The account was changed on another device at the same moment. Look at the list of devices and try again.")
        case "version_limit":
            return qsTr("This account can't be changed any more. Leave it on all your devices and create a new one.")
        case "this_device":
            return qsTr("This device can't remove itself. Leave the account here, or remove it on another device.")
        case "unknown_device":
            return qsTr("That device is not in the account any more. There is nothing to remove.")
        case "too_large":
            return qsTr("The account has no more space. Remove a device that you don't use and try again.")
        case "full":
            return qsTr("The account already has 32 devices, and no more fit. Remove one that you don't use and try again.")
        case "newer_format":
            return qsTr("A newer version of the app changed the account. Update the app on this device and try again.")
        case "not_saved":
            return qsTr("The change could not be saved on this device. Close the other windows of this app, check that the disk is not full and try again.")
        case "no_memory":
            return qsTr("There is not enough free memory. Close other programs and try again.")
        case "join_ended":
            return qsTr("That code is over. Get a new code and start again.")
        case "nothing_to_merge":
            return qsTr("There is nothing to compare now. If the notice stays, turn on all your computers and try again.")
        case "no_match":
            // conflictWith also names computers that are removed already
            const senders = account.unconfirmed.filter(computer => computer.code === "conflict" && !computer.removed).map(computer => computer.name)
            return qsTr("The words don't fit the other list. If you changed the words, type the old and the new ones.") +
                (senders.length > 0 ? " " + qsTr("If they are right, a computer sent a list that isn't yours. Remove it: %1").arg(senders.join(", ")) : "")
        case "undecided":
            return qsTr("The account was changed on another device. Answer the questions, then type the words again.")
        case "refused":
        case "malformed":
        case "unreadable":
            return qsTr("The change could not be made. Close the app, open it again and try once more.")
        }
        return qsTr("That did not work (%1). Try again.").arg(code)
    }

    Connections {
        target: account

        function onChanged() {
            // The computers answered: another device has replaced this code, and has the newer sheet
            if (sheetDialog.current && !sheetDialog.waiting && account.state !== "none" && account.unsavedCode !== sheetDialog.code) {
                const saved = sheetDialog.path
                sheetDialog.close()
                say(qsTr("Another device has made a newer recovery code than the one shown here. Keep the newer sheet, and destroy this one once Account in the settings shows all your computers as up to date.") + (saved ? "\n\n" + saved : ""))
            }
        }
        function onFinished(code) {
            const lost = !newWordsInUse
            newWordsInUse = true
            if (!code || code === "cancelled" || code === "removed") {
                return // the person did it, or `notices` tells
            }
            say(problem(code) + (lost ? "\n\n" + qsTr("The new words and the new recovery code are not valid: destroy them. The old ones still are.") : ""))
        }
        function onSheetMade(words, recoveryCode) {
            sheetDialog.show(words, recoveryCode, false)
        }
        function onRemoved() {
            sheetDialog.close() // `notices` tells the person
        }
    }

    NavigableMessageDialog {
        id: messageDialog
        imageSrc: "qrc:/res/baseline-help_outline-24px.svg"
        standardButtons: Dialog.Ok
        onClosed: Qt.callLater(next)
    }

    component DialogButton: Button {
        flat: true
        Keys.onReturnPressed: clicked()
        Keys.onEnterPressed: clicked()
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
        textFormat: Text.PlainText
        visible: text !== ""
    }

    component WordField: TextField {
        Layout.fillWidth: true
        inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
        Keys.onDownPressed: nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocusReason)
        Keys.onUpPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.TabFocusReason)
        Keys.onReturnPressed: nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocusReason)
        Keys.onEnterPressed: nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocusReason)
    }

    // It comes at any moment, so a key or click that was meant for something else must not close it
    NavigableDialog {
        id: noticeDialog
        objectName: "noticeDialog"

        property var notice: ({})

        closePolicy: Popup.NoAutoClose
        onOpened: noticeLabel.forceActiveFocus(Qt.TabFocusReason)
        onAboutToHide: noticeLabel.forceActiveFocus() // the next one starts with what had the keys last, until it has faded in
        onClosed: Qt.callLater(next)

        ColumnLayout {
            spacing: 12

            Paragraph {
                id: noticeLabel
                text: noticeText(noticeDialog.notice)
                Keys.onPressed: (event) => {
                    if ([Qt.Key_Tab, Qt.Key_Backtab, Qt.Key_Down, Qt.Key_Up, Qt.Key_Right, Qt.Key_Left].includes(event.key)) {
                        event.accepted = true
                        noticeButton.forceActiveFocus(Qt.TabFocusReason)
                    }
                }
            }
            DialogButton {
                id: noticeButton
                objectName: "noticeButton"
                Layout.alignment: Qt.AlignRight
                text: qsTr("OK")
                onClicked: {
                    noticeDialog.close()
                    account.noticed(noticeDialog.notice)
                }
            }
        }
    }

    Loader {
        id: fileDialog
        active: account !== null && account.available
        source: "AccountFileDialog.qml"
        Connections {
            target: fileDialog.item
            function onChosen(file) {
                if (sheetDialog.opened) { // it may have closed meanwhile, and has no code then
                    sheetDialog.saveTo(file)
                }
            }
        }
    }

    // Closes only when the person says that they have it: nothing shows the words again
    NavigableDialog {
        id: sheetDialog
        objectName: "sheetDialog"

        property string words
        property string code
        property bool again: false // after a restart
        property bool current: false // it is visible until it has faded out, and onChanged() may come before that
        property string path // of the saved file
        property url file
        property bool notSaved: false
        property bool wrong: false
        property string step: "code" // or "words", "check"
        property var asked: [0, 1] // which of the words
        // New words count only once the person has them
        readonly property bool waiting: words !== "" && account.busy
        readonly property bool replaces: account !== null && (account.devices.length > 1 || account.unconfirmed.length > 0)

        function show(newWords, newCode, afterRestart) {
            words = newWords
            code = newCode
            again = afterRestart
            current = true
            path = ""
            notSaved = false
            const first = Math.floor(Math.random() * 4)
            asked = [first, first + 1 + Math.floor(Math.random() * (4 - first))]
            go(words ? "words" : "code")
            open()
        }

        function go(to) {
            wrong = false
            step = to
            Qt.callLater(focusStep)
        }

        function focusStep() {
            (step === "words" ? wordsNext : step === "code" ? saveButton : firstWord).forceActiveFocus(Qt.TabFocusReason)
        }

        function check() {
            const right = words.split(" ")
            wrong = firstWord.text.trim().toLowerCase() !== right[asked[0]] || secondWord.text.trim().toLowerCase() !== right[asked[1]]
            if (wrong) {
                firstWord.forceActiveFocus(Qt.TabFocusReason)
            }
            else {
                done()
            }
        }

        function done() {
            newWordsInUse = !waiting
            close()
            account.confirmWords(true) // does nothing if none wait for it
            account.confirmSheet()
        }

        function cancel() {
            const saved = path
            close()
            account.confirmWords(false)
            say(qsTr("Nothing was changed. The old words are still valid.") + (saved ? "\n\n" + qsTr("Delete the file with the new recovery code, which is not valid:") + "\n" + saved : ""))
        }

        function save() {
            const file = account.sheetFile()
            // Where no dialog can open, the file goes to the folder that it would have started in
            if (!fileDialog.item || !fileDialog.item.show(file)) {
                saveTo(file)
            }
        }

        function saveTo(chosen) {
            file = chosen
            path = account.saveSheet(chosen,
                qsTr("%1: recovery code of your account").arg(Qt.application.name) + "\n" + new Date().toLocaleDateString(Qt.locale(), Locale.LongFormat) + "\n\n" +
                code + "\n\n" +
                qsTr("If you lose all your devices: install the app on a new one, open Account in the settings and choose \"I lost my devices\". It asks for this code and your five words, and one of your computers has to be on.") + "\n\n" +
                qsTr("Keep this sheet away from your computers, and the five words in another place: whoever has both can control your computers.") + "\n")
            notSaved = !path
            Qt.callLater(focusStep)
        }

        closePolicy: Popup.NoAutoClose
        title: step === "words" ? qsTr("Your five words") : step === "code" ? qsTr("Your recovery code") : qsTr("Check your paper")

        onOpened: focusStep()
        onAboutToHide: current = false
        onClosed: {
            words = ""
            code = ""
            firstWord.text = ""
            secondWord.text = ""
            Qt.callLater(next)
        }

        ColumnLayout {
            spacing: 12

            // The words
            Paragraph {
                visible: sheetDialog.step === "words"
                text: qsTr("Write these five words on paper now, in this order. You need them for every change to the account. They are shown only now, and nobody can give them to you again.")
            }
            Repeater {
                model: sheetDialog.step === "words" ? sheetDialog.words.split(" ") : []
                Label {
                    Layout.leftMargin: 20
                    text: (index + 1) + ".  " + modelData
                    font.pointSize: 18
                    font.bold: true
                }
            }
            Paragraph {
                visible: sheetDialog.step === "words" && sheetDialog.waiting
                text: qsTr("Keep the old words until the app has finished and shows the list of devices: only then are the new ones valid.")
            }

            // The code
            Paragraph {
                visible: sheetDialog.step === "code" && sheetDialog.again
                text: qsTr("The app was closed before you said that you have this code, so here it is again. The five words can't be shown again. If you don't have them, leave the account and create a new one.")
            }
            Paragraph {
                visible: sheetDialog.step === "code"
                text: qsTr("With this code and your five words you get the account back if you lose all your devices. Write it down, or save it as a file and print it.")
            }
            Label {
                visible: sheetDialog.step === "code"
                Layout.alignment: Qt.AlignHCenter
                text: sheetDialog.code
                font.pointSize: 18
                font.bold: true
            }
            Paragraph {
                visible: sheetDialog.step === "code"
                text: qsTr("Keep it away from this computer, and the words in another place: whoever has both can control your computers.")
            }
            Paragraph {
                visible: sheetDialog.step === "code" && sheetDialog.replaces
                text: qsTr("It replaces the recovery code you had. Keep the old sheet until Account in the settings shows all your computers as up to date.")
            }
            Paragraph {
                visible: sheetDialog.step === "code" && sheetDialog.path !== ""
                wrapMode: Text.WrapAnywhere
                text: qsTr("Saved:") + " " + sheetDialog.path
            }
            Paragraph {
                visible: sheetDialog.step === "code" && sheetDialog.path !== ""
                text: qsTr("Print it or copy it to a USB stick, then delete it from this computer. If the folder is copied to a cloud, such as OneDrive or iCloud, delete it there too, also from the trash.")
            }
            Paragraph {
                visible: sheetDialog.step === "code" && sheetDialog.notSaved
                text: qsTr("The file could not be saved. Write the code down.")
            }

            // Two of the words
            Paragraph {
                visible: sheetDialog.step === "check"
                text: qsTr("Type these two words from your paper.")
            }
            Paragraph {
                visible: sheetDialog.step === "check"
                text: qsTr("Word %1").arg(sheetDialog.asked[0] + 1)
            }
            WordField {
                id: firstWord
                objectName: "firstWord"
                visible: sheetDialog.step === "check"
                Accessible.name: qsTr("Word %1").arg(sheetDialog.asked[0] + 1)
            }
            Paragraph {
                visible: sheetDialog.step === "check"
                text: qsTr("Word %1").arg(sheetDialog.asked[1] + 1)
            }
            WordField {
                id: secondWord
                objectName: "secondWord"
                visible: sheetDialog.step === "check"
                Accessible.name: qsTr("Word %1").arg(sheetDialog.asked[1] + 1)
                Keys.onReturnPressed: sheetDialog.check()
                Keys.onEnterPressed: sheetDialog.check()
            }
            Paragraph {
                visible: sheetDialog.step === "check" && sheetDialog.wrong
                text: qsTr("That is not right. Check your paper, or go back and look at the words again.")
            }

            RowLayout {
                Layout.alignment: Qt.AlignRight

                DialogButton {
                    visible: sheetDialog.step === "words" && sheetDialog.waiting
                    text: qsTr("Cancel")
                    onClicked: sheetDialog.cancel()
                }
                DialogButton {
                    id: wordsNext
                    objectName: "wordsNext"
                    visible: sheetDialog.step === "words"
                    text: qsTr("I wrote them down")
                    onClicked: sheetDialog.go("code")
                }
                DialogButton {
                    visible: sheetDialog.step === "check" || sheetDialog.step === "code" && sheetDialog.words !== ""
                    text: qsTr("Back")
                    onClicked: sheetDialog.go(sheetDialog.step === "check" ? "code" : "words")
                }
                DialogButton {
                    id: saveButton
                    objectName: "saveButton"
                    visible: sheetDialog.step === "code"
                    text: !sheetDialog.path ? qsTr("Save as a file") : qsTr("Open to print")
                    onClicked: sheetDialog.path ? Qt.openUrlExternally(sheetDialog.file) : sheetDialog.save()
                }
                DialogButton {
                    objectName: "codeNext"
                    visible: sheetDialog.step === "code"
                    text: qsTr("I have the code")
                    onClicked: sheetDialog.words ? sheetDialog.go("check") : sheetDialog.done()
                }
                DialogButton {
                    objectName: "checkButton"
                    visible: sheetDialog.step === "check"
                    text: qsTr("Finish")
                    onClicked: sheetDialog.check()
                }
            }
        }
    }
}
