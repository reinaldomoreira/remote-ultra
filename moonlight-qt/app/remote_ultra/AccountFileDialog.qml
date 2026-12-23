import QtQuick 2.15
import QtQuick.Dialogs

// Where to save the recovery sheet
FileDialog {
    signal chosen(url file)

    function show(file) {
        selectedFile = file
        open()
    }

    fileMode: FileDialog.SaveFile
    defaultSuffix: "txt"
    nameFilters: ["*.txt"]
    onAccepted: chosen(selectedFile)
}
