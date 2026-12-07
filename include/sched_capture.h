#ifndef SCHED_CAPTURE_H
#define SCHED_CAPTURE_H

#include <linux/types.h> // for __u32, __u64 and __s32 in both kernel and userspace

#define MAX_ITEMS_CAPTURED 10000
#define PROC_FILE_NAME "sched_capture"
#define SCHED_COMM_LEN 16 // kernel has TASK_COMM_LEN for task names of same size

struct event_info {
    char name[SCHED_COMM_LEN];
    __s32 prev_pid;
    __s32 next_pid;
    __u32 state;
    __u32 padding; // explicit padding, since compiler silently pads from 36 to 40 bytes
    __u64 current_time;
};

#endif

