#pragma once

#include <QString>
#include <QTranslator>

// The product's own name. packaging/brand.json, built into the program, is the only place that holds it.
namespace Brand
{
    QString value(const char* key);

    // One that may be empty, which turns off what needs it
    QString optional(const char* key);

    // Puts our name where text says Moonlight or Sunshine
    QString rename(QString text);

    // Gives this program its own settings, cache and lock files. Call it before anything uses them.
    void setApplicationNames();
}

// The app's translator, English included, with our own texts and with our name in upstream's that mean this product
class BrandTranslator : public QTranslator
{
public:
    // True without a translation too: English texts need our name as well
    bool load(const QString& file);

    bool isEmpty() const override;
    QString translate(const char* context, const char* sourceText,
                      const char* disambiguation = nullptr, int n = -1) const override;

private:
    QTranslator m_OwnTexts; // those that upstream's file lacks
};
