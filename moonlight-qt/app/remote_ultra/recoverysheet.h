#pragma once

#include <QDate>
#include <QString>

namespace RecoverySheet
{
    // A path in that folder that no file has yet
    QString newFile(const QString& folder, const QDate& date);
    // Writes the text to that file, which only its owner can read. One that is there stays whole if it fails
    bool save(const QString& path, const QString& text);
}
