#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <stdint.h>
#include <time.h>

#include "workload.h"

int spin_cpu_ms(double time_ms) {

    // Clocks to calculate elapsed time in current child process
    // CLOCK_PROCESS_CPUTIME_ID only calculates time elapsed inside current process
    struct timespec start, now;
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &start) == -1) {
        perror("Could not get clock time");
        return 1;
    }

    // Volatile is necessary to ensure compiler does not optimize loop
    volatile uint64_t work_result = 0;

    while (1) {

        for (int i = 0; i < 10000000; ++i) {
            work_result += i * 3;
        }

        if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &now) == -1) {
            perror("Could not get clock time");
            return -1;
        }

        double elapsed_time = (now.tv_sec - start.tv_sec) * 1000.0
                            + (now.tv_nsec - start.tv_nsec) / 1000000.0;

        if (elapsed_time >= time_ms) {
            printf("Child (PID %d, Time: %f) finished\n", getpid(), elapsed_time);
            break;
        }
    }

    return 0;
}

