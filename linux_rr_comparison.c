#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <time.h>
#include <fcntl.h>

#include "sched_capture.h"
#include "simulator.h"
#include "workload.h"

#define MAX_CHILDREN 4

#define READ_END 0
#define WRITE_END 1
#define TOTAL_ENDS 2

#define EVENT_INFO_SIZE sizeof(struct event_info)

#define BURN_TIME_MS 500
#define QUANTUM_NS 4000000
#define CONTEXT_SWITCH_COST_NS 0

struct child_stats {
    pid_t pid;
    uint64_t measured_burst_ns;
    uint64_t first_run_ns;
    uint64_t completion_ns;
};

void spawn_children(struct child_stats* children, int pipe_ends[TOTAL_ENDS]);
void start_release_wait_stop(int proc_file, int pipe_ends[TOTAL_ENDS]);
void read_events(void* data, int proc_file, size_t* bytes_out);
void analyze_events(const void* data, const size_t bytes, struct child_stats* children, uint64_t* arrival_time);

int main(void) {

    // A pipe is used to simultaneously start the CPU burning task for all children.
    int pipe_ends[2];
    if (pipe(pipe_ends) == -1) {
        perror("Pipe creation failed");
        return EXIT_FAILURE;
    }

    struct child_stats children[MAX_CHILDREN] = {0};
    spawn_children(children, pipe_ends);

    int proc_file = open("/proc/sched_capture", O_RDWR);
    if(proc_file == -1) {
        perror("Proc file open failed");
        exit(EXIT_FAILURE);
    }

    start_release_wait_stop(proc_file, pipe_ends);

    void *data = malloc(MAX_ITEMS_CAPTURED * EVENT_INFO_SIZE);
    size_t bytes_out = 0;
    read_events(data, proc_file, &bytes_out);


    if (close(proc_file) == -1) {
        perror("Close failed");
        free(data);
        return EXIT_FAILURE;
    }

    uint64_t arrival_time;
    analyze_events(data, bytes_out, children, &arrival_time);

    for (int child = 0; child < MAX_CHILDREN; ++child) {
        uint64_t turnaround_time = children[child].completion_ns - arrival_time;
        printf("Child %d total running time(ms) = %f\n", child, children[child].measured_burst_ns / 1000000.0);
        printf("Child %d turnaround time(ms)    = %f\n", child, turnaround_time / 1000000.0);
        printf("Child %d response time(ms)      = %f\n", child, (children[child].first_run_ns - arrival_time) / 1000000.0);
        printf("Child %d waiting time(ms)       = %f\n\n", child, (turnaround_time - children[child].measured_burst_ns) / 1000000.0);
    }

    struct job jobs[MAX_CHILDREN];

    for (int child = 0; child < MAX_CHILDREN; ++child) {
        jobs[child].arrival_time = 0;
        jobs[child].burst_time = children[child].measured_burst_ns;
        jobs[child].remaining_time = children[child].measured_burst_ns;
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

// If a fork or read fails, the program will exit, meaning parent's write end will be closed and all the
// blocked children will release and burn the CPU time unsupervised
void spawn_children(struct child_stats* children, int pipe_ends[TOTAL_ENDS]) {

    for (int child = 0 ; child < MAX_CHILDREN; ++child) {

        pid_t pid = fork();

        if (pid < 0) {
            perror("Fork failed");
            exit(EXIT_FAILURE);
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
                exit(EXIT_FAILURE);
            }

            close(pipe_ends[READ_END]);

            // Children call their respective CPU burning tasks
            int res = spin_cpu_ms(BURN_TIME_MS << child); // To double burn time, 500ms, 1000ms, 2000ms and 4000ms

            exit(res);
        }
        else {
            children[child].pid = pid;
        }
    }
}

void start_release_wait_stop(int proc_file, int pipe_ends[TOTAL_ENDS]) {

    if (write(proc_file, "start\n", 6) != 6) {
        perror("Proc file write failed");
        exit(EXIT_FAILURE);
    }

    close(pipe_ends[READ_END]);

    // Release the children by closing the write end
    close(pipe_ends[WRITE_END]);

    // Wait for each child
    for (int i = 0; i < MAX_CHILDREN; ++i) {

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
        exit(EXIT_FAILURE);
    }
}

void read_events(void* data, int proc_file, size_t* bytes_out) {

    size_t offset = 0;
    ssize_t current = 0;

    while ((current = read(proc_file, data + offset, EVENT_INFO_SIZE * 100))) {

        if (current == -1) {
            perror("Proc file read failed");
            exit(EXIT_FAILURE);
        }

        offset += current;
    }

    *bytes_out = offset;
}

void analyze_events(const void* data, const size_t bytes, struct child_stats* children, uint64_t* arrival_time) {

    struct event_info* cur_data;
    uint64_t prev_time[MAX_CHILDREN] = {0};
    int in_cpu_flag[MAX_CHILDREN] = {0};

    for (size_t i = 0; i < bytes; i += EVENT_INFO_SIZE) {

        cur_data = (struct event_info*) (data + i);

        for (int child = 0; child < MAX_CHILDREN; ++child) {

            if (cur_data->prev_pid == children[child].pid && in_cpu_flag[child]) {

                if (cur_data->state == 0 || cur_data->state == 128) {
                    children[child].measured_burst_ns += cur_data->current_time - prev_time[child];
                    children[child].completion_ns = cur_data->current_time;

                    if(children[child].first_run_ns == 0)
                        children[child].first_run_ns = prev_time[child];
                }

                continue;
            }

            if (cur_data->next_pid == children[child].pid) {
                prev_time[child] = cur_data->current_time;
                in_cpu_flag[child] = 1;
            }
        }
    }

    *arrival_time = children[0].first_run_ns;
    for (int child = 1; child < MAX_CHILDREN; ++child) {
        if (children[child].first_run_ns < *arrival_time)
            *arrival_time = children[child].first_run_ns;
    }
}
