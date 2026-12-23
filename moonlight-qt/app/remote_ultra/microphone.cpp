#include "microphone.h"
#include "clipboardworker.h"

#include "SDL_compat.h"

#include <openssl/evp.h>
#include <opus.h>

#include <QCryptographicHash>
#include <QDebug>
#include <QNetworkProxy>
#include <QRegularExpression>
#include <QtEndian>

#define PORT_HEADER "X-Remote-Ultra-Microphone"
#define DEVICE_HEADER "X-Remote-Ultra-Microphone-Device"

#define SAMPLE_RATE 48000
#define PACKET_SAMPLES 960 // 20 ms
#define PACKET_BYTES (PACKET_SAMPLES * 2)
#define BITRATE 32000
#define MAX_OPUS_BYTES 1275 // the largest Opus frame
#define TAG_BYTES 16

#define ASK_TIMEOUT_MS 30000 // the host may have to install its virtual microphone first
#define CHECK_TIMEOUT_MS 5000
#define RELEASE_TIMEOUT_MS 5000

#define MAX_ERROR_BYTES 4096
#define MAX_ERROR_LENGTH 300
#define MAX_DEVICE_LENGTH 100
#define MAX_DEVICE_HEADER_BYTES 300

#ifdef Q_OS_MACOS
QString microphoneProblem(); // microphone_macos.mm
#else
static QString microphoneProblem()
{
    return QString(); // opening it fails
}
#endif

QByteArray MicrophoneData::key(const QByteArray& rikey)
{
    return QCryptographicHash::hash("remote-ultra-microphone-v1" + rikey, QCryptographicHash::Sha256).left(16);
}

QByteArray MicrophoneData::id(const QByteArray& rikey)
{
    return QCryptographicHash::hash("remote-ultra-microphone-id-v1" + rikey, QCryptographicHash::Sha256).left(8);
}

QByteArray MicrophoneData::packet(const QByteArray& key, const QByteArray& id, quint64 sequence, const QByteArray& payload)
{
    QByteArray number(8, 0);
    qToBigEndian(sequence, number.data());
    const QByteArray nonce = QByteArray(4, 0) + number;

    QByteArray tag(TAG_BYTES, 0);
    QByteArray sealed(payload.size(), 0);
    int length = 0;
    const std::unique_ptr<EVP_CIPHER_CTX, void (*)(EVP_CIPHER_CTX*)> context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    const auto bytes = [](QByteArray& array) { return reinterpret_cast<unsigned char*>(array.data()); };
    const auto constBytes = [](const QByteArray& array) { return reinterpret_cast<const unsigned char*>(array.constData()); };
    if (!context ||
        EVP_EncryptInit_ex(context.get(), EVP_aes_128_gcm(), nullptr, constBytes(key), constBytes(nonce)) != 1 ||
        EVP_EncryptUpdate(context.get(), bytes(sealed), &length, constBytes(payload), int(payload.size())) != 1 ||
        EVP_EncryptFinal_ex(context.get(), bytes(sealed) + length, &length) != 1 ||
        EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_GET_TAG, TAG_BYTES, tag.data()) != 1) {
        return {};
    }
    return "RUM1" + id + number + tag + sealed;
}

QString MicrophoneData::forOverlay(const QString& text, int maxLength)
{
    QString shown;
    for (const QChar c : text.normalized(QString::NormalizationForm_KD)) {
        if (c.isSpace()) {
            shown += QLatin1Char(' ');
        }
        else if (c > QLatin1Char(' ') && c <= QLatin1Char('~')) {
            shown += c;
        }
    }
    return shown.simplified().left(maxLength);
}

QString MicrophoneData::deviceName(const QByteArray& header)
{
    static const QRegularExpression percentEncoded("\\A(?:[ -$&-~]|%[0-9A-Fa-f]{2})*\\z");
    if (header.size() > MAX_DEVICE_HEADER_BYTES || !percentEncoded.match(QString::fromLatin1(header)).hasMatch()) {
        return {};
    }
    const QString name = QString::fromUtf8(QByteArray::fromPercentEncoding(header));
    return name.contains(QChar(QChar::ReplacementCharacter)) ? QString() : forOverlay(name, MAX_DEVICE_LENGTH);
}

