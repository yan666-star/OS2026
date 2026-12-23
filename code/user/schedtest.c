#include <ulib.h>
#include <stdio.h>
#include <string.h>

/* Challenge 1 (2414010): test driver for the additional scheduling algorithms.
 * 1) Ask the kernel to run the quantitative benchmark over one fixed workload.
 * 2) For each of several schedulers, fork real processes with different declared
 *    CPU bursts and print their finish order, so the policy differences that
 *    the benchmark predicts are also observable on real uCore processes. */

#define NPROC 5
static const int bursts[NPROC] = {8, 2, 5, 1, 4};
static const char *policies[] = {"FIFO", "SJF", "RR"};

static void
spin_msec(int ms)
{
    int start = gettime_msec();
    volatile unsigned long sink = 0;
    while (gettime_msec() - start < ms)
    {
        for (int i = 0; i < 2000; i++)
        {
            sink += i;
        }
    }
}

static void
run_policy(const char *policy)
{
    int ret = sched_select(policy);
    if (ret != 0)
    {
        cprintf("sched_select(%s) failed: %d\n", policy, ret);
        return;
    }
    cprintf("--- policy %s, declared bursts: 8 2 5 1 4 ---\n", policy);
    int pids[NPROC];
    for (int i = 0; i < NPROC; i++)
    {
        /* Set the burst before fork so the child inherits it at enqueue time. */
        lab6_setburst(bursts[i]);
        int pid = fork();
        if (pid == 0)
        {
            lab6_setburst(bursts[i]);
            int t0 = gettime_msec();
            spin_msec(bursts[i] * 20);
            cprintf("  finish burst=%d t0=%d t1=%d\n", bursts[i], t0, gettime_msec());
            exit(0);
        }
        if (pid < 0)
        {
            panic("fork failed.\n");
        }
        pids[i] = pid;
    }
    for (int i = 0; i < NPROC; i++)
    {
        waitpid(pids[i], NULL);
    }
}

int
main(void)
{
    cprintf("=== Challenge 1: scheduling algorithm test ===\n");
    cprintf("Request kernel quantitative benchmark:\n");
    int ret = sched_select("bench");
    if (ret != 0)
    {
        cprintf("sched_select(bench) failed: %d\n", ret);
        return -1;
    }

    for (int p = 0; p < (int)(sizeof(policies) / sizeof(policies[0])); p++)
    {
        run_policy(policies[p]);
    }
    cprintf("schedtest pass.\n");
    return 0;
}
