#include "windowstate.h"

std::optional<WindowState::State> WindowState::load(const QString&, int)
{
    return std::nullopt;
}

void WindowState::save(const QString&, int, const State&)
{
}

std::optional<WindowState::State> WindowState::placement(const std::optional<State>&, int, const QList<QRect>&)
{
    return std::nullopt;
}
