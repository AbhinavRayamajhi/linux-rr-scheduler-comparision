#include "simulator.h"

#include <stdint.h>
#include <stddef.h>

// Simulator assumes all children arrive at 0 ns
void simulate_round_robin(struct job* jobs, int count, uint64_t quantum, uint64_t context_switch_cost)
{
    int jobs_remaining = 1;
    uint64_t cur_time = 0;
    struct job* prev_job = NULL;

    while (jobs_remaining)
    {
        jobs_remaining = 0;
        for (int job_num = 0; job_num < count; ++job_num)
        {
            struct job* cur_job = &jobs[job_num];
            if (cur_job->remaining_time == 0) continue;

            jobs_remaining = 1;

            if  (prev_job && prev_job != cur_job)
                cur_time += context_switch_cost;

            if (cur_job->first_run_time == UINT64_MAX)
                cur_job->first_run_time = cur_time;

            uint64_t cur_job_slice = (quantum <= cur_job->remaining_time) ? quantum : cur_job->remaining_time;
            cur_time += cur_job_slice;
            cur_job->remaining_time -= cur_job_slice;

            if (cur_job->remaining_time == 0)
                cur_job->completion_time = cur_time;

            prev_job = cur_job;
        }
    }
}
