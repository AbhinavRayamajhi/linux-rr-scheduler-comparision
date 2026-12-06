#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <time.h>
#include <fcntl.h>

#include "simulator.h"

#define MAX_CHILDREN 4
#define READ_END 0
#define WRITE_END 1

#define EVENT_INFO_SIZE 40
#define MAX_EVENTS 10000

#define QUANTUM_NS 4000000
#define CONTEXT_SWITCH_COST_NS 0

struct event_info
{
    char name[16];
    int prev_pid;
    int next_pid;
    unsigned int state;
    uint64_t current_time;
};

pid_t child_pid[MAX_CHILDREN];
int num_children = 0;

double burn_times_ms[MAX_CHILDREN] = {500, 1000, 2000, 4000};

uint64_t child_runtime[MAX_CHILDREN] = {0};
uint64_t child_first_run_time[MAX_CHILDREN] = {0};
uint64_t child_completion_time[MAX_CHILDREN]= {0};

int burn_CPU(double time_ms) {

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
            return 1;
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

int main(void) {

    // A pipe is used to simultaneously start the CPU burning task for all children.
    int pipe_ends[2];
    if (pipe(pipe_ends) == -1) {
        perror("Pipe creation failed");
        return EXIT_FAILURE;
    }

    pid_t pid;
    for (int i = 0 ; i < MAX_CHILDREN; ++i) {

        pid = fork();

        if (pid < 0) {
            perror("Fork failed");
            return EXIT_FAILURE;
        }
        // Child
        else if (pid == 0) {
            /*
            If read is called on an empty pipe, the read will block. If the write end is closed, then all read
            currently blocking will return 0. We can use this to have all children close their write end, read
            and enter a blocked state. Then the parent will close its write end, which will cause all reads to
            return 0 and release all the children at the same time
            */
            char temp_buf[1];
            close(pipe_ends[WRITE_END]);
            if (read(pipe_ends[READ_END], temp_buf, 1) == -1) {
                perror("Child read failed");
                close(pipe_ends[READ_END]);
                return EXIT_FAILURE;
            }
            close(pipe_ends[READ_END]);

            // Children call their respective CPU burning tasks
            int res = burn_CPU(burn_times_ms[i]);

            return res;
        }
        else {
            child_pid[num_children++] = pid;
        }
    }

    // Parent only since all children return in the for loop

    // Open proc file and send start to start recording
    int proc_file = open("/proc/sched_capture", O_RDWR);

    if(proc_file == -1) {
        perror("Proc file open failed");
        return EXIT_FAILURE;
    }

    if (write(proc_file, "start\n", 6) != 6) {
        perror("Proc file write failed");
        return EXIT_FAILURE;
    }

    close(pipe_ends[READ_END]);
    // Release the children by closing the write end
    close(pipe_ends[WRITE_END]);

    // Wait for each child
    for (int i = 0; i < num_children; ++i) {

        int status;
        pid_t wpid = wait(&status);

        if (wpid == -1) {
            perror("Wait failed");
            continue;
        }

        if (WIFSIGNALED(status)) {
            printf("Child (PID %d) killed by signal: %d\n", wpid, WTERMSIG(status));
        }
    }

    // Stop recording
    if (write(proc_file, "stop\n", 5) != 5) {
        perror("Proc file write failed");
        return EXIT_FAILURE;
    }

    void *data = malloc(MAX_EVENTS * EVENT_INFO_SIZE);
    int offset = 0;
    int current = 0;

    while ((current = read(proc_file, data + offset, EVENT_INFO_SIZE * 100))) {

        if (current == -1) {
            perror("Proc file read failed");
            return EXIT_FAILURE;
        }

        offset += current;
    }

    if (close(proc_file) == -1) {
        perror("Close failed");
        free(data);
        return EXIT_FAILURE;
    }

    uint64_t prev_time[MAX_CHILDREN] = {0};
    int in_cpu_flag[MAX_CHILDREN] = {0};
    struct event_info* cur_data;

    for (int i = 0; i < offset; i += EVENT_INFO_SIZE) {

        cur_data = (struct event_info*) (data + i);

        for (int child = 0; child < MAX_CHILDREN; ++child) {

            if (cur_data->prev_pid == child_pid[child] && in_cpu_flag[child]) {

                if (cur_data->state == 0 || cur_data->state == 128) {
                    child_runtime[child] += cur_data->current_time - prev_time[child];
                    child_completion_time[child] = cur_data->current_time;

                    if(child_first_run_time[child] == 0)
                        child_first_run_time[child] = prev_time[child];
                }

                continue;
            }

            if (cur_data->next_pid == child_pid[child]) {
                prev_time[child] = cur_data->current_time;
                in_cpu_flag[child] = 1;
            }
        }
    }

    uint64_t arrival_time = child_first_run_time[0];
    for (int child = 1; child < MAX_CHILDREN; ++child) {
        if (child_first_run_time[child] < arrival_time)
            arrival_time = child_first_run_time[child];
    }

    for (int child = 0; child < MAX_CHILDREN; ++child) {
        uint64_t turnaround_time = child_completion_time[child] - arrival_time;
        printf("Child %d total running time(ms) = %f\n", child, child_runtime[child] / 1000000.0);
        printf("Child %d turnaround time(ms)    = %f\n", child, turnaround_time / 1000000.0);
        printf("Child %d response time(ms)      = %f\n", child, (child_first_run_time[child] - arrival_time) / 1000000.0);
        printf("Child %d waiting time(ms)       = %f\n\n", child, (turnaround_time - child_runtime[child]) / 1000000.0);
    }

    struct job jobs[MAX_CHILDREN];

    for (int child = 0; child < MAX_CHILDREN; ++child) {
        jobs[child].arrival_time = 0;
        jobs[child].burst_time = child_runtime[child];
        jobs[child].remaining_time = child_runtime[child];
        jobs[child].first_run_time = UINT64_MAX;
        jobs[child].completion_time = 0;
    }

    simulate_round_robin(jobs, MAX_CHILDREN, QUANTUM_NS, CONTEXT_SWITCH_COST_NS);

    printf("Simulator Results\n");
    for (int child = 0; child < MAX_CHILDREN; ++child) {
        uint64_t turnaround_time = jobs[child].completion_time - jobs[child].arrival_time;
        printf("Child %d total running time(ms) = %f\n", child, jobs[child].burst_time / 1000000.0);
        printf("Child %d turnaround time(ms)    = %f\n", child, turnaround_time / 1000000.0);
        printf("Child %d response time(ms)      = %f\n", child, (jobs[child].first_run_time - jobs[child].arrival_time) / 1000000.0);
        printf("Child %d waiting time(ms)       = %f\n\n", child, (turnaround_time -jobs[child].burst_time) / 1000000.0);
    }

    return 0;
}

