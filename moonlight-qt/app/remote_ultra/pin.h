#pragma once

#include "backend/nvcomputer.h"

#include <QWriteLocker>

#include <optional>

// Nothing if the computer has another certificate, which stays. Otherwise whether this one is new to it: only then is there a
// change to announce, as an announced computer that is offline is asked for through the account again, which ends here
inline std::optional<bool> pinCertificate(NvComputer& computer, const QSslCertificate& certificate)
{
    QWriteLocker lock(&computer.lock);
    if (computer.serverCert == certificate) {
        return false;
    }
    if (!computer.serverCert.isNull()) {
        return std::nullopt;
    }
    computer.serverCert = certificate;
    return true;
}
