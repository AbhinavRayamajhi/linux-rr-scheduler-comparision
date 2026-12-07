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
#define CONTEXT_SWITCH_COST_NS 10000

#define METRICS_SIZE 10
#define REAL_AVG_INDEX (MAX_CHILDREN * 2)
#define SIMULATED_AVG_INDEX (REAL_AVG_INDEX + 1)

struct child_stats {
    pid_t pid;
    uint64_t measured_burst_ns;
    uint64_t first_run_ns;
    uint64_t completion_ns;
};

struct child_metrics {
    double total_runtime_ms;
    double turnaround_time_ms;
    double response_time_ms;
    double waiting_time_ms;
};

void spawn_children(struct child_stats* children, int pipe_ends[TOTAL_ENDS]);
void start_release_wait_stop(int proc_file, int pipe_ends[TOTAL_ENDS]);
void read_events(void* data, int proc_file, size_t* bytes_out);
void analyze_events(const void* data, const size_t bytes, struct child_stats* children, uint64_t* arrival_time);
void calculate_metrics(const struct child_stats* children,
                       const uint64_t arrival_time,
                       const struct job* jobs,
                       struct child_metrics* metrics);
void print_metrics(struct child_metrics* metrics);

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

    struct job jobs[MAX_CHILDREN];
    // Assuming all children arrive at 0 in simulation
    for (int child = 0; child < MAX_CHILDREN; ++child) {
        jobs[child].burst_time = children[child].measured_burst_ns;
        jobs[child].remaining_time = children[child].measured_burst_ns;
        jobs[child].first_run_time = UINT64_MAX;
        jobs[child].completion_time = 0;
    }
    simulate_round_robin(jobs, MAX_CHILDREN, QUANTUM_NS, CONTEXT_SWITCH_COST_NS);

    struct child_metrics metrics[METRICS_SIZE] = {0};
    calculate_metrics(children, arrival_time, jobs, metrics);
    print_metrics(metrics);

    free(data);
    return 0;
}

// If a fork or read fails, the program will exit, meaning parent's write end will be closed and all the blocked
// children will release and burn the CPU time unsupervised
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
            currently blocking will return 0. We can use this to have all children close their write end, read and
            enter a blocked state. Then the parent will close its write end, which will cause all reads to return 0 and
            release all the children at the same time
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

void add_metric_to_avg(struct child_metrics* avg, struct child_metrics* child) {

    avg->total_runtime_ms += child->total_runtime_ms;
    avg->turnaround_time_ms += child->turnaround_time_ms;
    avg->response_time_ms += child->response_time_ms;
    avg->waiting_time_ms += child->waiting_time_ms;
}

void average_out_metric(struct child_metrics * avg) {

    avg->total_runtime_ms /= MAX_CHILDREN;
    avg->turnaround_time_ms /= MAX_CHILDREN;
    avg->response_time_ms /= MAX_CHILDREN;
    avg->waiting_time_ms /= MAX_CHILDREN;
}

void calculate_metrics(const struct child_stats* children,
                       const uint64_t arrival_time,
                       const struct job* jobs,
                       struct child_metrics* metrics) {

    for (int child = 0; child < MAX_CHILDREN; ++child) {
        uint64_t turnaround_time_ns = children[child].completion_ns - arrival_time;
        metrics[child].total_runtime_ms = children[child].measured_burst_ns / 1000000.0;
        metrics[child].turnaround_time_ms = turnaround_time_ns / 1000000.0;
        metrics[child].response_time_ms = (children[child].first_run_ns - arrival_time) / 1000000.0;
        metrics[child].waiting_time_ms = (turnaround_time_ns - children[child].measured_burst_ns) / 1000000.0;
        add_metric_to_avg(&metrics[REAL_AVG_INDEX], &metrics[child]);
    }

    for (int child = 0; child < MAX_CHILDREN; ++child) {
        // Assuming arrival_time is 0 for all children
        uint64_t turnaround_time_ns = jobs[child].completion_time;
        metrics[child + MAX_CHILDREN].total_runtime_ms = jobs[child].burst_time / 1000000.0;
        metrics[child + MAX_CHILDREN].turnaround_time_ms = turnaround_time_ns / 1000000.0;
        metrics[child + MAX_CHILDREN].response_time_ms = jobs[child].first_run_time / 1000000.0;
        metrics[child + MAX_CHILDREN].waiting_time_ms = (turnaround_time_ns - jobs[child].burst_time) / 1000000.0;
        add_metric_to_avg(&metrics[SIMULATED_AVG_INDEX], &metrics[child + MAX_CHILDREN]);
    }

    average_out_metric(&metrics[REAL_AVG_INDEX]);
    average_out_metric(&metrics[SIMULATED_AVG_INDEX]);
}

void print_metrics(struct child_metrics* metrics) {

    printf("\nQuantum(ms): %f\nContext switch cost(ms): %f\n\n",
            QUANTUM_NS / 1000000.0,
            CONTEXT_SWITCH_COST_NS / 1000000.0);

    printf("\nReal average time:\n");
    printf("Avg turnaround time(ms): %f\n", metrics[REAL_AVG_INDEX].turnaround_time_ms);
    printf("Avg response time(ms):   %f\n", metrics[REAL_AVG_INDEX].response_time_ms);
    printf("Avg waiting time(ms):    %f\n", metrics[REAL_AVG_INDEX].waiting_time_ms);

    printf("\nSimulated average time:\n");
    printf("Avg turnaround time(ms): %f\n", metrics[SIMULATED_AVG_INDEX].turnaround_time_ms);
    printf("Avg response time(ms):   %f\n", metrics[SIMULATED_AVG_INDEX].response_time_ms);
    printf("Avg waiting time(ms):    %f\n", metrics[SIMULATED_AVG_INDEX].waiting_time_ms);

    for (int i = 0; i < MAX_CHILDREN * 2; ++i) {

        if (i == 0) printf("\nReal children data:\n");
        if (i == MAX_CHILDREN) printf("\nSimulated children data:\n");
        printf("Child %d total running time(ms): %f\n", i % MAX_CHILDREN, metrics[i].total_runtime_ms);
        printf("Child %d turnaround time(ms):    %f\n", i % MAX_CHILDREN, metrics[i].turnaround_time_ms);
        printf("Child %d response time(ms):      %f\n", i % MAX_CHILDREN, metrics[i].response_time_ms);
        printf("Child %d waiting time(ms):       %f\n", i % MAX_CHILDREN, metrics[i].waiting_time_ms);
    }
}