MicrophoneSource MicrophoneData::systemSource()
{
    struct Capture
    {
        SDL_AudioDeviceID device = 0;
        std::function<void(const QByteArray&)> deliver;
    };
    const auto capture = std::make_shared<Capture>();

    MicrophoneSource source;
    source.close = [capture]() {
        SDL_CloseAudioDevice(capture->device); // no callback runs after this
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    };
    source.open = [capture](std::function<void(const QByteArray&)> deliver) -> QString {
        const QString problem = microphoneProblem();
        if (!problem.isEmpty()) {
            return problem;
        }
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_InitSubSystem(SDL_INIT_AUDIO) failed: %s", SDL_GetError());
            return "The sound of this computer does not work.";
        }

        capture->deliver = std::move(deliver);
        SDL_AudioSpec spec = {};
        spec.freq = SAMPLE_RATE;
        spec.format = AUDIO_S16SYS;
        spec.channels = 1;
        spec.samples = PACKET_SAMPLES;
        spec.userdata = capture.get();
        spec.callback = [](void* userdata, Uint8* stream, int length) {
            static_cast<Capture*>(userdata)->deliver(QByteArray(reinterpret_cast<const char*>(stream), length));
        };
        capture->device = SDL_OpenAudioDevice(nullptr, 1, &spec, nullptr, 0);
        if (capture->device == 0) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to open the microphone: %s", SDL_GetError());
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
            return "This computer has no microphone, or blocks it in its privacy settings.";
        }
        SDL_PauseAudioDevice(capture->device, 0);
        return {};
    };
    return source;
}

MicrophoneWorker::MicrophoneWorker(const QUrl& hostUrl, const QSslConfiguration& sslConfig,
                                   const QSslCertificate& serverCert, const QByteArray& rikey,
                                   const QString& hostUuid, const MicrophoneSource& source) :
    m_Url(hostUrl),
    m_SslConfig(sslConfig),
    m_ServerCert(serverCert),
    m_Token(ClipboardData::sessionToken(rikey)),
    m_Key(MicrophoneData::key(rikey)),
    m_Id(MicrophoneData::id(rikey)),
    m_Source(source),
    m_Lock(hostUuid, HostLock::Purpose::Microphone),
    m_Encoder(nullptr, opus_encoder_destroy)
{
    m_Url.setPath("/remote-ultra/microphone");
}

MicrophoneWorker::~MicrophoneWorker()
{
    closeSource(); // the host stops by itself when the stream ends
}

void MicrophoneWorker::start()
{
    // Created here to belong to the worker thread
    m_Socket = new QUdpSocket(this);
    m_Socket->setProxy(QNetworkProxy::NoProxy);
    m_CheckTimer = new QTimer(this);
    m_CheckTimer->setSingleShot(true);
    connect(m_CheckTimer, &QTimer::timeout, this, &MicrophoneWorker::check);
    m_Nam = new QNetworkAccessManager(this);
    m_Nam->setProxy(QNetworkProxy::NoProxy);

    // Same checks as ClipboardWorker: only the certificate pinned when pairing is accepted
    connect(m_Nam, &QNetworkAccessManager::sslErrors, this, [this](QNetworkReply* reply, const QList<QSslError>& errors) {
        for (const QSslError& error : errors) {
            if (error.certificate() != m_ServerCert) {
                return;
            }
        }
        reply->ignoreSslErrors(errors);
    });
    connect(m_Nam, &QNetworkAccessManager::encrypted, this, [this](QNetworkReply* reply) {
        if (reply->sslConfiguration().peerCertificate() != m_ServerCert) {
            reply->abort();
        }
    });
}

void MicrophoneWorker::setWanted(bool wanted)
{
    if (wanted == m_Wanted) {
        return;
    }
    m_Wanted = wanted;
    if (m_Wanted) {
        emit changed(State::Starting, QString());
        if (!m_Busy) {
            ask();
        }
        return;
    }

    const bool wasOn = m_On;
    closeSource();
    emit changed(State::Off, QString());
    if (wasOn && m_Post) {
        m_Busy = true; // check() tells the host: a request that arrived after the DELETE would turn it on again
    }
    else if (wasOn) {
        release();
    }
    else if (m_Post) {
        m_Post->abort(); // whoever sent it tells the host
    }
}

