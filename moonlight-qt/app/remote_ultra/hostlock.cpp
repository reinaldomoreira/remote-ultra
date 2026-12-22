#include "hostlock.h"

HostLock::HostLock(const QString&, Purpose, int)
{
}

HostLock::~HostLock()
{
    unlock();
}

bool HostLock::tryLock(int)
{
    m_Locked = true;
    return true;
}

void HostLock::unlock()
{
    m_Locked = false;
}

bool HostLock::isLocked() const
{
    return m_Locked;
}
