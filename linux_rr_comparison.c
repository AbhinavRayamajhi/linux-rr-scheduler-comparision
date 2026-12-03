#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <time.h>

#define MAX_CHILDREN 4
#define READ_END 0
#define WRITE_END 1

pid_t child_pid[MAX_CHILDREN];
int num_children = 0;

double burn_times_ms[MAX_CHILDREN] = {500, 1000, 2000, 4000};

int do_something(double time_ms) {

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
            int res = do_something(burn_times_ms[i]);

            return res;
        }
        else {
            child_pid[num_children++] = pid;
        }
    }

    // Parent only since all children return in the for loop
    close(pipe_ends[READ_END]);
    close(pipe_ends[WRITE_END]);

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

    return 0;
}

