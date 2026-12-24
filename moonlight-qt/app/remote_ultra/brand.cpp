#include "brand.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>

QString Brand::optional(const char* key)
{
    static const QJsonObject brand = [] {
        QFile file(":/remote_ultra/brand.json");
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
    }();

    return brand.value(QLatin1String(key)).toString();
}

QString Brand::value(const char* key)
{
    const QString value = optional(key);
    if (value.isEmpty()) {
        qFatal("brand.json has no %s", key);
    }
    return value;
}

QString Brand::rename(QString text)
{
    // Case endings ("Moonlightu", "Moonlightot") go with the old name: they would not fit another one. Only Latin
    // letters: Japanese, Chinese or Thai text follows the name without a space.
    static const QRegularExpression names("(?:Moonlight|Sunshine)\\p{Latin}*");
    return text.replace(names, value("name"));
}

void Brand::setApplicationNames()
{
    // macOS names the settings after the domain: our id backwards
    QStringList domain = value("id").split('.');
    std::reverse(domain.begin(), domain.end());

    QCoreApplication::setOrganizationName(value("name"));
    QCoreApplication::setOrganizationDomain(domain.join('.'));
    QCoreApplication::setApplicationName(value("name"));
}

// Texts about something that belongs to the Moonlight project. By their English source, which no translation changes.
static bool meansStock(const QString& source)
{
    static const QStringList others {
        "Moonlight Internet Hosting Tool",
        "Moonlight's connection testing servers",
        "Moonlight help",
    };
    return std::any_of(others.begin(), others.end(), [&](const QString& other) { return source.contains(other); });
}

bool BrandTranslator::load(const QString& file)
{
    (void)QTranslator::load(file);
    (void)m_OwnTexts.load(":/remote_ultra/" + QFileInfo(file).fileName());
    return true;
}

bool BrandTranslator::isEmpty() const
{
    return false; // Qt skips an empty translator, as English is
}

QString BrandTranslator::translate(const char* context, const char* sourceText, const char* disambiguation, int n) const
{
    QString translation = m_OwnTexts.translate(context, sourceText, disambiguation, n);
    if (translation.isEmpty()) {
        translation = QTranslator::translate(context, sourceText, disambiguation, n);
    }
    const QString source = QString::fromUtf8(sourceText);
    if (!(source.contains("Moonlight") || source.contains("Sunshine")) || meansStock(source)) {
        return translation; // empty without one: Qt then uses the source
    }
    return Brand::rename(translation.isEmpty() ? source : translation);
}
