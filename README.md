# LINUX SCHEDULER COMPARED TO SIMULATED ROUND ROBIN SCHEDULER

This program contains a kernel module that hooks into the Kernel's (6.12.113+deb13-amd64) sched_switch tracepoint to get real scheduling information. It is paired with a user program that tells the module when to start and stop recording the events, spawns a set of child processes (4) that run a simple CPU task for a set amount of time (500ms, 1000ms, 2000ms and 4000ms). The user program also simulates the same processes for a custom round-robin scheduler and compares the two on average waiting time, response time and turnaround times.

## HOW IT WORKS

- The module hooks into the sched_switch tracepoint to record the kernel process. The module has to find sched_switch by name since it isn't exported to modules on this version of the kernel. It also defines the read and write operation on a virtual proc file used to communicate between the module and the user program. It waits on the start command from the user program through this proc file to start recording.
- The user program spawns four CPU-bound children which are blocked by reading an empty pipe. After all children spawn, the program starts the module recording by opening the proc file and writing start\n to the proc file (NOTE:\n is required for the commands). The program then releases all children by closing the write end of the pipe which wakes up all the blocked children by returning 0 on the read.
- The module records all the ongoing context switches and stores them in an internal buffer (generous size of 10000 events, the workload has been tested and only occupies around 2000 indices). Each record is 40 bytes, the record struct is defined in include/sched_capture.h. Any reads are refused while the module is recording with a flag (is_recording)
- Once the children stop, the user program sends the stop\n command to the module to stop the recording. Then it reads the proc file, which exposes the module's internal buffer, and copies the scheduling information to its own array. Finally it closes the proc file.
- The user program then computes the arrival time, burst time, and completion time to calculate the turnaround, response and waiting time for the four children. 
- It also sends the burst info into the simulator, which simulates the four child processes(without the background tasks that are present in the actual run) and calculates an independent turnaround, response and waiting time for the children in the simulation.
- Finally the program calculates all the average turnaround, response and waiting times and prints all the metrics for the user.

## REQUIREMENTS

- Debian VM with kernel 6.12.113+deb13-amd64 with headers installed, gcc, make and root access
```
sudo apt update
sudo apt install linux-headers-$(uname -r)
sudo apt install gcc libc6-dev
sudo apt install make
```
- The VM must be set to 1 CPU (multi-core scheduling not covered by this program)

## BUILD
- make builds the module and the user program in build/. make module can be used to build just the module (build/module/sched_switch_hook.ko)
- make clean cleans up all the intermediates for the module and deletes the build folder

## RUN

To run the user program, first build the program and follow the three steps in order (IMPORTANT!!! module has to be loaded before running the user program) from the program root directory:
```
sudo insmod build/module/sched_switch_hook.ko
sudo build/linux_rr
sudo rmmod sched_switch_hook
```

## SETTINGS

The quantum for the rr simulator is 4ms and the context_switch_cost is 0.01ms. Both can be changed in src/linux_rr_comparison.c (they are macros at the top named QUANTUM_NS and CONTEXT_SWITCH_COST_NS. Both values are set in nanoseconds). The program has to be rebuilt if values are changed.


## RESULTS

Example run on an Oracle Virtual Box VM with kernel (6.12.113+deb13-amd64) and one CPU:

```
Child (PID 4522, Time: 505.016248) finished
Child (PID 4523, Time: 1003.795572) finished
Child (PID 4524, Time: 2001.932378) finished
Child (PID 4525, Time: 4005.181664) finished

Quantum(ms): 4.000000
Context switch cost(ms): 0.010000


Real average time:
Avg turnaround time(ms): 4693.064371
Avg response time(ms):   9.122578
Avg waiting time(ms):    2813.211563

Simulated average time:
Avg turnaround time(ms): 4652.140358
Avg response time(ms):   6.015000
Avg waiting time(ms):    2772.287550

Real children data:
Child 0 total running time(ms): 505.238281
Child 0 turnaround time(ms):    2071.976621
Child 0 response time(ms):      12.160805
Child 0 waiting time(ms):       1566.738340
Child 1 total running time(ms): 1004.642848
Child 1 turnaround time(ms):    3563.429328
Child 1 response time(ms):      17.453448
Child 1 waiting time(ms):       2558.786480
Child 2 total running time(ms): 2002.719660
Child 2 turnaround time(ms):    5565.096669
Child 2 response time(ms):      6.876057
Child 2 waiting time(ms):       3562.377009
Child 3 total running time(ms): 4006.810443
Child 3 turnaround time(ms):    7571.754865
Child 3 response time(ms):      0.000000
Child 3 waiting time(ms):       3564.944422

Simulated children data:
Child 0 total running time(ms): 505.238281
Child 0 turnaround time(ms):    2022.278281
Child 0 response time(ms):      0.000000
Child 0 waiting time(ms):       1517.040000
Child 1 total running time(ms): 1004.642848
Child 1 turnaround time(ms):    3526.681129
Child 1 response time(ms):      4.010000
Child 1 waiting time(ms):       2522.038281
Child 2 total running time(ms): 2002.719660
Child 2 turnaround time(ms):    5526.390789
Child 2 response time(ms):      8.020000
Child 2 waiting time(ms):       3523.671129
Child 3 total running time(ms): 4006.810443
Child 3 turnaround time(ms):    7533.211232
Child 3 response time(ms):      12.030000
Child 3 waiting time(ms):       3526.400789
```

We can see that the average turnaround time, response time, and waiting time for the simulator are faster than the averages for the real scheduler (turnaround faster by 40.924013 ms, response time by 3.107578 ms and waiting time by 40.924013 ms). A possible reason for this could be that the actual scheduler has to deal with background tasks that are also competing for time on the CPU. This means that there is a context switch cost to switch in and out these background processes, while the simulator only accounts for the context switch cost for the 4 children. This may account for the gap, but I did not measure the difference.

## LIMITATIONS
- Loading a Kernel module requires root access so it cannot run on the school server and needs to be built in a VM with the above mentioned requirements.
- The simulator does not take into account the background tasks that the real run has to schedule into the CPU as well.
- The VM is single CPU only so multicore scheduling is not captured
- The children spawned are CPU-bound so scheduling behavior of I/O events are not captured
- The arrival time in the real scheduling is taken from the first child's switch in, the rest of the children arrive microseconds later so the turnaround time and response time are not 100% accurate
- Similarly, the arrival time in the simulator is assumed to be 0 for all children to represent that they all got scheduled at the same time
- If a fork fails while there are children already blocking on the pipe, the program exits which closes the write end of the pipe and causes the blocking children to release unsupervised
- 0.01 ms for the context switch cost is a chosen value and does not represent the actual context switch time of the kernel
