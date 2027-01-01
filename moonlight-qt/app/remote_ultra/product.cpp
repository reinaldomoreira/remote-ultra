#include "product.h"
#include "brand.h"

#include <QDir>
#include <QFileInfo>
#include <QtQml>

Product::Product(QObject* parent)
    : QObject(parent)
{
}

void Product::registerType()
{
    qmlRegisterSingletonType<Product>("Product", 1, 0, "Product",
                                      [](QQmlEngine*, QJSEngine*) -> QObject* {
                                          return new Product();
                                      });
}

QString Product::findWindowsHost(const QString& servicePath, const QString& programFiles)
{
    // Elsewhere, ordinary users may be able to replace the program
    const QString service = QDir::cleanPath(QDir::fromNativeSeparators(QString(servicePath).remove('"')));
    const QString helper = "/tools/sunshinesvc.exe";
    if (programFiles.isEmpty() || !service.endsWith(helper, Qt::CaseInsensitive) ||
            !service.startsWith(QDir::cleanPath(QDir::fromNativeSeparators(programFiles)) + '/', Qt::CaseInsensitive)) {
        return QString();
    }

    const QString folder = service.chopped(helper.size());
    return QFileInfo(folder + "/sunshine.exe").isFile() ? folder : QString();
}

bool Product::isLinuxHost(const QString& clientDir, const QString& hostPath, const QString& unitPath)
{
    // A unit in the user's folder comes first for systemd, and Sunshine's AppImage puts one there
    return unitPath.startsWith("/usr/lib/systemd/user/") && clientDir.startsWith("/opt/" + Brand::value("slug") + '/') &&
            QFileInfo(hostPath).isExecutable();
}

QString Product::homepage() const
{
    return Brand::value("homepage");
}
