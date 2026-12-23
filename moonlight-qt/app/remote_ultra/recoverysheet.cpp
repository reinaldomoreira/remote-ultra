#include "recoverysheet.h"
#include "brand.h"

#include <QDir>
#include <QtDebug>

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

QString RecoverySheet::save(const QString& folder, const QDate& date, const QString& text)
{
    if (folder.isEmpty() || !QDir().mkpath(folder)) {
        return {};
    }
    const QString name = QDir(folder).filePath(Brand::value("slug") + "-recovery-" + date.toString(Qt::ISODate));
    QString path = name + ".txt";
    for (int i = 2; i < 100 && QFileInfo::exists(path); i++) {
        path = name + "-" + QString::number(i) + ".txt";
    }
    if (!createForOwner(path)) {
        qWarning() << "Unable to create the file of the recovery sheet";
        return {};
    }
    QFile file(path);
    const QByteArray bytes = text.toUtf8();
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text) || file.write(bytes) != bytes.size() || !file.flush()) {
        qWarning() << "Unable to write the recovery sheet:" << file.errorString();
        file.remove();
        return {};
    }
    return path;
}
