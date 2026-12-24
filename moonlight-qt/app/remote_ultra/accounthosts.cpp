// What connects the account and invitations to the list of computers and to QML
#include "account.h"
#include "backend/computermanager.h"
#include "backend/identitymanager.h"
#include "backend/nvhttp.h"
#include "invite.h"
#include "invitelink.h"
#include "settings/streamingpreferences.h"

#include <Limelight.h>

#include <atomic>

#include <QLocale>
#include <QPromise>
#include <QReadLocker>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QSysInfo>
#include <QThreadPool>
#include <QtQml>

void Account::registerType()
{
    qmlRegisterSingletonType<Account>("Account", 1, 0, "Account", [](QQmlEngine* engine, QJSEngine*) -> QObject* {
        auto manager = engine->singletonInstance<ComputerManager*>(qmlTypeId("ComputerManager", 1, 0, "ComputerManager"));
        Config config;
        config.mailbox = MailboxClient::address();
        config.certificate = QSslCertificate(IdentityManager::get()->getCertificate()).toDer();
        config.name = QSysInfo::machineHostName();
        config.sheets = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation); // OneDrive and iCloud often copy the documents
        config.portuguese = [] {
            const auto language = StreamingPreferences::get()->language;
            return language == StreamingPreferences::LANG_PT || language == StreamingPreferences::LANG_PT_BR ||
                    (language == StreamingPreferences::LANG_AUTO && QLocale::system().language() == QLocale::Portuguese);
        };
        config.addHost = [manager](const QSslCertificate& certificate, const QString& name, const QList<NvAddress>& addresses) {
            return manager->addAccountHost(certificate, name, addresses);
        };

        auto account = new Account(config);
        if (account->available()) {
            connect(manager, &ComputerManager::computerStateChanged, account, [account](QSharedPointer<NvComputer> computer) {
                QSslCertificate certificate;
                {
                    QReadLocker lock(&computer->lock);
                    if (computer->state == NvComputer::CS_OFFLINE) {
                        certificate = computer->serverCert;
                    }
                }
                if (!certificate.isNull()) {
                    account->hostUnreachable(certificate);
                }
            });
        }
        return account;
    });
}

void Invite::registerType()
{
    qmlRegisterSingletonType<Invite>("Invite", 1, 0, "Invite", [](QQmlEngine* engine, QJSEngine*) -> QObject* {
        auto manager = engine->singletonInstance<ComputerManager*>(qmlTypeId("ComputerManager", 1, 0, "ComputerManager"));
        Config config;
        config.hasPage = !InviteOpener::page().isEmpty();
        config.mailbox = MailboxClient::address();
        config.certificate = QSslCertificate(IdentityManager::get()->getCertificate()).toDer();
        config.name = QSysInfo::machineHostName();
        config.addHost = [manager](const QSslCertificate& certificate, const QString& name, const QList<NvAddress>& addresses,
                                   const std::function<void(bool)>& done) {
            const auto reached = std::make_shared<QPromise<bool>>();
            reached->start();
            reached->future().then(manager, done); // in this thread, and never once the app has closed
            return manager->addAccountHost(certificate, name, addresses, [reached](bool answered) {
                reached->addResult(answered);
                reached->finish();
            });
        };
        return new Invite(config);
    });
}

// Pins the certificate of a computer that the account or an invitation names. False if it has another one, which stays.
// Otherwise done, called once and in any thread, tells whether one of the addresses answered with that certificate
bool ComputerManager::addAccountHost(const QSslCertificate& certificate, const QString& name, const QList<NvAddress>& addresses,
                                     const std::function<void(bool)>& done)
{
    PSERVER_IDENTITY identity = nullptr;
    const int status = LiComputeServerIdentityFromCert(certificate.toPem().constData(), nullptr, 0, &identity);
    const QString id = status == LI_SID_OK && identity ? QString::fromUtf8(identity->serverId) : QString();
    LiFreeServerIdentity(identity);
    if (id.isEmpty() || NvComputer::isCaTrustedServerId(id) || addresses.isEmpty()) {
        return false;
    }

    QSharedPointer<NvComputer> computer;
    {
        QWriteLocker lock(&m_Lock);
        computer = findHostByServerIdLocked(id);
        for (auto it = m_KnownHosts.constBegin(); !computer && it != m_KnownHosts.constEnd(); ++it) {
            // Paired before computers had a server ID, and not migrated yet
            QReadLocker computerLock(&it.value()->lock);
            if (it.value()->serverCert == certificate) {
                computer = it.value();
            }
        }
        if (!computer) {
            computer = QSharedPointer<NvComputer>::create();
            computer->state = NvComputer::CS_UNKNOWN;
            computer->pairState = NvComputer::PS_UNKNOWN;
            computer->uuid = computer->serverId = id;
            computer->name = name;
            computer->hasCustomName = false;
            computer->isSupportedServerVersion = true;
            computer->isNvidiaServerSoftware = false;
            computer->activeHttpsPort = 0;
            computer->externalPort = addresses.first().port();
            computer->currentGameId = computer->maxLumaPixelsHEVC = computer->serverCodecModeSupport = 0;
            computer->activeAddress = computer->manualAddress = addresses.first();
            computer->serverCert = certificate;
            m_KnownHosts[id] = computer;
            startPollingComputer(computer);
        }
        else {
            QWriteLocker computerLock(&computer->lock);
            if (!computer->serverCert.isNull() && computer->serverCert != certificate) {
                return false;
            }
            computer->serverCert = certificate;
        }
    }
    handleComputerStateChanged(computer);

    // More addresses than a computer has places for: the first that answers with this certificate becomes its address
    const auto found = std::make_shared<std::atomic_bool>(false);
    const auto left = std::make_shared<std::atomic_int>(int(addresses.size()));
    for (const NvAddress& address : addresses) {
        QThreadPool::globalInstance()->start([computer, certificate, address, addresses, found, left, done]() {
            const auto last = qScopeGuard([&] {
                if (--*left == 0 && !*found && done) {
                    done(false);
                }
            });
            bool online;
            {
                QReadLocker lock(&computer->lock);
                if (*found || computer->isDeleted()) {
                    return;
                }
                online = computer->state == NvComputer::CS_ONLINE;
            }
            try {
                if (!online) {
                    (void)NvHTTP(address, 0, certificate, true).getServerInfo(NvHTTP::NVLL_NONE, true);
                }
            } catch (...) {
                return;
            }
            if (found->exchange(true)) {
                return;
            }
            {
                QWriteLocker lock(&computer->lock);
                if (computer->state != NvComputer::CS_ONLINE) {
                    computer->activeAddress = address;
                    computer->activeHttpsPort = 0;
                    if (computer->manualAddress.isNull() || addresses.contains(computer->manualAddress)) {
                        computer->manualAddress = address;
                    }
                }
            }
            if (done) {
                done(true);
            }
        });
    }
    return true;
}
