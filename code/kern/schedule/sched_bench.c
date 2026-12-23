#include <defs.h>
#include <string.h>
#include <stdio.h>
#include <default_sched.h>

/* Challenge 1 (2414010): quantitative comparison of classic scheduling
 * algorithms on one identical synthetic workload.
 *
 * Metrics reported for every algorithm:
 *   - average turnaround time   = finish - arrival
 *   - average waiting time      = turnaround - burst
 *   - average weighted turnaround = turnaround / burst (x100 fixed point)
 *   - maximum / minimum wait    = fairness spread
 *   - CPU utilization           = busy ticks / makespan
 *
 * All values are in integer ticks; fixed-point ratios are scaled by 100.
 */

#define BENCH_JOBS 6
#define RR_QUANTUM 2

struct bench_job
{
    int arrival;
    int burst;
    int priority;
    int remaining;
    int start;
    int finish;
    int waited;
    bool done;
};

/* arrival, burst, priority -- deliberately varied so that short/long jobs and
 * high/low priorities interleave and expose the differences between policies. */
static const struct bench_job workload[BENCH_JOBS] = {
    {0, 6, 2},
    {1, 3, 4},
    {2, 8, 1},
    {3, 2, 5},
    {4, 4, 3},
    {5, 5, 3},
};

enum bench_algo
{
    ALGO_FIFO = 0,
    ALGO_SJF,
    ALGO_SRTF,
    ALGO_PRIORITY,
    ALGO_HRRN,
    ALGO_RR,
    ALGO_COUNT
};

static const char *algo_name[ALGO_COUNT] = {
    "FIFO", "SJF", "SRTF", "PRIORITY", "HRRN", "RR(q=2)"
};

static bool
is_preemptive(enum bench_algo a)
{
    return a == ALGO_SRTF || a == ALGO_RR;
}

/* Pick a job from the set of arrived, unfinished jobs. */
static int
pick_job(enum bench_algo a, struct bench_job jobs[], int t, int rr_front)
{
    int best = -1;
    for (int i = 0; i < BENCH_JOBS; i++)
    {
        if (jobs[i].arrival > t || jobs[i].done)
        {
            continue;
        }
        if (best < 0)
        {
            best = i;
            continue;
        }
        switch (a)
        {
        case ALGO_FIFO:
            /* earliest arrival wins (job order == arrival order) */
            break;
        case ALGO_SJF:
            if (jobs[i].burst < jobs[best].burst)
            {
                best = i;
            }
            break;
        case ALGO_SRTF:
            if (jobs[i].remaining < jobs[best].remaining)
            {
                best = i;
            }
            break;
        case ALGO_PRIORITY:
            if (jobs[i].priority > jobs[best].priority)
            {
                best = i;
            }
            break;
        case ALGO_HRRN:
        {
            /* R = (wait + burst) / burst, wait = t - arrival - (burst - remaining) */
            int wait_i = t - jobs[i].arrival - (jobs[i].burst - jobs[i].remaining);
            int wait_b = t - jobs[best].arrival - (jobs[best].burst - jobs[best].remaining);
            if (wait_i * jobs[best].burst > wait_b * jobs[i].burst)
            {
                best = i;
            }
            break;
        }
        case ALGO_RR:
            /* start scanning from rr_front to honour round-robin order */
            if (rr_front >= 0 && jobs[rr_front].arrival <= t && !jobs[rr_front].done)
            {
                return rr_front;
            }
            break;
        default:
            break;
        }
    }
    return best;
}

