#include <defs.h>
#include <list.h>
#include <proc.h>
#include <assert.h>
#include <clock.h>
#include <default_sched.h>

/* Challenge 1 (2414010): additional classic CPU scheduling algorithms.
 * All of them plug into the existing struct sched_class framework so that
 * sched.c does not need to know any of their internal details.
 *
 *  - FIFO_scheduler     : first in, first out, non-preemptive
 *  - SJF_scheduler      : shortest job first, non-preemptive (by lab6_burst)
 *  - SRTF_scheduler     : shortest remaining time first, preemptive
 *  - PRIORITY_scheduler : static priority, non-preemptive (by lab6_priority)
 *  - HRRN_scheduler     : highest response ratio next, non-preemptive
 */

static void
algo_init(struct run_queue *rq)
{
    list_init(&rq->run_list);
    rq->lab6_run_pool = NULL;
    rq->proc_num = 0;
    if (rq->max_time_slice <= 0)
    {
        rq->max_time_slice = MAX_TIME_SLICE;
    }
}

static void
algo_enqueue_tail(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == NULL && list_empty(&proc->run_link));
    proc->rq = rq;
    list_add_before(&rq->run_list, &proc->run_link);
    rq->proc_num++;
}

static void
algo_dequeue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == rq && !list_empty(&proc->run_link));
    assert(rq->proc_num > 0);
    list_del_init(&proc->run_link);
    proc->rq = NULL;
    rq->proc_num--;
}

static struct proc_struct *
algo_pick_head(struct run_queue *rq)
{
    if (list_empty(&rq->run_list))
    {
        return NULL;
    }
    return le2proc(list_next(&rq->run_list), run_link);
}

/* A non-preemptive tick only maintains the accounting fields. It never raises
 * need_resched: the running process keeps the CPU until it blocks, yields, or
 * exits, which is exactly the definition of non-preemptive scheduling. */
static void
algo_tick_nonpreemptive(struct run_queue *rq, struct proc_struct *proc)
{
    if (proc->time_slice > 0)
    {
        proc->time_slice--;
    }
}

/* ---------------- FIFO (First In, First Out) ---------------- */
static void fifo_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    if (proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice)
    {
        proc->time_slice = rq->max_time_slice;
    }
    algo_enqueue_tail(rq, proc);
}

struct sched_class fifo_sched_class = {
    .name = "FIFO_scheduler",
    .init = algo_init,
    .enqueue = fifo_enqueue,
    .dequeue = algo_dequeue,
    .pick_next = algo_pick_head,
    .proc_tick = algo_tick_nonpreemptive,
};

/* ---------------- SJF (Shortest Job First, non-preemptive) ---------------- */
static void
sjf_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    if (proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice)
    {
        proc->time_slice = rq->max_time_slice;
    }
    assert(proc->rq == NULL && list_empty(&proc->run_link));
    proc->rq = rq;
    list_entry_t *le = &rq->run_list;
    while ((le = list_next(le)) != &rq->run_list)
    {
        struct proc_struct *p = le2proc(le, run_link);
        if (proc->lab6_burst < p->lab6_burst)
        {
            break;
        }
    }
    list_add_before(le, &proc->run_link);
    rq->proc_num++;
}

struct sched_class sjf_sched_class = {
    .name = "SJF_scheduler",
    .init = algo_init,
    .enqueue = sjf_enqueue,
    .dequeue = algo_dequeue,
    .pick_next = algo_pick_head,
    .proc_tick = algo_tick_nonpreemptive,
};

/* ---------------- SRTF (Shortest Remaining Time First, preemptive) ---------------- */
static void
srtf_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    if (proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice)
    {
        proc->time_slice = rq->max_time_slice;
    }
    assert(proc->rq == NULL && list_empty(&proc->run_link));
    proc->rq = rq;
    list_entry_t *le = &rq->run_list;
    while ((le = list_next(le)) != &rq->run_list)
    {
        struct proc_struct *p = le2proc(le, run_link);
        if (proc->lab6_burst < p->lab6_burst)
        {
            break;
        }
    }
    list_add_before(le, &proc->run_link);
    rq->proc_num++;
}

/* Decrement the remaining burst of the running process and re-schedule every
 * tick so that a newly arrived shorter job can preempt immediately. */
static void
srtf_proc_tick(struct run_queue *rq, struct proc_struct *proc)
{
    if (proc->lab6_burst > 0)
    {
        proc->lab6_burst--;
    }
    proc->need_resched = 1;
}

struct sched_class srtf_sched_class = {
    .name = "SRTF_scheduler",
    .init = algo_init,
    .enqueue = srtf_enqueue,
    .dequeue = algo_dequeue,
    .pick_next = algo_pick_head,
    .proc_tick = srtf_proc_tick,
};

/* ---------------- PRIORITY (static, non-preemptive) ---------------- */
static void
priority_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    if (proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice)
    {
        proc->time_slice = rq->max_time_slice;
    }
    assert(proc->rq == NULL && list_empty(&proc->run_link));
    proc->rq = rq;
    list_entry_t *le = &rq->run_list;
    while ((le = list_next(le)) != &rq->run_list)
    {
        struct proc_struct *p = le2proc(le, run_link);
        if (proc->lab6_priority > p->lab6_priority)
        {
            break;
        }
    }
    list_add_before(le, &proc->run_link);
    rq->proc_num++;
}

struct sched_class priority_sched_class = {
    .name = "PRIORITY_scheduler",
    .init = algo_init,
    .enqueue = priority_enqueue,
    .dequeue = algo_dequeue,
    .pick_next = algo_pick_head,
    .proc_tick = algo_tick_nonpreemptive,
};

/* ---------------- HRRN (Highest Response Ratio Next) ----------------
 * Response ratio R = (waiting_time + burst) / burst = 1 + waiting_time / burst.
 * For two processes we avoid floating point by cross multiplication:
 *   R_a > R_b  <=>  wait_a * burst_b > wait_b * burst_a
 * The ratio is evaluated at enqueue time; because HRRN is non-preemptive, the
 * ready list order stays valid until the next dispatch. */
static bool
hrrn_higher(struct proc_struct *a, struct proc_struct *b)
{
    uint64_t now = ticks;
    uint64_t wait_a = now - a->lab6_enqueue_tick;
    uint64_t wait_b = now - b->lab6_enqueue_tick;
    uint64_t burst_a = a->lab6_burst ? a->lab6_burst : 1;
    uint64_t burst_b = b->lab6_burst ? b->lab6_burst : 1;
    return wait_a * burst_b > wait_b * burst_a;
}

static void
hrrn_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    if (proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice)
    {
        proc->time_slice = rq->max_time_slice;
    }
    assert(proc->rq == NULL && list_empty(&proc->run_link));
    proc->lab6_enqueue_tick = ticks;
    proc->rq = rq;
    list_entry_t *le = &rq->run_list;
    while ((le = list_next(le)) != &rq->run_list)
    {
        struct proc_struct *p = le2proc(le, run_link);
        if (hrrn_higher(proc, p))
        {
            break;
        }
    }
    list_add_before(le, &proc->run_link);
    rq->proc_num++;
}

struct sched_class hrrn_sched_class = {
    .name = "HRRN_scheduler",
    .init = algo_init,
    .enqueue = hrrn_enqueue,
    .dequeue = algo_dequeue,
    .pick_next = algo_pick_head,
    .proc_tick = algo_tick_nonpreemptive,
};
