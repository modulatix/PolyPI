#include "polypi_irq.h"

#include <cstdlib>

namespace
{
thread_local int ownDepth = 0;            // IrqLock held by this thread
thread_local int globalDisableDepth = 0;  // DISABLE_GLOBAL_INTERRUPTS() nesting on this thread
std::atomic<uint64_t> unbalancedEnables{ 0 };
} // namespace

namespace polypi
{

IrqLock::IrqLock()
{
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
#if defined(__linux__)
    // Priority inheritance: the RT render thread waiting here boosts the holder (the main loop).
    pthread_mutexattr_setprotocol(&attr, PTHREAD_PRIO_INHERIT);
#endif
    if (pthread_mutex_init(&mutex, &attr) != 0)
        std::abort();
    pthread_mutexattr_destroy(&attr);
}

IrqLock::~IrqLock()
{
    pthread_mutex_destroy(&mutex);
}

void IrqLock::lock()
{
    if (pthread_mutex_lock(&mutex) != 0)
        std::abort();
    ++ownDepth;
}

bool IrqLock::try_lock()
{
    if (pthread_mutex_trylock(&mutex) != 0)
        return false;
    ++ownDepth;
    return true;
}

void IrqLock::unlock()
{
    if (ownDepth <= 0)
        return; // not ours: never unlock another thread's critical section
    --ownDepth;
    pthread_mutex_unlock(&mutex);
}

int IrqLock::heldByThisThread() const
{
    return ownDepth;
}

IrqLock& globalInterruptLock()
{
    static IrqLock lock;
    return lock;
}

uint64_t unbalancedInterruptEnables()
{
    return unbalancedEnables.load(std::memory_order_relaxed);
}

} // namespace polypi

void polypiDisableGlobalInterrupts()
{
    polypi::globalInterruptLock().lock();
    ++globalDisableDepth;
}

void polypiEnableGlobalInterrupts()
{
    if (globalDisableDepth <= 0)
    {
        unbalancedEnables.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    --globalDisableDepth;
    polypi::globalInterruptLock().unlock();
}
