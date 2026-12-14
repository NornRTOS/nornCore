/**
 * @file rtos_sync.c
 * Counting semaphores and immediate priority ceiling mutexes.
 *
 * Semaphore: a token count plus a bitmask of waiting tasks. A give hands the token straight
 * to the highest priority waiter, if any, otherwise increments the count.
 *
 * Mutex: while a task holds the mutex its effective priority is the mutex ceiling. Tasks
 * with a priority up to the ceiling cannot preempt it, so with a correctly chosen ceiling
 * (>= the priority of every task that uses the mutex) no task ever has to block on the
 * mutex and deadlocks are impossible. If the ceiling is too low, or if the owner blocks
 * while holding the mutex, a contender falls back to waiting; the unlock then hands the
 * mutex over to the highest priority waiter.
 */

#include "rtos.h"
#include "rtos_assert.h"
#include "rtos_kernel.h"


/**
 * Pick the highest priority waiter in a mask, remove it and make it ready. Interrupts
 * disabled. The mask must not be 0.
 *   @return The TCB of the released waiter.
 */
rtos_tcb_t *rtos_kernel_releaseHighestWaiter(rtos_taskmask_t *pWaiters)
{
#if RTOS_CFG_RR_SLOTS
    rtos_tcb_t * const pT = rtos_kernel_slotWaiter(rtos_kernel_highestBit(*pWaiters), pWaiters);
#else
    rtos_tcb_t * const pT = &rtos_tcbAry[rtos_kernel_highestBit(*pWaiters)];
#endif

    RTOS_ASSERT(*pWaiters != 0  &&  pT != &rtos_tcbAry[RTOS_IDLE_TASK]);
    RTOS_ASSERT(pT->pWaiters == pWaiters);              /* makeReady clears the bit via it */
    rtos_kernel_makeReady(pT);
    return pT;
}


/*
 * Semaphore
 */

void rtos_semInit(rtos_sem_t *pSem, uint8_t initialCount)
{
    rtos_semInitMax(pSem, initialCount, 0xFFu);
}


void rtos_semInitMax(rtos_sem_t *pSem, uint8_t initialCount, uint8_t maxCount)
{
    RTOS_ASSERT(maxCount >= 1  &&  initialCount <= maxCount);
    pSem->count = initialCount;
    pSem->maxCount = maxCount;
    pSem->waiters = 0;
    pSem->lost = 0;
}


bool rtos_semTake(rtos_sem_t *pSem, rtos_tick_t timeout)
{
    bool got;
    const rtos_port_cs_t cs = rtos_port_enterCritical();

    if(pSem->count > 0)
    {
        -- pSem->count;
        got = true;
    }
    else if(timeout == RTOS_NO_WAIT)
    {
        got = false;
    }
    else
    {
        rtos_tcb_t * const pCur = rtos_pCurrent;

        pSem->waiters |= pCur->bit;
        pCur->pWaiters = &pSem->waiters;

        /* If we are woken by a give, the token was handed to us directly and the count is
           untouched. If we time out, the tick ISR removed us from the waiter mask. */
        got = !rtos_kernel_blockOn(RTOS_WAIT_SEM, pSem, timeout);
    }
    rtos_port_exitCritical(cs);
    return got;
}


void rtos_semGiveFromIsr(rtos_sem_t *pSem)
{
    if(pSem->waiters != 0)
        (void)rtos_kernel_releaseHighestWaiter(&pSem->waiters);
    else if(pSem->count < pSem->maxCount)
        ++ pSem->count;
    else if(pSem->lost < 0xFFu)
        ++ pSem->lost;                  /* binary semantics: a surplus give is dropped */
}


void rtos_semGive(rtos_sem_t *pSem)
{
    const rtos_port_cs_t cs = rtos_port_enterCritical();

    rtos_semGiveFromIsr(pSem);
    rtos_kernel_schedule();
    rtos_port_exitCritical(cs);
}


