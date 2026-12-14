/**
 * @file rtos_dyntask.c
 * The dynamic task API (RTOS_CFG_DYNAMIC_TASKS): a task ends itself with rtos_exit, another
 * context reaps the terminated slot with rtos_reapTask, and rtos_startTask fills an unused
 * slot while the scheduler runs. The life cycle itself (the TERMINATED state, the deafness
 * of a terminated task, rtos_kernel_tcbReset as the one producer of UNUSED) is in
 * rtos_kernel.c and is there in every configuration; this file only adds the calls. The
 * rules and the reasons are in nornDocs design.md, "Task life cycle".
 *
 * These calls report errors as rtos_err_t instead of panicking, because their arguments
 * come from a running system (a shell, a supervisor) rather than from main(). What cannot
 * be reported back, a context that must not make the call at all, is still RTOS_CHECK.
 */

#include <string.h>
#include "rtos.h"
#include "rtos_assert.h"
#include "rtos_kernel.h"

#if RTOS_CFG_DYNAMIC_TASKS

/* A port that knows whether it is inside an interrupt defines RTOS_PORT_IN_ISR(); the
   others cannot tell and the rule is documented. */
#ifdef RTOS_PORT_IN_ISR
# define inIsr()    RTOS_PORT_IN_ISR()
#else
# define inIsr()    false
#endif


void rtos_exit(void)
{
    rtos_tcb_t * const pCur = rtos_kernel_current();

    RTOS_CHECK(!inIsr(), rtos_kernel_taskId(pCur), RTOS_ERR_CONTEXT);
    RTOS_CHECK(pCur->prio != RTOS_IDLE_TASK, RTOS_IDLE_TASK, RTOS_ERR_ARG);

    /* Interrupts stay off from here: rtos_kernel_taskExit takes the critical section
       itself (nestable) and never returns. */
    (void)rtos_port_enterCritical();
#if RTOS_CFG_WATCHDOG
    rtos_kernel_wdtForget(rtos_kernel_taskId(pCur));   /* an exit on purpose is not a missed check-in */
#endif
    rtos_kernel_taskExit();
}


rtos_err_t rtos_reapTask(uint8_t taskId)
{
    rtos_tcb_t *pT;
    rtos_port_ctx_t ctx;
    rtos_port_cs_t cs;

    if(inIsr())
        return RTOS_ERR_CONTEXT;
    if(taskId == RTOS_IDLE_TASK  ||  taskId >= RTOS_NUM_TASKS  ||  &rtos_tcbAry[taskId] == rtos_kernel_current())
        return RTOS_ERR_ARG;
    pT = &rtos_tcbAry[taskId];

    cs = rtos_port_enterCritical();
    if(pT->taskFunc == NULL  ||  pT->waitKind != RTOS_WAIT_TERMINATED)
    {
        rtos_port_exitCritical(cs);
        return RTOS_ERR_STATE;
    }
    /* What rtos_kernel_tcbReset relies on: a terminated task is in no list and owns
       nothing (the exit checked the mutexes). With RTOS_CFG_RR_SLOTS the bit is the
       slot's, set while a sibling is ready: the ring says whether this task is in it. */
    RTOS_ASSERT(!RTOS_KERNEL_IS_READY(pT));
    RTOS_ASSERT((pT->flags & RTOS_TF_IN_TIMED_LIST) == 0  &&  pT->pWaiters == NULL);
    RTOS_ASSERT(pT->mutexHeld == 0);
    ctx = pT->ctx;
#if RTOS_CFG_WATCHDOG
    rtos_kernel_wdtForget(taskId);
#endif
    rtos_kernel_tcbReset(taskId);
    rtos_port_exitCritical(cs);

    /* Outside the critical section: the host port calls free() here. */
    rtos_port_freeStack(ctx);
    return RTOS_OK;
}


/** The stack pattern (RTOS_CFG_STACK_CHECK) over the whole area, before the critical
    section: the area is the caller's until the task exists, so nothing else writes it, and
    the interrupt-off window of a start does not grow with the stack (a 4 KB fill is about
    1300 cycles on the ESP32, five times the rest of the start). The kernel then creates
    the task without filling (rtos_kernel_createTaskPrefilled). */
static void stackFill(uint8_t *stackArea, size_t stackSize)
{
#if RTOS_CFG_STACK_CHECK
    memset(stackArea, RTOS_STACK_FILL, stackSize);  /* word stores where the libc has them: a byte loop is 7 cycles a byte on the ESP32 */
#else
    (void)stackArea;
    (void)stackSize;
#endif
}

/** True if \a stackArea of \a stackSize passes rtos_createTask's checks: the same trimming
    it does, so that they are known to pass. */
