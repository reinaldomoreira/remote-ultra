#pragma once

#include <QList>
#include <QRect>
#include <QString>

#include <optional>

// Where each stream window was, remembered per host and app.
namespace WindowState
{
    struct State
    {
        QRect geometry;
        bool fullscreen = false;
    };

    std::optional<State> load(const QString& hostUuid, int appId);
    void save(const QString& hostUuid, int appId, const State& state);

    // Where to open the window. Drops a saved position that is off every screen; without a usable one,
    // the k-th remote monitor goes to the k-th local screen. Empty: keep the default placement.
    std::optional<State> placement(const std::optional<State>& saved, int monitorIndex, const QList<QRect>& screens);
}
