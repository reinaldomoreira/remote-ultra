import QtQml 2.15

// Stands in for Account in tst_accountpages.cpp: the test sets the state, and reads what the pages called
QtObject {
    property bool available: true
    property bool busy: false
    property string state: "none"
    property var devices: []
    property var unconfirmed: []
    property bool hiddenUnconfirmed: false
    property var join: ({})
    property bool conflict: false
    property var conflictWith: []
    property string doubtedBy: ""
    property var questions: []
    property string unsavedCode: ""
    property var notices: []

    property var calls: []

    signal changed()
    signal finished(string code)
    signal sheetMade(string words, string recoveryCode)
    signal removed()

    function note(name, ...values) {
        calls.push([name, ...values].join(" "))
    }

    function refresh() { note("refresh") }
    function create() { note("create") }
    function showCode() { note("showCode") }
    function approve(words) { note("approve", words) }
    function enterCode(code) { note("enterCode", code) }
    function confirmDigits() { note("confirmDigits") }
    function cancelJoin() { note("cancelJoin"); join = {} }
    function recover(code, words) { note("recover", code, words) }
    function remove(key, words) { note("remove", key, words) }
    function changeWords(words) { note("changeWords", words) }
    function confirmWords(kept) { note("confirmWords", kept) }
    function confirmSheet() { note("confirmSheet"); unsavedCode = ""; changed() }
    function noticed(notice) { note("noticed", notice.name); notices = notices.slice(1) }
    function sheetFile() { return "file:///C:/Users/Maria/Downloads/remote-ultra-recovery-2026-12-23.txt" }
    function saveSheet(file, text) { note("saveSheet", file); return "C:\\Users\\Maria\\Downloads\\remote-ultra-recovery-2026-12-23.txt" }
    function dismiss(key) { note("dismiss", key) }
    function leave() { note("leave") }
    function answer(key, stays) { note("answer", key, stays) }
    function merge(words, theirWords) { note("merge", words, theirWords) }
}
