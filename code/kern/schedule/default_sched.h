#ifndef __KERN_SCHEDULE_SCHED_RR_H__
#define __KERN_SCHEDULE_SCHED_RR_H__

#include <sched.h>

extern struct sched_class default_sched_class;
extern struct sched_class stride_sched_class;

/* Challenge 1: additional classic scheduling algorithms */
extern struct sched_class fifo_sched_class;
extern struct sched_class sjf_sched_class;
extern struct sched_class srtf_sched_class;
extern struct sched_class priority_sched_class;
extern struct sched_class hrrn_sched_class;

/* Challenge 1: runtime scheduler switch and quantitative benchmark */
int sched_select_class(const char *name);
void sched_bench_run(void);

#endif /* !__KERN_SCHEDULE_SCHED_RR_H__ */
