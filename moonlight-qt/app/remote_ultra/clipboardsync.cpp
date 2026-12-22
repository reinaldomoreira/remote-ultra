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

ClipboardSync::ClipboardSync(NvComputer* computer, const char* rikey, bool enabled)
{
    // On Linux it needs SDL3's clipboard functions: Qt can't reach the clipboard while its event loop is
    // suspended, and SDL2 has neither images nor the marker and the password hint.
#if defined(Q_OS_WIN32) || defined(Q_OS_MACOS)
    if (!enabled || computer->isNvidiaServerSoftware) {
        return;
    }

    NvHTTP http(computer);
    auto lock = std::make_shared<HostLock>(computer->uuid, HostLock::Purpose::Clipboard);
    m_Worker = new ClipboardWorker(http.m_BaseUrlHttps, IdentityManager::get()->getSslConfig(), http.serverCert(),
                                   ClipboardData::sessionToken(QByteArray(rikey, 16)),
                                   [lock]() { return lock->tryLock(); });
    m_Worker->moveToThread(&m_Thread);
    QObject::connect(&m_Thread, &QThread::started, m_Worker, &ClipboardWorker::start);
    QObject::connect(&m_Thread, &QThread::finished, m_Worker, &QObject::deleteLater);

    auto pushEvent = []() {
        SDL_Event event = {};
        event.type = SDL_USEREVENT;
        event.user.code = SDL_CODE_CLIPBOARD;
        SDL_PushEvent(&event);
    };

    // These run on the worker thread
    QObject::connect(m_Worker, &ClipboardWorker::ready, [this, pushEvent]() {
        m_Ready = true;
        pushEvent();
    });
    QObject::connect(m_Worker, &ClipboardWorker::stopped, [this]() { m_Ready = false; });
    QObject::connect(m_Worker, &ClipboardWorker::received, [this, pushEvent](const ClipboardItem& item) {
        {
            QMutexLocker locker(&m_ReceivedLock);
            m_Received = item;
        }
        pushEvent();
    });

    m_Thread.start(QThread::LowPriority);
#else
    Q_UNUSED(computer)
    Q_UNUSED(rikey)
    Q_UNUSED(enabled)
#endif
}

ClipboardSync::~ClipboardSync()
{
    m_Thread.quit();
    m_Thread.wait();
}

void ClipboardSync::onFocusGained()
{
#if defined(Q_OS_WIN32) || defined(Q_OS_MACOS)
    const qint64 change = clipboardChangeCount();
    if (const auto item = std::exchange(m_Pending, std::nullopt); item && change == m_PendingChange) {
        QGuiApplication::clipboard()->setMimeData(ClipboardData::toMime(*item));
        m_SeenChange = clipboardChangeCount();
        return;
    }

    if (!m_Ready) {
        return; // handleEvent() comes back here once it is
    }
    if (change == m_SeenChange) {
        return;
    }
    m_SeenChange = change;

    const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
    if (mime == nullptr || clipboardIsConcealed()) {
        return;
    }
    const auto item = ClipboardData::fromMime(*mime);
    // Checked again: it may have changed while it was being read. Not by its change count, which on Windows
    // also grows when an app renders its content on demand.
    mime = QGuiApplication::clipboard()->mimeData();
    if (item && mime != nullptr && !ClipboardData::isSensitive(*mime) && !clipboardIsConcealed()) {
        QMetaObject::invokeMethod(m_Worker, [worker = m_Worker, item = *item]() { worker->send(item); },
                                  Qt::QueuedConnection);
    }
#endif
}

void ClipboardSync::handleEvent()
{
#if defined(Q_OS_WIN32) || defined(Q_OS_MACOS)
    std::optional<ClipboardItem> item;
    {
        QMutexLocker locker(&m_ReceivedLock);
        item.swap(m_Received);
    }

    if (item) {
        m_Pending = std::move(item);
        m_PendingChange = clipboardChangeCount();
    }
    if (SDL_GetKeyboardFocus() != nullptr) {
        onFocusGained();
    }
#endif
}