static bool stackUsable(const uint8_t *stackArea, size_t stackSize)
{
    const size_t misalign = (size_t)((uintptr_t)stackArea % RTOS_PORT_STACK_ALIGN);
    size_t usable = stackSize;
    if(misalign != 0)
    {
        const size_t skip = RTOS_PORT_STACK_ALIGN - misalign;
        if(usable <= skip)
            return false;
        usable -= skip;
    }
    usable -= usable % RTOS_PORT_STACK_ALIGN;
    return usable >= RTOS_PORT_MIN_STACK;
}


rtos_err_t rtos_startTask( uint8_t prio
                         , rtos_taskFunc_t taskFunc
                         , void *arg
                         , uint8_t *stackArea
                         , size_t stackSize
                         )
{
    rtos_port_cs_t cs;

    if(inIsr())
        return RTOS_ERR_CONTEXT;
    if(prio < 1  ||  prio >= RTOS_KERNEL_SLOTS_END  ||  taskFunc == NULL  ||  stackArea == NULL
       ||  !stackUsable(stackArea, stackSize))
        return RTOS_ERR_ARG;

    /* The slot's state first, under the lock, so that a refused start touches nothing: a
       start on a live slot with that task's own stack must not write it. Then the fill
       with interrupts on, then the check again: the slot may have been taken meanwhile
       (another core, another task), and the fill then wrote the caller's area only. */
    cs = rtos_port_enterCritical();
    if(rtos_tcbAry[prio].taskFunc != NULL)
    {
        rtos_port_exitCritical(cs);
        return RTOS_ERR_BUSY;
    }
    rtos_port_exitCritical(cs);
    stackFill(stackArea, stackSize);
    cs = rtos_port_enterCritical();
    if(rtos_tcbAry[prio].taskFunc != NULL)
    {
        rtos_port_exitCritical(cs);
        return RTOS_ERR_BUSY;
    }
    rtos_kernel_createTaskPrefilled(prio, taskFunc, arg, stackArea, stackSize);
    rtos_kernel_schedule();             /* the new task may be the highest ready one */
    rtos_port_exitCritical(cs);
    return RTOS_OK;
}


#if RTOS_CFG_RR_SLOTS
/** True if extra id \a taskId is unused and \a slot's group has room for one more. The
    group ring is anchored at the slot's primary, used or not, and bounded by
    RTOS_CFG_RR_MAX_GROUP with the primary counted (rtos_createTaskInSlot checks the same).
    Interrupts disabled. */
static bool slotTakes(uint8_t taskId, uint8_t slot)
{
    const rtos_tcb_t * const pPrim = &rtos_tcbAry[slot];
    const rtos_tcb_t *p;
    uint8_t members = 1;

    if(rtos_tcbAry[taskId].taskFunc != NULL)
        return false;
    for(p = pPrim->pGrpNext; p != pPrim; p = p->pGrpNext)
        ++ members;
    return members < RTOS_CFG_RR_MAX_GROUP;
}

rtos_err_t rtos_startTaskInSlot( uint8_t taskId
                               , uint8_t slot
                               , uint16_t sliceTicks
                               , rtos_taskFunc_t taskFunc
                               , void *arg
                               , uint8_t *stackArea
                               , size_t stackSize
                               )
{
    rtos_port_cs_t cs;

    if(inIsr())
        return RTOS_ERR_CONTEXT;
    if(taskId < RTOS_KERNEL_SLOTS_END  ||  taskId >= RTOS_NUM_TASKS  ||  slot < 1  ||  slot >= RTOS_KERNEL_SLOTS_END
       ||  taskFunc == NULL  ||  stackArea == NULL  ||  !stackUsable(stackArea, stackSize))
        return RTOS_ERR_ARG;

    /* As in rtos_startTask: the checks under the lock first, so that a refused start
       touches nothing, the fill with interrupts on, the checks again. */
    cs = rtos_port_enterCritical();
    if(!slotTakes(taskId, slot))
    {
        rtos_port_exitCritical(cs);
        return RTOS_ERR_BUSY;
    }
    rtos_port_exitCritical(cs);
    stackFill(stackArea, stackSize);
    cs = rtos_port_enterCritical();
    if(!slotTakes(taskId, slot))
    {
        rtos_port_exitCritical(cs);
        return RTOS_ERR_BUSY;
    }
    rtos_kernel_createTaskInSlotPrefilled(taskId, slot, sliceTicks, taskFunc, arg, stackArea, stackSize);
    rtos_kernel_schedule();             /* the new member may be the one to run here */
    rtos_port_exitCritical(cs);
    return RTOS_OK;
}
#endif  /* RTOS_CFG_RR_SLOTS */


const char *rtos_errName(rtos_err_t e)
{
    switch(e)
    {
    case RTOS_OK:           return "ok";
    case RTOS_ERR_BUSY:     return "busy";
    case RTOS_ERR_STATE:    return "state";
    case RTOS_ERR_ARG:      return "argument";
    case RTOS_ERR_CONTEXT:  return "context";
    default:                return "?";
    }
}

#else
typedef int rtos_dyntask_unused_t;
#endif  /* RTOS_CFG_DYNAMIC_TASKS */
