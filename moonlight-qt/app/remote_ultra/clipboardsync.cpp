#include "clipboardsync.h"
#include "hostlock.h"

#include "backend/nvcomputer.h"

#include "SDL_compat.h"

#include <QClipboard>
#include <QGuiApplication>

#include <memory>
#include <utility>

#if defined(Q_OS_WIN32)
#include <windows.h>

static qint64 clipboardChangeCount()
{
    return GetClipboardSequenceNumber();
}

static bool clipboardIsConcealed()
{
    return false; // ClipboardData::isSensitive() sees the Windows formats
}
#elif defined(Q_OS_MACOS)
// clipboardsync_macos.mm
qint64 clipboardChangeCount();
bool clipboardIsConcealed();
#endif

#if defined(Q_OS_WIN32) || defined(Q_OS_MACOS)
qint64 ClipboardSync::changeCount() const
{
    return clipboardChangeCount();
}

std::optional<ClipboardItem> ClipboardSync::read()
{
    const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
    if (mime == nullptr || clipboardIsConcealed()) {
        return std::nullopt;
    }
    const auto item = ClipboardData::fromMime(*mime);
    // Checked again: it may have changed while it was being read. Not by its change count, which on Windows
    // also grows when an app renders its content on demand.
    mime = QGuiApplication::clipboard()->mimeData();
    if (mime == nullptr || ClipboardData::isSensitive(*mime) || clipboardIsConcealed()) {
        return std::nullopt;
    }
    return item;
}

void ClipboardSync::write(const ClipboardItem& item)
{
    QGuiApplication::clipboard()->setMimeData(ClipboardData::toMime(item));
}
#else
qint64 ClipboardSync::changeCount() const
{
    return m_Sdl3->changeCount();
}

std::optional<ClipboardItem> ClipboardSync::read()
{
    return m_Sdl3->takeItem();
}

void ClipboardSync::write(const ClipboardItem& item)
{
    m_Sdl3->write(item);
}
#endif

ClipboardSync::ClipboardSync(NvComputer* computer, const char* rikey, bool enabled)
{
    if (!enabled || computer->isNvidiaServerSoftware) {
        return;
    }

    auto pushEvent = []() {
        SDL_Event event = {};
        event.type = SDL_USEREVENT;
        event.user.code = SDL_CODE_CLIPBOARD;
        SDL_PushEvent(&event);
    };

#if !defined(Q_OS_WIN32) && !defined(Q_OS_MACOS)
    if (!Sdl3Clipboard::isSupported()) {
        return;
    }
    m_Sdl3 = std::make_unique<Sdl3Clipboard>(pushEvent);
#endif

    NvHTTP http(computer);
    auto lock = std::make_shared<HostLock>(computer->uuid, HostLock::Purpose::Clipboard);
    m_Worker = new ClipboardWorker(http.m_BaseUrlHttps, IdentityManager::get()->getSslConfig(), http.serverCert(),
                                   ClipboardData::sessionToken(QByteArray(rikey, 16)),
                                   [lock]() { return lock->tryLock(); });
    m_Worker->moveToThread(&m_Thread);
    QObject::connect(&m_Thread, &QThread::started, m_Worker, &ClipboardWorker::start);
    QObject::connect(&m_Thread, &QThread::finished, m_Worker, &QObject::deleteLater);

    // These run on the worker thread
    QObject::connect(m_Worker, &ClipboardWorker::ready, [this, pushEvent]() {
        m_Ready = true;
        pushEvent();
    });
    QObject::connect(m_Worker, &ClipboardWorker::stopped, [this]() { m_Ready = false; });
    QObject::connect(m_Worker, &ClipboardWorker::received, [this, pushEvent](const ClipboardItem& item) {
        ClipboardItem received = item;
#if !defined(Q_OS_WIN32) && !defined(Q_OS_MACOS)
        if (!received.isText()) {
            // Encoded again, so that no other app ever decodes remote data
            received.png = ClipboardData::encode(item).value_or(QByteArray());
            received.image = QImage();
            if (received.png.isEmpty()) {
                return;
            }
        }
#endif
        {
            QMutexLocker locker(&m_ReceivedLock);
            m_Received = received;
        }
        pushEvent();
    });

    m_Thread.start(QThread::LowPriority);
}

ClipboardSync::~ClipboardSync()
{
    m_Thread.quit();
    m_Thread.wait();
}

void ClipboardSync::onFocusGained()
{
    if (!m_Ready && !m_Pending) {
        return; // reading the clipboard can take a while on Linux
    }

    const qint64 change = changeCount();
    if (const auto item = std::exchange(m_Pending, std::nullopt); item && change == m_PendingChange) {
        write(*item);
        m_SeenChange = changeCount();
        return;
    }

    if (!m_Ready) {
        return; // handleEvent() comes back here once it is
    }
    if (change == m_SeenChange) {
        return;
    }
    m_SeenChange = change;

    if (const auto item = read()) {
        QMetaObject::invokeMethod(m_Worker, [worker = m_Worker, item = *item]() { worker->send(item); },
                                  Qt::QueuedConnection);
    }
}

void ClipboardSync::handleEvent()
{
    std::optional<ClipboardItem> item;
    {
        QMutexLocker locker(&m_ReceivedLock);
        item.swap(m_Received);
    }

    if (item) {
        m_Pending = std::move(item);
        m_PendingChange = changeCount();
    }
    if (SDL_GetKeyboardFocus() != nullptr) {
        onFocusGained();
    }
}