static void
run_one(enum bench_algo a)
{
    struct bench_job jobs[BENCH_JOBS];
    memcpy(jobs, workload, sizeof(jobs));
    for (int i = 0; i < BENCH_JOBS; i++)
    {
        jobs[i].remaining = jobs[i].burst;
        jobs[i].start = -1;
        jobs[i].finish = -1;
        jobs[i].waited = 0;
        jobs[i].done = 0;
    }

    int t = 0, running = -1, slice_left = 0, rr_front = -1;
    int busy = 0, finished = 0;
    int rr_order[BENCH_JOBS], rr_head = 0, rr_tail = 0;

    while (finished < BENCH_JOBS)
    {
        /* Enqueue newly arrived jobs at the tail of the RR queue. */
        for (int i = 0; i < BENCH_JOBS; i++)
        {
            if (jobs[i].arrival == t)
            {
                rr_order[rr_tail++ % BENCH_JOBS] = i;
            }
        }
        /* Drop finished / not-yet-arrived entries from the RR queue front. */
        while (rr_head < rr_tail)
        {
            int idx = rr_order[rr_head % BENCH_JOBS];
            if (jobs[idx].arrival <= t && !jobs[idx].done)
            {
                break;
            }
            rr_head++;
        }
        rr_front = rr_head < rr_tail ? rr_order[rr_head % BENCH_JOBS] : -1;

        int pick;
        if (!is_preemptive(a) && running >= 0 && !jobs[running].done)
        {
            pick = running; /* non-preemptive: keep running until it completes */
        }
        else if (a == ALGO_RR)
        {
            pick = pick_job(a, jobs, t, rr_front);
            if (slice_left <= 0)
            {
                slice_left = RR_QUANTUM;
            }
        }
        else
        {
            pick = pick_job(a, jobs, t, -1);
        }

        if (pick < 0)
        {
            t++; /* CPU idle */
            continue;
        }

        if (jobs[pick].start < 0)
        {
            jobs[pick].start = t;
        }
        /* Every other ready job waits one tick. */
        for (int i = 0; i < BENCH_JOBS; i++)
        {
            if (i != pick && jobs[i].arrival <= t && !jobs[i].done)
            {
                jobs[i].waited++;
            }
        }

        jobs[pick].remaining--;
        busy++;
        if (a == ALGO_RR)
        {
            slice_left--;
            if (jobs[pick].remaining == 0)
            {
                rr_head++;
            }
            else if (slice_left == 0)
            {
                /* move to tail of RR queue */
                rr_order[rr_tail++ % BENCH_JOBS] = pick;
                rr_head++;
            }
        }

        if (jobs[pick].remaining == 0)
        {
            jobs[pick].finish = t + 1;
            jobs[pick].done = 1;
            finished++;
            running = -1;
        }
        else
        {
            running = pick;
        }
        t++;
    }

    long long sum_turn = 0, sum_wait = 0, sum_weighted = 0;
    int max_wait = 0, min_wait = 1 << 30;
    for (int i = 0; i < BENCH_JOBS; i++)
    {
        int turn = jobs[i].finish - jobs[i].arrival;
        int wait = jobs[i].waited;
        sum_turn += turn;
        sum_wait += wait;
        sum_weighted += (100 * turn) / jobs[i].burst;
        if (wait > max_wait)
        {
            max_wait = wait;
        }
        if (wait < min_wait)
        {
            min_wait = wait;
        }
    }
    int util = (100 * busy) / t;

    long long weighted_avg = sum_weighted / BENCH_JOBS; /* scaled by 100 */
    cprintf("[%s] avg_turnaround=%d.%02d avg_wait=%d.%02d "
            "avg_weighted=%d.%02d wait_spread=%d cpu_util=%d%% makespan=%d\n",
            algo_name[a], (int)(sum_turn / BENCH_JOBS), (int)(sum_turn % BENCH_JOBS),
            (int)(sum_wait / BENCH_JOBS), (int)(sum_wait % BENCH_JOBS),
            (int)(weighted_avg / 100), (int)(weighted_avg % 100),
            max_wait - min_wait, util, t);
}

void
sched_bench_run(void)
{
    cprintf("\n=== Challenge 1: Scheduling Algorithms Quantitative Comparison ===\n");
    cprintf("Workload (arrival, burst, priority): ");
    for (int i = 0; i < BENCH_JOBS; i++)
    {
        cprintf("J%d(%d,%d,%d) ", i, workload[i].arrival,
                workload[i].burst, workload[i].priority);
    }
    cprintf("\n");
    for (int a = 0; a < ALGO_COUNT; a++)
    {
        run_one((enum bench_algo)a);
    }
    cprintf("Scope: FIFO simple/starvation-prone; SJF min avg wait needs burst; "
            "SRTF best avg response but starvation; PRIORITY for real-time; "
            "HRRN balances fairness via aging; RR fair for time-sharing.\n");
    cprintf("=== End of Comparison ===\n\n");
}
