#include "clipboardsdl3.h"

#if !defined(Q_OS_WIN32) && !defined(Q_OS_MACOS)

#include "SDL_compat.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QStandardPaths>

#include <dlfcn.h>
#include <string.h>

#include <iterator>
#include <memory>
#include <utility>

// The largest X11 request is 16 MiB with its header. SDL sends an item as one, and a larger one ends the process.
#define MAX_X11_BYTES (ClipboardData::MAX_BODY_BYTES - 1024)

namespace
{
    // From SDL3/SDL_clipboard.h: the headers of SDL2 and SDL3 don't mix
    struct Sdl3
    {
        const void* (*GetCurrentVideoDriver)() = nullptr; // a string
        char** (*GetClipboardMimeTypes)(size_t* count) = nullptr;
        void* (*GetClipboardData)(const char* mimeType, size_t* size) = nullptr;
        bool (*SetClipboardData)(const void* (*callback)(void*, const char*, size_t*), void (*cleanup)(void*),
                                 void* userdata, const char* const* mimeTypes, size_t count) = nullptr;
        void (*free)(void* memory) = nullptr;
        bool isLoaded = false;

        Sdl3()
        {
            // Only the copy that sdl2-compat has already loaded: with the real SDL2 there is none
            void* library = dlopen("libSDL3.so.0", RTLD_NOW | RTLD_NOLOAD);
            isLoaded = library != nullptr &&
                       resolve(library, "SDL_GetCurrentVideoDriver", GetCurrentVideoDriver) &&
                       resolve(library, "SDL_GetClipboardMimeTypes", GetClipboardMimeTypes) &&
                       resolve(library, "SDL_GetClipboardData", GetClipboardData) &&
                       resolve(library, "SDL_SetClipboardData", SetClipboardData) &&
                       resolve(library, "SDL_free", free);
        }

        template<typename T>
        static bool resolve(void* library, const char* name, T& function)
        {
            function = reinterpret_cast<T>(dlsym(library, name));
            return function != nullptr;
        }
    };

    const Sdl3& sdl3()
    {
        static const Sdl3 functions;
        return functions;
    }

    // Random, in a directory of the user that the system empties when the login ends. Empty if there is none.
    QByteArray loginSecret()
    {
        constexpr int SIZE = 32;
        const QString directory = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
        if (directory.isEmpty()) {
            return QByteArray();
        }

        QFile file(QDir(directory).filePath("moonlight-clipboard-key"));
        if (file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            QByteArray secret(SIZE, Qt::Uninitialized);
            QRandomGenerator::system()->generate(secret.begin(), secret.end());
            file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
            return file.write(secret) == SIZE && file.flush() ? secret : QByteArray();
        }
        const QByteArray secret = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        return secret.size() == SIZE ? secret : QByteArray();
    }

    // What SDL asks for when another app pastes
    const void* provide(void* userdata, const char* mimeType, size_t* size)
    {
        static const QByteArray marker("1");
        const QByteArray& data = strcmp(mimeType, ClipboardData::MARKER_FORMAT) == 0 ? marker : *static_cast<QByteArray*>(userdata);
        *size = size_t(data.size());
        return data.constData();
    }

    void discard(void* userdata)
    {
        delete static_cast<QByteArray*>(userdata);
    }
}

bool Sdl3Clipboard::isSupported()
{
    const char* driver = SDL_GetCurrentVideoDriver();
    if (driver == nullptr || (strcmp(driver, "x11") != 0 && strcmp(driver, "wayland") != 0)) {
        qInfo() << "Clipboard not shared: no X11 or Wayland session, SDL uses" << driver;
        return false;
    }
    if (!sdl3().isLoaded || sdl3().GetCurrentVideoDriver() == nullptr) {
        qInfo() << "Clipboard not shared: it needs SDL3, and this system has the original SDL2";
        return false;
    }
    return true;
}

