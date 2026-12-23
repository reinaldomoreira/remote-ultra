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
        QRect geometry; // the whole screen if fullscreen or maximized
        bool fullscreen = false;
        bool maximized = false;
        int windowMode = -1; // the user's preference when it was saved
        QRect windowed; // set by load(): the last geometry that was neither fullscreen nor maximized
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
