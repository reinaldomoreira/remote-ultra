#include "menu.h"

StreamMenu::StreamMenu(const QStringList&, const QString&, int)
{
}

StreamMenu::Result StreamMenu::handleEvent(const SDL_Event&)
{
    return {};
}

bool StreamMenu::isOpen() const
{
    return false;
}

QString StreamMenu::text() const
{
    return {};
}

QStringList StreamMenu::relaunchArguments(const QStringList& current, const QString&, const QString&, int)
{
    return current;
}