QList<QUrl> Sdl3Clipboard::urls()
{
    if (!isSupported()) {
        return {};
    }
    size_t size = 0;
    void* data = sdl3().GetClipboardData("text/uri-list", &size);
    QMimeData mime;
    mime.setData("text/uri-list", QByteArray(static_cast<const char*>(data), int(qMin<size_t>(size, ClipboardData::MAX_BODY_BYTES))));
    sdl3().free(data);
    return mime.urls();
}

Sdl3Clipboard::Sdl3Clipboard(std::function<void()> onChange) :
    m_OnChange(std::move(onChange))
{
    SDL_AddEventWatch(onEvent, this);
}

Sdl3Clipboard::~Sdl3Clipboard()
{
    SDL_DelEventWatch(onEvent, this);
}

int Sdl3Clipboard::onEvent(void* self, SDL_Event* event)
{
    if (event->type == SDL_CLIPBOARDUPDATE) {
        auto clipboard = static_cast<Sdl3Clipboard*>(self);
        clipboard->m_Dirty = true;
        clipboard->m_OnChange();
    }
    return 1;
}

qint64 Sdl3Clipboard::changeCount()
{
    if (!m_Dirty.exchange(false)) {
        return m_ChangeCount;
    }

    QStringList formats;
    size_t count = 0;
    if (char** names = sdl3().GetClipboardMimeTypes(&count)) {
        for (size_t i = 0; i < count; i++) {
            formats.append(QString::fromUtf8(names[i]));
        }
        sdl3().free(names);
    }

    std::optional<ClipboardItem> item = ClipboardData::fromFormats(formats, [](const char* format) {
        size_t size = 0;
        void* data = sdl3().GetClipboardData(format, &size);
        // Enough over the limit for encode() to refuse it, even after fromUtf8() drops a BOM of 3 bytes
        const QByteArray bytes(static_cast<const char*>(data), int(qMin<size_t>(size, ClipboardData::MAX_BODY_BYTES + 4)));
        sdl3().free(data);
        return bytes;
    });

    // On X11 the content can already be another app's while the formats are still those of the one before: a password
    // without its hint. One more request makes sure that the formats asked for earlier have arrived.
    if (item) {
        sdl3().free(sdl3().GetClipboardData("TARGETS", &count));
        if (m_Dirty) {
            m_Hash.clear();
            m_Item.reset();
            return ++m_ChangeCount; // the event of that change brings us back here
        }
    }

    // shortcut: two passwords in a row look the same, so a host item waiting for focus may replace the second.
    // Hash them too if that matters.
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(item ? item->text.toUtf8() + item->png : formats.join('\n').toUtf8() + '\0');
    if (hash.result() != m_Hash) {
        m_Hash = hash.result();
        m_Item = std::move(item);
        m_ChangeCount++;
    }
    return m_ChangeCount;
}

std::optional<ClipboardItem> Sdl3Clipboard::takeItem()
{
    return std::exchange(m_Item, std::nullopt);
}

QByteArray Sdl3Clipboard::identity() const
{
    static const QByteArray secret = loginSecret();
    return secret.isEmpty() || m_Hash.isEmpty()
               ? QByteArray()
               : QMessageAuthenticationCode::hash(m_Hash, secret, QCryptographicHash::Sha256).toHex();
}

bool Sdl3Clipboard::write(const ClipboardItem& item)
{
    static const char* const textFormats[] = { ClipboardData::MARKER_FORMAT, "text/plain;charset=utf-8", "text/plain",
                                               "UTF8_STRING", "TEXT", "STRING" };
    static const char* const imageFormats[] = { ClipboardData::MARKER_FORMAT, "image/png" };

    const bool isText = item.png.isEmpty();
    auto data = std::make_unique<QByteArray>(isText ? item.text.toUtf8() : item.png);
    if (data->size() > MAX_X11_BYTES) {
        qWarning() << "Clipboard item from the host is over the size limit of X11";
        return false;
    }

    // SDL owns the data from here on, even if it fails
    if (!sdl3().SetClipboardData(provide, discard, data.release(), isText ? textFormats : imageFormats,
                                 isText ? std::size(textFormats) : std::size(imageFormats))) {
        qWarning() << "Failed to write the clipboard:" << SDL_GetError();
        return false;
    }
    return true;
}

#endif
