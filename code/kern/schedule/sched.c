#include <list.h>
#include <sync.h>
#include <proc.h>
#include <sched.h>
#include <stdio.h>
#include <assert.h>
#include <default_sched.h>
#include <string.h>

// the list of timer
static list_entry_t timer_list;

static struct sched_class *sched_class;

static struct run_queue *rq;

static inline void
sched_class_enqueue(struct proc_struct *proc)
{
    if (proc != idleproc)
    {
        sched_class->enqueue(rq, proc);
    }
}

static inline void
sched_class_dequeue(struct proc_struct *proc)
{
    sched_class->dequeue(rq, proc);
}

static inline struct proc_struct *
sched_class_pick_next(void)
{
    return sched_class->pick_next(rq);
}

void sched_class_proc_tick(struct proc_struct *proc)
{
    if (proc != idleproc)
    {
        sched_class->proc_tick(rq, proc);
    }
    else
    {
        proc->need_resched = 1;
    }
}

static struct run_queue __rq;

void sched_init(void)
{
    list_init(&timer_list);

#ifdef SCHED_ALGO_FIFO
    sched_class = &fifo_sched_class;
#elif defined(SCHED_ALGO_SJF)
    sched_class = &sjf_sched_class;
#elif defined(SCHED_ALGO_SRTF)
    sched_class = &srtf_sched_class;
#elif defined(SCHED_ALGO_PRIORITY)
    sched_class = &priority_sched_class;
#elif defined(SCHED_ALGO_HRRN)
    sched_class = &hrrn_sched_class;
#elif defined(SCHED_ALGO_RR)
    sched_class = &default_sched_class;
#else
    sched_class = &stride_sched_class;
#endif

    rq = &__rq;
    rq->max_time_slice = MAX_TIME_SLICE;
    sched_class->init(rq);

    cprintf("sched class: %s\n", sched_class->name);
}

void wakeup_proc(struct proc_struct *proc)
{
    assert(proc->state != PROC_ZOMBIE);
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        if (proc->state != PROC_RUNNABLE)
        {
            proc->state = PROC_RUNNABLE;
            proc->wait_state = 0;
            if (proc != current)
            {
                sched_class_enqueue(proc);
            }
        }
        else
        {
            warn("wakeup runnable process.\n");
        }
    }
    local_intr_restore(intr_flag);
}

//LAB4 function3 2414010
//lab6 function2 2411641 薛健
void schedule(void)
{
    bool intr_flag;
    struct proc_struct *next;

    local_intr_save(intr_flag);
    {
        current->need_resched = 0;
        if (current->state == PROC_RUNNABLE)
        {
            sched_class_enqueue(current);
        }
        next = sched_class_pick_next();
        if (next != NULL)
        {
            sched_class_dequeue(next);
        }
        else
        {
            next = idleproc;
        }
        if (next != current)
        {
            proc_run(next);
        }
    }
    local_intr_restore(intr_flag);
}

/* Challenge 1: switch the active scheduler at runtime and migrate all ready
 * processes from the old run-queue organization to the new one. */
int
sched_select_class(const char *name)
{
    if (strcmp(name, "bench") == 0)
    {
        sched_bench_run();
        return 0;
    }
    struct sched_class *target = NULL;
    if (strcmp(name, "RR") == 0)
    {
        target = &default_sched_class;
    }
    else if (strcmp(name, "stride") == 0)
    {
        target = &stride_sched_class;
    }
    else if (strcmp(name, "FIFO") == 0)
    {
        target = &fifo_sched_class;
    }
    else if (strcmp(name, "SJF") == 0)
    {
        target = &sjf_sched_class;
    }
    else if (strcmp(name, "SRTF") == 0)
    {
        target = &srtf_sched_class;
    }
    else if (strcmp(name, "PRIORITY") == 0)
    {
        target = &priority_sched_class;
    }
    else if (strcmp(name, "HRRN") == 0)
    {
        target = &hrrn_sched_class;
    }
    else
    {
        return -1;
    }

    bool intr_flag;
    local_intr_save(intr_flag);
    {
        struct proc_struct *migrated[64];
        int n = 0;
        struct proc_struct *p;
        /* Drain the old run queue using the old policy. */
        while ((p = sched_class_pick_next()) != NULL)
        {
            sched_class_dequeue(p);
            p->time_slice = 0;
            if (n < 64)
            {
                migrated[n++] = p;
            }
        }
        /* Clear both link representations before inserting into the new one. */
        for (int i = 0; i < n; i++)
        {
            skew_heap_init(&migrated[i]->lab6_run_pool);
            list_init(&migrated[i]->run_link);
        }
        sched_class = target;
        rq->max_time_slice = MAX_TIME_SLICE;
        sched_class->init(rq);
        for (int i = 0; i < n; i++)
        {
            sched_class_enqueue(migrated[i]);
        }
        cprintf("sched class: %s\n", sched_class->name);
    }
    local_intr_restore(intr_flag);
    return 0;
}
