import QtQuick 2.15
import QtQuick.Dialogs

// Where to save the recovery sheet
FileDialog {
    signal chosen(url file)

    // False if it can't open
    function show(file) {
        try {
            selectedFile = file
        } catch (error) {
            return false // before Qt 6.3 it can't take a name, and offers a file that is there
        }
        open()
        return visible
    }

    parentWindow: window
    fileMode: FileDialog.SaveFile
    defaultSuffix: "txt"
    nameFilters: ["*.txt"]
    onAccepted: chosen(selectedFile)
}
