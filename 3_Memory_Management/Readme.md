# Memory Management

This assignment focuses on optimizing how the xv6 kernel handles physical memory allocation and page mapping. Standard xv6 uses an "eager" memory allocation strategy, which can be highly inefficient and limits process sizes strictly to the available physical RAM.

## What is Implemented

### 1. Copy-on-Write (COW) Fork
An optimization for process creation.
- Replaces the standard behavior of copying a parent's entire memory space to the child during a `fork()` system call.
- Instead, parent and child initially share the same read-only physical pages. 
- A private copy of a page is only allocated and mapped when one of the processes attempts to modify it (triggering a page fault). This drastically reduces memory waste, especially in `fork-exec` patterns.

### 2. Demand Paging with Swapping
A mechanism to support lazy memory allocation and enable processes to use more memory than the physical RAM available.
- Memory pages are only allocated when a process actually attempts to access them.
- When physical memory is exhausted, a swapping daemon selects a "victim" page using a Most Recently Used (MRU) policy and moves it to a backing store (disk swap file).
- The system handles the complexities of tracking page states, suspending processes during I/O operations, and seamlessly swapping pages back into memory upon access.

For a comprehensive breakdown of the page fault handlers, reference counting, MRU replacement policy, and swap daemon logic, please refer to the included Lab Report.
