#pragma once

#include "backend/boxartmanager.h"
#include "backend/computermanager.h"
#include "streaming/session.h"

#include <QAbstractListModel>
#include <QVector>

class AppModel : public QAbstractListModel
{
    Q_OBJECT

    Q_PROPERTY(int monitorCount READ monitorCount NOTIFY monitorCountChanged)

    enum Roles
    {
        NameRole = Qt::UserRole,
        RunningRole,
        BoxArtRole,
        HiddenRole,
        AppIdRole,
        DirectLaunchRole,
        AppCollectorGameRole,
        IsMonitorRole,
    };

public:
    explicit AppModel(QObject *parent = nullptr);

    // Must be called before any QAbstractListModel functions
    Q_INVOKABLE void initialize(ComputerManager* computerManager, QString computerUuid, bool showHiddenGames);

    Q_INVOKABLE Session* createSessionForApp(int appId);

    Q_INVOKABLE int getDirectLaunchAppIndex();

    Q_INVOKABLE int getRunningAppId();

    Q_INVOKABLE QString getRunningAppName();

    Q_INVOKABLE void quitRunningApp();

    Q_INVOKABLE void setAppHidden(int appIndex, bool hidden);

    Q_INVOKABLE void setAppDirectLaunch(int appIndex, bool directLaunch);

    // Each monitor opens in its own process. Returns the error to show, if any.
    Q_INVOKABLE QString openMonitor(int appIndex);

    // Skips the monitors that are already open.
    Q_INVOKABLE QString openAllMonitors();

    int monitorCount() const;

    QVariant data(const QModelIndex &index, int role) const override;

    int rowCount(const QModelIndex &parent) const override;

    virtual QHash<int, QByteArray> roleNames() const override;

private slots:
    void handleComputerStateChanged(QSharedPointer<NvComputer> computer);

    void handleBoxArtLoaded(QSharedPointer<NvComputer> computer, NvApp app, QUrl image);

signals:
    void computerLost();

    void monitorCountChanged();

private:
    void updateAppList(QVector<NvApp> newList);

    QVector<NvApp> getVisibleApps(const QVector<NvApp>& appList);

    bool isMonitorOpen(const NvApp& app);

    QString startMonitor(const NvApp& app);

    bool isAppCurrentlyVisible(const NvApp& app);

    QSharedPointer<NvComputer> m_Computer;
    BoxArtManager m_BoxArtManager;
    ComputerManager* m_ComputerManager;
    QVector<NvApp> m_VisibleApps, m_AllApps;
    int m_CurrentGameId;
    bool m_ShowHiddenGames;
};
