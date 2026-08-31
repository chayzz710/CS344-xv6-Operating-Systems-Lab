# Schedulers

This assignment focuses on process scheduling within the xv6 operating system. The default xv6 scheduler utilizes a basic round-robin algorithm that treats all processes equally. The goal of this project is to introduce priority and proportional share mechanisms to the scheduler.

## What is Implemented

### 1. Weighted Round Robin (WRR) Scheduler
A new scheduling policy that introduces the concept of process priority. 
- Processes are assigned specific priorities via a new system call.
- The scheduler allocates CPU time slices proportionally to a process's priority, ensuring that higher-priority tasks receive more CPU time while still guaranteeing that lower-priority tasks are not starved.

### 2. Lottery Scheduler
A proportional-share scheduling algorithm based on probability.
- Processes are issued "tickets" representing their share of CPU resources.
- The scheduler holds a lottery to determine which process runs next, picking a winning ticket at random.
- This implementation ensures fairness over time, inherently avoids starvation, and naturally handles different process behaviors (such as CPU-bound versus I/O-bound processes).

For a detailed explanation of the code modifications, data structures used, and the methodology behind context switching and system calls, please refer to the included Lab Report.