void rtos_semReset(rtos_sem_t *pSem, uint8_t count)
{
    rtos_port_cs_t cs;

    RTOS_CHECK(count <= pSem->maxCount, count, pSem->maxCount);
    cs = rtos_port_enterCritical();
    pSem->count = 0;
    pSem->lost = 0;
    /* The new tokens go to the waiters first, highest priority first, as gives would. */
    while(count-- > 0)
    {
        if(pSem->waiters != 0)
            (void)rtos_kernel_releaseHighestWaiter(&pSem->waiters);
        else
            ++ pSem->count;
    }
    rtos_kernel_schedule();
    rtos_port_exitCritical(cs);
}


/*
 * Mutex
 */

#if RTOS_CFG_RUNTIME_STATS >= 2
/** Locks that found any mutex held (rtos_getMutexContended), saturating. */
static uint16_t _contended = 0;

uint16_t rtos_mutexContended(const rtos_mutex_t *pMutex)
{
    return pMutex->contended;
}

uint16_t rtos_getMutexContended(void)
{
    return _contended;
}
#endif

void rtos_mutexInit(rtos_mutex_t *pMutex, uint8_t ceilingPrio)
{
    pMutex->ceiling = ceilingPrio;
    pMutex->owner = RTOS_NO_TASK;
    pMutex->savedPrio = 0;
    pMutex->waiters = 0;
#if RTOS_CFG_RUNTIME_STATS >= 2
    pMutex->contended = 0;
#endif
#if RTOS_MUTEX_CORES
    pMutex->cores = 0;
#endif
}


#if RTOS_MUTEX_CORES
uint8_t rtos_mutexCores(const rtos_mutex_t *pMutex)
{
    return pMutex->cores;
}
#endif


/**
 * The one lock body. rtos_mutexLock passes RTOS_FOREVER, rtos_mutexTryLock RTOS_NO_WAIT and
 * rtos_mutexLockTimeout its argument; inlined into each, the branches on the constant fold
 * away, so rtos_mutexLock is the code it always was (tc10 "mutex lock+unlock" checks).
 * Returns true if the caller owns the mutex afterwards.
 */
RTOS_KERNEL_HOT_INLINE bool lockInner(rtos_mutex_t *pMutex, rtos_tick_t timeout)
{
    rtos_tcb_t * const pCur = rtos_kernel_current();
    const rtos_port_cs_t cs = rtos_port_enterCritical();
    bool owned = true;

    RTOS_ASSERT(pCur->prio != RTOS_IDLE_TASK);
    RTOS_ASSERT(pMutex->owner != rtos_kernel_taskId(pCur));   /* Not recursive. */
    RTOS_ASSERT(pMutex->ceiling >= pCur->prio);         /* Ceiling misconfigured. */
#if RTOS_MUTEX_CORES
    pMutex->cores |= rtos_getAffinity(rtos_kernel_taskId(pCur));   /* rtos_mutexCores: one core in a correct system */
#endif

    if(pMutex->owner == RTOS_NO_TASK)
    {
        pMutex->owner = rtos_kernel_taskId(pCur);
        pMutex->savedPrio = pCur->effPrio;
#if RTOS_KERNEL_MUTEX_HELD
        ++ pCur->mutexHeld;
#endif
        if(pMutex->ceiling > pCur->effPrio)
        {
            rtos_kernel_setEffPrio(pCur, pMutex->ceiling);
        }
    }
    else
    {
        /* Held: the ceiling is too low or the owner blocked while holding the mutex. Never
           in a correct system, so count it (nosh sched, rtos_mutexContended). */
#if RTOS_CFG_RUNTIME_STATS >= 2
        if(pMutex->contended != 0xFFFFu)
            ++ pMutex->contended;
        if(_contended != 0xFFFFu)
            ++ _contended;
#endif
        if(timeout == RTOS_NO_WAIT)
            owned = false;
        else
        {
            /* Wait for the hand-over; the unlock makes us owner and raises our priority before
               we run again. */
            if(timeout == RTOS_FOREVER)
            {
                /* Deadlock check: follow the owners of the mutexes the owners are waiting for.
                   If the chain comes back to us, nobody in it can ever run again. A wait with
                   a timeout ends by itself and is not checked. */
                uint8_t owner = pMutex->owner;
                uint8_t n;
                for(n=0; n<RTOS_NUM_TASKS; ++n)
                {
                    const rtos_tcb_t * const pO = &rtos_tcbAry[owner];
                    if(pO->waitKind != RTOS_WAIT_MUTEX)
                        break;
                    owner = ((const rtos_mutex_t *)pO->pWaitObj)->owner;
                    if(owner == rtos_kernel_taskId(pCur))
                        rtos_panic(RTOS_PANIC_DEADLOCK, rtos_kernel_taskId(pCur), pMutex->owner);
                }
            }

            pMutex->waiters |= pCur->bit;
            pCur->pWaiters = &pMutex->waiters;
            if(rtos_kernel_blockOn(RTOS_WAIT_MUTEX, pMutex, timeout)  &&  timeout != RTOS_FOREVER)
                owned = false;                              /* timed out: the tick took our bit out */
            else
                RTOS_ASSERT(pMutex->owner == rtos_kernel_taskId(pCur));
    
        }
    }

    rtos_port_exitCritical(cs);
    return owned;
}


