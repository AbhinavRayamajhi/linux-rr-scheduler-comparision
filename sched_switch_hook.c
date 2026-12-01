#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/atomic.h>
#include <linux/sched.h>
#include <linux/tracepoint-defs.h>
#include <linux/tracepoint.h>
#include <linux/string.h>
#include <linux/sched/clock.h>
#include <linux/proc_fs.h>
#include <linux/errno.h>
#include <linux/uaccess.h>
#include <linux/minmax.h>

#define MAX_ITEMS_CAPTURED 10000
#define PROC_FILE_NAME "sched_capture"
#define INSTR_BUFFER_SIZE 16

// Struct to hold the capture info
struct event_info
{
    char name[TASK_COMM_LEN];
    int prev_pid;
    int next_pid;
    unsigned int state;
    u64 current_time;
};

// Counter for linear buffer
static atomic_t event_counter = ATOMIC_INIT(0);
// Start/stop flag for context switch recording
static atomic_t is_recording = ATOMIC_INIT(0);
// Linear buffer that gets exposed to user program
static struct event_info sched_switch_capture[MAX_ITEMS_CAPTURED];
// Pointer to current tracepoint
static struct tracepoint* current_tracepoint = NULL;


// Write operation for proc_ops
static ssize_t write_to_proc(struct file * fil, const char __user* usr, size_t size, loff_t* offset)
{
    // Local buffer used to move instructions from user to proc fs
    char instr_buf[INSTR_BUFFER_SIZE];

    if (INSTR_BUFFER_SIZE - 1 < size)
    {
        printk("Error: Instruction Size is too large\n");
        return -E2BIG;
    }

    size_t res = copy_from_user(instr_buf, usr, size);
    if (res > 0) 
    {
        printk("Error: Invalid User\n");
        return -EFAULT;
    }

    instr_buf[size] = '\0';

    if(!strncmp(instr_buf, "start\n", 6))
    {
        atomic_set(&event_counter, 0);
        atomic_set(&is_recording, 1);
    }
    else if (!strncmp(instr_buf, "stop\n", 5))
    {
        atomic_set(&is_recording, 0);
    }
    else
    {
        printk("Error: Invalid instruction\n");
        return -EINVAL;
    }

    return size;
}

// Read operation for proc_ops
static ssize_t read_from_proc(struct file* fil, char __user* usr, size_t size, loff_t* offset)
{
    if(atomic_read(&is_recording)) 
        return -EBUSY;

    int num_events = atomic_read(&event_counter);

    size_t total_size;
    if (num_events >= MAX_ITEMS_CAPTURED)
        total_size = MAX_ITEMS_CAPTURED * sizeof(struct event_info);
    else
        total_size = num_events * sizeof(struct event_info);

    if (*offset >= total_size) return 0;

    size_t bytes_to_read = min_t(size_t, total_size - *offset, size);
    size_t res = copy_to_user(usr, (unsigned char *)sched_switch_capture + *offset, bytes_to_read);

    if (res > 0)
    {
        printk("Error: Invalid User\n");
        return -EFAULT;
    }
    *offset += bytes_to_read;
    return bytes_to_read;
}

// Allowed operations for current proc file
static const struct proc_ops file_operations =
{
    .proc_write = write_to_proc,
    .proc_read = read_from_proc,
};

// Find the sched_switch tracepoint and store it
static void find_tracepoint(struct tracepoint *tp, void *priv)
{
    char *tracepoint_to_find = "sched_switch";

    if (!strcmp(tp->name, tracepoint_to_find))
        current_tracepoint = tp;
}

// Probe to get info during context switch
static void handler(void* priv,
                    bool preempt,
                    struct task_struct *prev,
                    struct task_struct *next,
                    unsigned int prev_state)
{
    if (!atomic_read(&is_recording)) return;

    int index = atomic_fetch_inc(&event_counter);
    if (index >= MAX_ITEMS_CAPTURED) return;

    struct event_info* current_event = &sched_switch_capture[index];
    strscpy(current_event->name, prev->comm, TASK_COMM_LEN);
    current_event->prev_pid = prev->pid;
    current_event->next_pid = next->pid;
    current_event->state = prev_state;
    current_event->current_time = sched_clock();
}

static int custom_init(void) 
{
    printk("Module started...\n");

    for_each_kernel_tracepoint(find_tracepoint, NULL);
    if (current_tracepoint == NULL)
    {
        printk("Error : Unable to find the tracepoint\n");
        return -ENOENT;
    }

    if(!proc_create(PROC_FILE_NAME, 0600, NULL, &file_operations))
    {
        printk("Error : Unable to create proc file\n");
        return -ENOMEM;
    }

    int register_failed = tracepoint_probe_register(current_tracepoint, handler, NULL);

    if(register_failed)
    {
        printk("Error : Tracepoint registration failed\n");
        remove_proc_entry(PROC_FILE_NAME, NULL);
        return register_failed;
    }

    return 0;
}

static void custom_exit(void)
{
    tracepoint_probe_unregister(current_tracepoint, handler, NULL);
    tracepoint_synchronize_unregister();

    if(atomic_read(&event_counter) >= MAX_ITEMS_CAPTURED)
        printk("Events recorded: %d\n", MAX_ITEMS_CAPTURED);
    else
        printk("Events recorded: %d\n", atomic_read(&event_counter));

    for (int i = 0; i < 3; ++i)
    {
        printk("Event %d: %s prev_pid: %d next_pid: %d state: %u time: %llu\n",
                i,
                sched_switch_capture[i].name,
                sched_switch_capture[i].prev_pid,
                sched_switch_capture[i].next_pid,
                sched_switch_capture[i].state,
                sched_switch_capture[i].current_time);
    }

    remove_proc_entry(PROC_FILE_NAME, NULL);

    printk("Module ending...\n");
}

module_init(custom_init);
module_exit(custom_exit);

MODULE_LICENSE("GPL");