void MicrophoneWorker::ask()
{
    if (!m_Lock.tryLock()) {
        giveUp("The microphone is on in another window");
        return;
    }

    m_Busy = true;
    QNetworkReply* reply = post(ASK_TIMEOUT_MS);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() { answered(reply); });
}

void MicrophoneWorker::answered(QNetworkReply* reply)
{
    m_Busy = false;
    reply->deleteLater();

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status != 204) {
        if (m_Wanted) {
            giveUp(refusal(reply));
        }
        if (status == 0) {
            release(); // the host may have accepted meanwhile
        }
        else {
            m_Lock.unlock();
        }
        return;
    }

    if (m_Wanted) {
        const QString problem = begin(reply);
        if (problem.isEmpty()) {
            const QString device = MicrophoneData::deviceName(reply->rawHeader(DEVICE_HEADER));
            m_CheckTimer->start(m_CheckMs);
            emit changed(State::On, device.isEmpty() ? QString() : "In the host's apps, choose the microphone\n" + device);
            return;
        }
        giveUp(problem);
    }
    release();
}

// The host is ready. Returns the problem for the user, if there is one.
QString MicrophoneWorker::begin(QNetworkReply* reply)
{
    const quint16 port = reply->rawHeader(PORT_HEADER).toUShort();
    if (port == 0) {
        return "The host does not accept a microphone";
    }

    int error;
    m_Encoder.reset(opus_encoder_create(SAMPLE_RATE, 1, OPUS_APPLICATION_VOIP, &error));
    if (!m_Encoder) {
        qWarning() << "opus_encoder_create() failed:" << opus_strerror(error);
        return "The microphone can't be encoded";
    }
    opus_encoder_ctl(m_Encoder.get(), OPUS_SET_BITRATE(BITRATE));
    opus_encoder_ctl(m_Encoder.get(), OPUS_SET_INBAND_FEC(1));
    opus_encoder_ctl(m_Encoder.get(), OPUS_SET_PACKET_LOSS_PERC(10)); // without an expected loss it adds no FEC

    m_Socket->abort();
    m_Socket->connectToHost(m_Url.host(), port);

    const QString problem = m_Source.open([this](const QByteArray& sound) {
        QMetaObject::invokeMethod(this, [this, sound]() { send(sound); }, Qt::QueuedConnection);
    });
    m_On = problem.isEmpty();
    return problem;
}

// Asks again while it is on, which changes nothing on a host that still plays it. A host whose virtual microphone
// broke, or that no longer lets this client speak, has no other way to say so.
void MicrophoneWorker::check()
{
    QNetworkReply* reply = post(CHECK_TIMEOUT_MS);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (!m_On) {
            release();
            return;
        }
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 403 || status == 409 || status == 501) {
            closeSource();
            giveUp(refusal(reply));
            release();
        }
        else {
            m_CheckTimer->start(m_CheckMs); // no answer says nothing about the microphone
        }
    });
}

// Why the host did not accept, for the user
QString MicrophoneWorker::refusal(QNetworkReply* reply)
{
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    QString notice;
    if (status == 403 || status == 409 || status == 501) {
        notice = MicrophoneData::forOverlay(QString::fromUtf8(reply->read(MAX_ERROR_BYTES)), MAX_ERROR_LENGTH);
    }
    if (!notice.isEmpty()) {
        return notice;
    }
    return status == 0 ? "The host did not answer about the microphone" :
           status == 409 ? "Another client is using the microphone of the host" :
                           "The host does not accept a microphone";
}

void MicrophoneWorker::giveUp(const QString& notice)
{
    m_Wanted = false;
    emit changed(State::Off, notice);
}

// Tells the host, and only then lets another window use it
void MicrophoneWorker::release()
{
    m_Busy = true;
    QNetworkReply* reply = request("DELETE", RELEASE_TIMEOUT_MS);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        m_Busy = false;
        reply->deleteLater();
        m_Lock.unlock();
        if (m_Wanted) {
            ask();
        }
    });
}