void rtos_mutexLock(rtos_mutex_t *pMutex)
{
    (void)lockInner(pMutex, RTOS_FOREVER);
}


bool rtos_mutexTryLock(rtos_mutex_t *pMutex)
{
    return lockInner(pMutex, RTOS_NO_WAIT);
}


bool rtos_mutexLockTimeout(rtos_mutex_t *pMutex, rtos_tick_t timeout)
{
    return lockInner(pMutex, timeout);
}


void rtos_mutexUnlock(rtos_mutex_t *pMutex)
{
    rtos_tcb_t * const pCur = rtos_kernel_current();
    const rtos_port_cs_t cs = rtos_port_enterCritical();

    RTOS_ASSERT(pMutex->owner == rtos_kernel_taskId(pCur));

    /* LIFO unlock order is required when holding several mutexes. */
    RTOS_ASSERT(pMutex->savedPrio <= pCur->effPrio);
    rtos_kernel_setEffPrio(pCur, pMutex->savedPrio);
#if RTOS_KERNEL_MUTEX_HELD
    -- pCur->mutexHeld;
#endif
#if RTOS_CFG_RR_SLOTS
    if(pCur->mutexHeld == 0  &&  (pCur->flags2 & RTOS_TF2_RR_PENDING) != 0)
    {
        pCur->flags2 &= (uint8_t)~RTOS_TF2_RR_PENDING;  /* the turn that ended while holding: rotate now */
        rtos_kernel_rrRotate(pCur);
    }
#if !RTOS_CFG_SMP
    if(pCur->pRqNext->effPrio != pCur->pRqNext->prio)
        rtos_kernel_rrRerank(pCur);         /* lowered at the head below a boosted sibling? */
#endif  /* on SMP the running task is out of its ring: the pick ranks it against the head */
#endif

    if(pMutex->waiters != 0)
    {
        /* Hand over to the highest waiter. It owns the mutex from this moment, so it runs
           at the ceiling from this moment: no task below the ceiling may get in between. */
        rtos_tcb_t * const pNext = rtos_kernel_releaseHighestWaiter(&pMutex->waiters);
        pMutex->owner = rtos_kernel_taskId(pNext);
        pMutex->savedPrio = pNext->effPrio;
#if RTOS_KERNEL_MUTEX_HELD
        ++ pNext->mutexHeld;
#endif
        if(pMutex->ceiling > pNext->effPrio)
        {
            rtos_kernel_setEffPrio(pNext, pMutex->ceiling);
#if RTOS_CFG_RR_SLOTS
            rtos_kernel_rrRerank(pNext);    /* made ready last in its ring, now ranks above siblings */
#endif
#if RTOS_CFG_SMP
            /* The wake-up above offered pNext to the cores at its old rank, and the core
               it may run on could have kept a task that ranks below the ceiling: offer it
               again. The schedule below is this core's only. */
            rtos_kernel_smpKick(pNext, true);
#endif
        }
    }
    else
        pMutex->owner = RTOS_NO_TASK;

    /* Dropping the effective priority may let a waiting higher priority task run, and
       a new owner at the ceiling runs before us unless we are at the ceiling ourselves. */
    rtos_kernel_schedule();
    rtos_port_exitCritical(cs);
}
