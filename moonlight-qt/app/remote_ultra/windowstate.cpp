#include "windowstate.h"

#include <QSettings>
#include <QUrl>

#include <algorithm>
#include <tuple>

// Smallest part of the top edge that must be on a screen for the user to be able to drag the window
#define MIN_VISIBLE_WIDTH 64
#define MIN_VISIBLE_HEIGHT 16

static QString settingsGroup(const QString& hostUuid, int appId)
{
    return QString("remote-ultra-windows/%1/%2").arg(
        QString::fromLatin1(QUrl::toPercentEncoding(hostUuid)), QString::number(appId));
}

std::optional<WindowState::State> WindowState::load(const QString& hostUuid, int appId)
{
    QSettings settings;
    settings.beginGroup(settingsGroup(hostUuid, appId));

    State state;
    state.geometry = settings.value("geometry").toRect();
    state.fullscreen = settings.value("fullscreen").toBool();
    state.maximized = settings.value("maximized").toBool();
    state.windowMode = settings.value("windowMode", -1).toInt();
    state.windowed = settings.value("windowed").toRect();
    if (!state.geometry.isValid()) {
        return std::nullopt;
    }
    return state;
}

void WindowState::save(const QString& hostUuid, int appId, const State& state)
{
    QSettings settings;
    settings.beginGroup(settingsGroup(hostUuid, appId));
    settings.setValue("geometry", state.geometry);
    settings.setValue("fullscreen", state.fullscreen);
    settings.setValue("maximized", state.maximized);
    settings.setValue("windowMode", state.windowMode);
    if (!state.fullscreen && !state.maximized) {
        settings.setValue("windowed", state.geometry);
    }
}

static QRect centered(const QRect& screen, QSize size)
{
    QSize limit = screen.size() * 0.8;
    if (size.width() > limit.width() || size.height() > limit.height()) {
        size.scale(limit, Qt::KeepAspectRatio);
    }

    QRect rect(QPoint(), size);
    rect.moveCenter(screen.center());
    return rect;
}

std::optional<QRect> WindowState::placement(const std::optional<State>& saved, int monitorIndex,
                                            QList<QRect> screens, const QSize& defaultSize)
{
    if (saved) {
        for (const QRect& screen : std::as_const(screens)) {
            if (saved->fullscreen || saved->maximized) {
                if (screen.contains(saved->geometry.center())) {
                    return screen.contains(saved->windowed) ? saved->windowed : centered(screen, defaultSize);
                }
            }
            else {
                QRect topEdge(saved->geometry.topLeft(), QSize(saved->geometry.width(), MIN_VISIBLE_HEIGHT));
                QRect visible = screen.intersected(topEdge);
                if (visible.width() >= MIN_VISIBLE_WIDTH && visible.height() == MIN_VISIBLE_HEIGHT) {
                    return saved->geometry;
                }
            }
        }
    }

    if (monitorIndex < 0 || monitorIndex >= screens.size()) {
        return std::nullopt;
    }

    std::sort(screens.begin(), screens.end(), [](const QRect& a, const QRect& b) {
        return std::make_tuple(a.x(), a.y()) < std::make_tuple(b.x(), b.y());
    });
    return centered(screens[monitorIndex], defaultSize);
}
