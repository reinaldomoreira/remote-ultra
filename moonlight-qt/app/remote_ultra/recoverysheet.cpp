#include "recoverysheet.h"
#include "brand.h"

#include <QDir>
#include <QUuid>
#include <QtDebug>

#include <filesystem>

#ifdef Q_OS_WIN32
#include <qt_windows.h>
#include <sddl.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

// Fails if there is one with that name
static bool createForOwner(const QString& path)
{
#ifdef Q_OS_WIN32
    // Nothing from the folder, whose permissions may let others read
    SECURITY_ATTRIBUTES attributes { sizeof(attributes), nullptr, FALSE };
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;OW)", SDDL_REVISION_1, &attributes.lpSecurityDescriptor, nullptr)) {
        return false;
    }
    const HANDLE file = CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()), GENERIC_WRITE, 0, &attributes, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    LocalFree(attributes.lpSecurityDescriptor);
    return file != INVALID_HANDLE_VALUE && CloseHandle(file);
#else
    const int file = open(QFile::encodeName(path).constData(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
    return file >= 0 && close(file) == 0;
#endif
}

QString RecoverySheet::newFile(const QString& folder, const QDate& date)
{
    const QString name = QDir(folder).filePath(Brand::value("slug") + "-recovery-" + date.toString(Qt::ISODate));
    QString path = name + ".txt";
    for (int i = 2; i < 100 && QFileInfo::exists(path); i++) {
        path = name + "-" + QString::number(i) + ".txt";
    }
    return path;
}

bool RecoverySheet::save(const QString& path, const QString& text)
{
    if (path.isEmpty()) {
        return false;
    }
    // A new file, as one that is there may be open to others
    const QString temporary = path + "." + QUuid::createUuid().toString(QUuid::Id128) + ".tmp";
    if (!createForOwner(temporary)) {
        qWarning() << "Unable to create the file of the recovery sheet";
        return false;
    }
    QFile file(temporary);
    const QByteArray bytes = text.toUtf8();
    bool saved = file.open(QIODevice::WriteOnly | QIODevice::Text) && file.write(bytes) == bytes.size() && file.flush();
    file.close();
    if (saved) {
        std::error_code error;
        std::filesystem::rename(QFileInfo(temporary).filesystemFilePath(), QFileInfo(path).filesystemFilePath(), error);
        saved = !error;
    }
    if (!saved) {
        qWarning() << "Unable to write the recovery sheet";
        file.remove();
    }
    return saved;
}
