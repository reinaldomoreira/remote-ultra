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
        QRect geometry; // the whole screen if fullscreen
        bool fullscreen = false;
    };

    std::optional<State> load(const QString& hostUuid, int appId);
    void save(const QString& hostUuid, int appId, const State& state);

    // Where to open the window (its windowed geometry, also when it goes fullscreen). Drops a saved
    // position that is off every screen; without a usable one, the k-th remote monitor goes to the k-th
    // local screen, counted like the host does: left to right, then top to bottom.
    // Empty: keep the default placement.
    std::optional<QRect> placement(const std::optional<State>& saved, int monitorIndex,
                                   QList<QRect> screens, const QSize& defaultSize);
}
