#pragma once

#include <QDate>
#include <QString>

namespace RecoverySheet
{
    // Writes the text to a new file in that folder, which only its owner can read. Returns its path, or nothing if that failed
    QString save(const QString& folder, const QDate& date, const QString& text);
}
