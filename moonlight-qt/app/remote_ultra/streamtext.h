#pragma once

#include <QString>

// The texts over the stream, all in one translation context of qml_pt_BR.ts.
// English for now: the overlay's font has no letters beyond ASCII. With one that has them, this class is only
// Q_DECLARE_TR_FUNCTIONS(StreamText).
class StreamText
{
public:
    static QString tr(const char* text)
    {
        return QString::fromUtf8(text);
    }
};
