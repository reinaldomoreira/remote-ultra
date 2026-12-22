#include "clipboardsync.h"
#include "hostlock.h"

#include "backend/nvcomputer.h"

#include "SDL_compat.h"

#include <QClipboard>
#include <QGuiApplication>

#include <memory>

#if defined(Q_OS_WIN32)
#include <windows.h>

static qint64 clipboardChangeCount()
{
    return GetClipboardSequenceNumber();
}

static bool clipboardIsConcealed()
{
    return false; // ClipboardData::fromMime() sees the Windows formats
}
#elif defined(Q_OS_MACOS)
// clipboardsync_macos.mm
qint64 clipboardChangeCount();
bool clipboardIsConcealed();
#else
static qint64 clipboardChangeCount()
{
    return 0;
}

static bool clipboardIsConcealed()
{
    return true;
}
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
                                   [lock]() { return lock->isLocked() || lock->tryLock(); });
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
    if (!m_Ready) {
        return; // handleEvent() comes back here once it is
    }

    const qint64 change = clipboardChangeCount();
    if (change == m_SeenChange) {
        return;
    }
    m_SeenChange = change;

    const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
    if (mime == nullptr || clipboardIsConcealed()) {
        return;
    }
    if (const auto item = ClipboardData::fromMime(*mime)) {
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
        QGuiApplication::clipboard()->setMimeData(ClipboardData::toMime(*item));
        m_SeenChange = clipboardChangeCount();
    }
    else if (SDL_GetKeyboardFocus() != nullptr) {
        onFocusGained(); // just became ready
    }
}