void MicrophoneWorker::closeSource()
{
    if (m_On) {
        m_On = false;
        m_CheckTimer->stop();
        m_Source.close();
        m_Sound.clear();
    }
}

void MicrophoneWorker::send(const QByteArray& sound)
{
    if (!m_On) {
        return; // recorded before it was turned off
    }

    m_Sound += sound;
    for (; m_Sound.size() >= PACKET_BYTES; m_Sound.remove(0, PACKET_BYTES)) {
        QByteArray payload(MAX_OPUS_BYTES, 0);
        const int length = opus_encode(m_Encoder.get(), reinterpret_cast<const opus_int16*>(m_Sound.constData()),
                                       PACKET_SAMPLES, reinterpret_cast<unsigned char*>(payload.data()), MAX_OPUS_BYTES);
        if (length <= 0) {
            continue;
        }
        payload.truncate(length);
        const QByteArray packet = MicrophoneData::packet(m_Key, m_Id, ++m_Sequence, payload);
        if (!packet.isEmpty() && m_Socket->state() == QAbstractSocket::ConnectedState) {
            m_Socket->write(packet);
        }
    }
}

QNetworkReply* MicrophoneWorker::post(int timeoutMs)
{
    QNetworkReply* reply = request("POST", timeoutMs);
    m_Post = reply;
    connect(reply, &QNetworkReply::finished, this, [this]() { m_Post.clear(); });
    connect(reply, &QNetworkReply::downloadProgress, this, [reply](qint64 received) {
        if (received > MAX_ERROR_BYTES) {
            reply->abort();
        }
    });
    return reply;
}

QNetworkReply* MicrophoneWorker::request(const QByteArray& verb, int timeoutMs)
{
    QNetworkRequest request(m_Url);
    request.setSslConfiguration(m_SslConfig);
    request.setRawHeader("X-Remote-Ultra-Session", m_Token);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    request.setTransferTimeout(timeoutMs);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
#endif

    // No idle connections, as in ClipboardWorker
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, -1);
#elif QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, 0);
#endif

    // Not post(), which wants a content type. An empty body still sends its length.
    return m_Nam->sendCustomRequest(request, verb, QByteArray());
}

Microphone::Microphone(MicrophoneWorker* worker) :
    m_Worker(worker)
{
    m_Worker->moveToThread(&m_Thread);
    QObject::connect(&m_Thread, &QThread::started, m_Worker, &MicrophoneWorker::start);
    QObject::connect(&m_Thread, &QThread::finished, m_Worker, &QObject::deleteLater);

    // Runs on the worker thread
    QObject::connect(m_Worker, &MicrophoneWorker::changed, [this](MicrophoneData::State state, const QString& notice) {
        {
            QMutexLocker locker(&m_Lock);
            m_State = state;
            m_Notice = notice;
            m_NoticeTicks.reset();
        }
        SDL_Event event = {};
        event.type = SDL_USEREVENT;
        event.user.code = SDL_CODE_MICROPHONE;
        SDL_PushEvent(&event);
    });

    m_Thread.start();
}

Microphone::~Microphone()
{
    m_Thread.quit();
    m_Thread.wait();
}

void Microphone::setWanted(bool wanted)
{
    QMetaObject::invokeMethod(m_Worker, [worker = m_Worker, wanted]() { worker->setWanted(wanted); }, Qt::QueuedConnection);
}

MicrophoneData::State Microphone::state()
{
    QMutexLocker locker(&m_Lock);
    return m_State;
}

void Microphone::setNotice(const QString& notice)
{
    QMutexLocker locker(&m_Lock);
    m_Notice = notice;
    m_NoticeTicks.reset();
}

QString Microphone::overlayText(quint32 now)
{
    QMutexLocker locker(&m_Lock);

    if (!m_Notice.isEmpty()) {
        if (!m_NoticeTicks) {
            m_NoticeTicks = now;
        }
        if (now - *m_NoticeTicks >= NOTICE_MS) {
            m_Notice.clear();
        }
    }

    switch (m_State) {
    case MicrophoneData::State::Starting:
        return "Turning the microphone on";
    case MicrophoneData::State::On:
        return m_Notice.isEmpty() ? QString("Microphone on") : "Microphone on\n" + m_Notice;
    default:
        return m_Notice;
    }
}
