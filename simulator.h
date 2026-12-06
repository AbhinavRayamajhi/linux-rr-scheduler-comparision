#ifndef SIMULATOR_H
#define SIMULATOR_H

#include <stdint.h>

// Time in ns
struct job {
    uint64_t arrival_time;
    uint64_t burst_time;
    uint64_t remaining_time;
    uint64_t first_run_time;
    uint64_t completion_time;
};

// Runs round robin over jobs, filling in first_run_time and completion_time
void simulate_round_robin(struct job* jobs, int count, uint64_t quantum, uint64_t context_switch_cost);

#endif
