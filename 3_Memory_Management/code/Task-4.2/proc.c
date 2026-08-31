#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
/*---------- Changes made for Task-4.2 ----------*/
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "stat.h"
/*-----------------------------------------------*/
#include "proc.h"
#include "defs.h"

struct cpu cpus[NCPU];

struct proc proc[NPROC];

struct proc *initproc;

int nextpid = 1;
struct spinlock pid_lock;

extern void forkret(void);
static void freeproc(struct proc *p);

extern char trampoline[]; // trampoline.S

// helps ensure that wakeups of wait()ing
// parents are not lost. helps obey the
// memory model when using p->parent.
// must be acquired before any p->lock.
struct spinlock wait_lock;

/*---------- Changes made for Task-4.2 ----------*/
// ========== MRU DEMAND PAGING GLOBALS ==========

// Request queues for swap-out and swap-in
struct {
  struct proc *queue[NPROC];
  int s;  // start index
  int e;  // end index
  struct spinlock lock;
} swap_out_queue, swap_in_queue;

// ---- Swap file helpers (kernel-side, inode API) ----

// Forward declarations for helpers defined later in this file
void int_to_string(int num, char *str);
void str_concat(char *dest, const char *src);

// Build swap filename into out: "<pid>_<vpn>.swp"
static void
build_swap_filename(int pid, uint64 va_page, char out[32])
{
  char pid_str[16], vpn_str[16];
  out[0] = '\0';
  int_to_string(pid, pid_str);
  int_to_string((int)(va_page >> 12), vpn_str);
  str_concat(out, pid_str);
  str_concat(out, "_");
  str_concat(out, vpn_str);
  str_concat(out, ".swp");
}

// Create regular file if it doesn't exist, and return LOCKED inode.
// If it already exists, return it LOCKED.
static struct inode*
kcreate_regular(char *path)
{
  struct inode *ip, *dp;
  char name[DIRSIZ];

  if ((dp = nameiparent(path, name)) == 0)
    return 0;

  // Creating modifies the FS; wrap in a log transaction.
  begin_op();

  ilock(dp);

  if ((ip = dirlookup(dp, name, 0)) != 0) {
    // File exists. Return it locked.
    iunlockput(dp);
    ilock(ip);
    end_op();
    return ip;
  }

  if ((ip = ialloc(dp->dev, T_FILE)) == 0) {
    iunlockput(dp);
    end_op();
    return 0;
  }

  ilock(ip);
  ip->major = 0;
  ip->minor = 0;
  ip->nlink = 1;
  iupdate(ip);

  if (dirlink(dp, name, ip->inum) < 0) {
    // cleanup on failure
    ip->nlink = 0;
    iupdate(ip);
    iunlockput(ip);
    iunlockput(dp);
    end_op();
    return 0;
  }

  iunlockput(dp);
  end_op();
  return ip; // locked
}

// Write one page to swap file named by pid+va.
// Returns 0 on success, -1 on failure.
static int
swapfile_write_page(int pid, uint64 va, char *page_data)
{
  char path[32];
  build_swap_filename(pid, va, path);

  struct inode *ip = namei(path);
  if (ip) {
    ilock(ip);
  } else {
    // create returns locked inode
    ip = kcreate_regular(path);
  }
  if (ip == 0)
    return -1;

  // Truncate file to zero length before writing new contents.
  begin_op();
  itrunc(ip);
  iupdate(ip);
  end_op();

  // Write page in log-sized chunks (mirror filewrite behavior).
  int max = ((MAXOPBLOCKS - 1 - 1 - 2) / 2) * BSIZE;
  int written = 0;
  while (written < PGSIZE) {
    int n1 = PGSIZE - written;
    if (n1 > max)
      n1 = max;

    begin_op();
    // ip is locked; write within a transaction
    int r = writei(ip, 0, (uint64)page_data + written, written, n1);
    iupdate(ip);
    end_op();
    if (r != n1) {
      iunlockput(ip);
      return -1;
    }
    written += r;
  }

  iunlockput(ip);
  return 0;
}

// Read one page from swap file named by pid+va into page_data.
// Returns 0 on success, -1 on failure.
static int
swapfile_read_page(int pid, uint64 va, char *page_data)
{
  char path[32];
  build_swap_filename(pid, va, path);

  begin_op();
  struct inode *ip = namei(path);
  if (ip == 0) {
    end_op();
    return -1;
  }
  ilock(ip);

  int r = readi(ip, 0, (uint64)page_data, 0, PGSIZE);
  iunlockput(ip);
  end_op();

  if (r != PGSIZE)
    return -1;
  return 0;
}

// Remove swap file path; returns 0 on success else -1.
static int
kunlink(char *path)
{
  struct inode *dp, *ip;
  char name[DIRSIZ];
  uint off;

  begin_op();
  if((dp = nameiparent(path, name)) == 0){
    end_op();
    return -1;
  }

  ilock(dp);
  if((ip = dirlookup(dp, name, &off)) == 0){
    iunlockput(dp);
    end_op();
    return -1;
  }
  ilock(ip);
  if(ip->type == T_DIR){
    iunlockput(ip);
    iunlockput(dp);
    end_op();
    return -1;
  }

  struct dirent de;
  memset(&de, 0, sizeof(de));
  if(writei(dp, 0, (uint64)&de, off, sizeof(de)) != sizeof(de)){
    iunlockput(ip);
    iunlockput(dp);
    end_op();
    return -1;
  }
  iupdate(dp);
  iunlockput(dp);

  ip->nlink--;
  iupdate(ip);
  iunlockput(ip);
  end_op();
  return 0;
}

// Clean up all per-page swap files for a given pid in the root directory.
static void
cleanup_swap_files_for_pid(int pid)
{
  struct inode *root = namei("/");
  if(root == 0)
    return;

  char pid_prefix[16];
  int_to_string(pid, pid_prefix);
  int pid_prefix_len = strlen(pid_prefix);

  // Iterate directory entries; unlock between reads and unlinks to avoid deadlocks.
  uint off = 0;
  for(;;){
    struct dirent de;
    ilock(root);
    int r = readi(root, 0, (uint64)&de, off, sizeof(de));
    iunlock(root);
    if(r != sizeof(de))
      break;
    off += sizeof(de);
    if(de.inum == 0)
      continue;

    // de.name is not null-terminated; copy and terminate
    char name[DIRSIZ+1];
    int nlen = 0;
    while(nlen < DIRSIZ && de.name[nlen]) nlen++;
    memmove(name, de.name, nlen);
    name[nlen] = '\0';

    // Match pattern: "<pid>_... .swp"
    if(strncmp(name, pid_prefix, pid_prefix_len) != 0)
      continue;
    if(name[pid_prefix_len] != '_')
      continue;
    int namelen = strlen(name);
    if(namelen < 4)
      continue;
    if(!(name[namelen-4]=='.' && name[namelen-3]=='s' && name[namelen-2]=='w' && name[namelen-1]=='p'))
      continue;

    // Unlink this entry from root: build "/<name>"
    char fullpath[DIRSIZ + 2];
    fullpath[0] = '/';
    safestrcpy(fullpath+1, name, DIRSIZ+1);
    kunlink(fullpath);
  }

  iput(root);
}

// Flags to track if kernel processes exist
int swap_out_process_exists = 0;
int swap_in_process_exists = 0;

// Sleeping channel and lock for processes waiting for memory
void *memory_wait_chan = 0;
struct spinlock memory_sleep_lock;

/*-----------------------------------------------*/

// Allocate a page for each process's kernel stack.
// Map it high in memory, followed by an invalid
// guard page.
void
proc_mapstacks(pagetable_t kpgtbl)
{
  struct proc *p;
  
  for(p = proc; p < &proc[NPROC]; p++) {
    char *pa = kalloc();
    if(pa == 0)
      panic("kalloc");
    uint64 va = KSTACK((int) (p - proc));
    kvmmap(kpgtbl, va, (uint64)pa, PGSIZE, PTE_R | PTE_W);
  }
}

// initialize the proc table.
void
procinit(void)
{
  struct proc *p;
  
  initlock(&pid_lock, "nextpid");
  initlock(&wait_lock, "wait_lock");
/*---------- Changes made for Task-4.2 ----------*/
  // Initialize swap queues
  initlock(&swap_out_queue.lock, "swap_out");
  initlock(&swap_in_queue.lock, "swap_in");
  initlock(&memory_sleep_lock, "memsleep");
  swap_out_queue.s = 0;
  swap_out_queue.e = 0;
  swap_in_queue.s = 0;
  swap_in_queue.e = 0;
/*-----------------------------------------------*/
  
  for(p = proc; p < &proc[NPROC]; p++) {
      initlock(&p->lock, "proc");
      p->state = UNUSED;
      p->kstack = KSTACK((int) (p - proc));
  }
}

// Must be called with interrupts disabled,
// to prevent race with process being moved
// to a different CPU.
int
cpuid()
{
  int id = r_tp();
  return id;
}

// Return this CPU's cpu struct.
// Interrupts must be disabled.
struct cpu*
mycpu(void)
{
  int id = cpuid();
  struct cpu *c = &cpus[id];
  return c;
}

// Return the current struct proc *, or zero if none.
struct proc*
myproc(void)
{
  push_off();
  struct cpu *c = mycpu();
  struct proc *p = c->proc;
  pop_off();
  return p;
}

int
allocpid()
{
  int pid;
  
  acquire(&pid_lock);
  pid = nextpid;
  nextpid = nextpid + 1;
  release(&pid_lock);

  return pid;
}

// Look in the process table for an UNUSED proc.
// If found, initialize state required to run in the kernel,
// and return with p->lock held.
// If there are no free procs, or a memory allocation fails, return 0.
static struct proc*
allocproc(void)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if(p->state == UNUSED) {
      goto found;
    } else {
      release(&p->lock);
    }
  }
  return 0;

found:
  p->pid = allocpid();
  p->state = USED;

  // Allocate a trapframe page.
  if((p->trapframe = (struct trapframe *)kalloc()) == 0){
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // An empty user page table.
  p->pagetable = proc_pagetable(p);
  if(p->pagetable == 0){
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // Set up new context to start executing at forkret,
  // which returns to user space.
  memset(&p->context, 0, sizeof(p->context));
  p->context.ra = (uint64)forkret;
  p->context.sp = p->kstack + PGSIZE;

/*---------- Changes made for Task-4.2 ----------*/
  // Initialize MRU paging statistics
  p->page_faults = 0;
  p->swap_ins = 0;
  p->swap_outs = 0;
  p->fault_addr = 0;
/*-----------------------------------------------*/

  return p;
}

// free a proc structure and the data hanging from it,
// including user pages.
// p->lock must be held.
static void
freeproc(struct proc *p)
{
  if(p->trapframe)
    kfree((void*)p->trapframe);
  p->trapframe = 0;
  if(p->pagetable)
    proc_freepagetable(p->pagetable, p->sz);
  p->pagetable = 0;
  p->sz = 0;
  p->pid = 0;
  p->parent = 0;
  p->name[0] = 0;
  p->chan = 0;
  p->killed = 0;
  p->xstate = 0;
  p->state = UNUSED;
}

// Create a user page table for a given process, with no user memory,
// but with trampoline and trapframe pages.
pagetable_t
proc_pagetable(struct proc *p)
{
  pagetable_t pagetable;

  // An empty page table.
  pagetable = uvmcreate();
  if(pagetable == 0)
    return 0;

  // map the trampoline code (for system call return)
  // at the highest user virtual address.
  // only the supervisor uses it, on the way
  // to/from user space, so not PTE_U.
  if(mappages(pagetable, TRAMPOLINE, PGSIZE,
              (uint64)trampoline, PTE_R | PTE_X) < 0){
    uvmfree(pagetable, 0);
    return 0;
  }

  // map the trapframe page just below the trampoline page, for
  // trampoline.S.
  if(mappages(pagetable, TRAPFRAME, PGSIZE,
              (uint64)(p->trapframe), PTE_R | PTE_W) < 0){
    uvmunmap(pagetable, TRAMPOLINE, 1, 0);
    uvmfree(pagetable, 0);
    return 0;
  }

  return pagetable;
}

// Free a process's page table, and free the
// physical memory it refers to.
void
proc_freepagetable(pagetable_t pagetable, uint64 sz)
{
  uvmunmap(pagetable, TRAMPOLINE, 1, 0);
  uvmunmap(pagetable, TRAPFRAME, 1, 0);
  uvmfree(pagetable, sz);
}

// Set up first user process.
void
userinit(void)
{
  struct proc *p;

  p = allocproc();
  initproc = p;
  
  p->cwd = namei("/");

  p->state = RUNNABLE;

  release(&p->lock);
/*---------- Changes made for Task-4.2 ----------*/
  // Create swap processes after first process is initialized
  printf("Creating swap-out process...\n");
  create_kernel_process("swap_out", swap_out_process_function);
  swap_out_process_exists = 1;
  
  printf("Creating swap-in process...\n");
  create_kernel_process("swap_in", swap_in_process_function);
  swap_in_process_exists = 1;
}
/*-----------------------------------------------*/

// Grow or shrink user memory by n bytes.
// Return 0 on success, -1 on failure.
int
growproc(int n)
{
  uint64 sz;
  struct proc *p = myproc();

  sz = p->sz;
  if(n > 0){
    if(sz + n > TRAPFRAME) {
      return -1;
    }
    if((sz = uvmalloc(p->pagetable, sz, sz + n, PTE_W)) == 0) {
      return -1;
    }
  } else if(n < 0){
    sz = uvmdealloc(p->pagetable, sz, sz + n);
  }
  p->sz = sz;
  return 0;
}

// Create a new process, copying the parent.
// Sets up child kernel stack to return as if from fork() system call.
int
kfork(void)
{
  int i, pid;
  struct proc *np;
  struct proc *p = myproc();

  // Allocate process.
  if((np = allocproc()) == 0){
    return -1;
  }

  // Copy user memory from parent to child.
  if(uvmcopy(p->pagetable, np->pagetable, p->sz) < 0){
    freeproc(np);
    release(&np->lock);
    return -1;
  }
  np->sz = p->sz;

  // copy saved user registers.
  *(np->trapframe) = *(p->trapframe);

  // Cause fork to return 0 in the child.
  np->trapframe->a0 = 0;

  // increment reference counts on open file descriptors.
  for(i = 0; i < NOFILE; i++)
    if(p->ofile[i])
      np->ofile[i] = filedup(p->ofile[i]);
  np->cwd = idup(p->cwd);

  safestrcpy(np->name, p->name, sizeof(p->name));

  pid = np->pid;

  release(&np->lock);

  acquire(&wait_lock);
  np->parent = p;
  release(&wait_lock);

  acquire(&np->lock);
  np->state = RUNNABLE;
  release(&np->lock);

  return pid;
}

// Pass p's abandoned children to init.
// Caller must hold wait_lock.
void
reparent(struct proc *p)
{
  struct proc *pp;

  for(pp = proc; pp < &proc[NPROC]; pp++){
    if(pp->parent == p){
      pp->parent = initproc;
      wakeup(initproc);
    }
  }
}

// Exit the current process.  Does not return.
// An exited process remains in the zombie state
// until its parent calls wait().
void
kexit(int status)
{
  struct proc *p = myproc();

  if(p == initproc)
    panic("init exiting");

  // Close all open files.
  for(int fd = 0; fd < NOFILE; fd++){
    if(p->ofile[fd]){
      struct file *f = p->ofile[fd];
      fileclose(f);
      p->ofile[fd] = 0;
    }
  }
/*---------- Changes made for Task-4.2 ----------*/
  cleanup_swap_files_for_pid(p->pid);
/*-----------------------------------------------*/

  begin_op();
  iput(p->cwd);
  end_op();
  p->cwd = 0;

  acquire(&wait_lock);

  // Give any children to init.
  reparent(p);

  // Parent might be sleeping in wait().
  wakeup(p->parent);
  
  acquire(&p->lock);

  p->xstate = status;
  p->state = ZOMBIE;

  release(&wait_lock);

  // Jump into the scheduler, never to return.
  sched();
  panic("zombie exit");
}

// Wait for a child process to exit and return its pid.
// Return -1 if this process has no children.
int
kwait(uint64 addr)
{
  struct proc *pp;
  int havekids, pid;
  struct proc *p = myproc();

  acquire(&wait_lock);

  for(;;){
    // Scan through table looking for exited children.
    havekids = 0;
    for(pp = proc; pp < &proc[NPROC]; pp++){
      if(pp->parent == p){
        // make sure the child isn't still in exit() or swtch().
        acquire(&pp->lock);

        havekids = 1;
        if(pp->state == ZOMBIE){
          // Found one.
          pid = pp->pid;
          if(addr != 0 && copyout(p->pagetable, addr, (char *)&pp->xstate,
                                  sizeof(pp->xstate)) < 0) {
            release(&pp->lock);
            release(&wait_lock);
            return -1;
          }
          freeproc(pp);
          release(&pp->lock);
          release(&wait_lock);
          return pid;
        }
        release(&pp->lock);
      }
    }

    // No point waiting if we don't have any children.
    if(!havekids || killed(p)){
      release(&wait_lock);
      return -1;
    }
    
    // Wait for a child to exit.
    sleep(p, &wait_lock);  //DOC: wait-sleep
  }
}

// Per-CPU process scheduler.
// Each CPU calls scheduler() after setting itself up.
// Scheduler never returns.  It loops, doing:
//  - choose a process to run.
//  - swtch to start running that process.
//  - eventually that process transfers control
//    via swtch back to the scheduler.
void
scheduler(void)
{
  struct proc *p;
  struct cpu *c = mycpu();

  c->proc = 0;
  for(;;){
    // The most recent process to run may have had interrupts
    // turned off; enable them to avoid a deadlock if all
    // processes are waiting. Then turn them back off
    // to avoid a possible race between an interrupt
    // and wfi.
    intr_on();
    intr_off();

    int found = 0;
    for(p = proc; p < &proc[NPROC]; p++) {
      acquire(&p->lock);
      if(p->state == RUNNABLE) {
        // Switch to chosen process.  It is the process's job
        // to release its lock and then reacquire it
        // before jumping back to us.
        p->state = RUNNING;
        c->proc = p;
        swtch(&c->context, &p->context);

        // Process is done running for now.
        // It should have changed its p->state before coming back.
        c->proc = 0;
        found = 1;
      }
      release(&p->lock);
    }
    if(found == 0) {
      // nothing to run; stop running on this core until an interrupt.
      asm volatile("wfi");
    }
  }
}

// Switch to scheduler.  Must hold only p->lock
// and have changed proc->state. Saves and restores
// intena because intena is a property of this
// kernel thread, not this CPU. It should
// be proc->intena and proc->noff, but that would
// break in the few places where a lock is held but
// there's no process.
void
sched(void)
{
  int intena;
  struct proc *p = myproc();

  if(!holding(&p->lock))
    panic("sched p->lock");
  if(mycpu()->noff != 1)
    panic("sched locks");
  if(p->state == RUNNING)
    panic("sched RUNNING");
  if(intr_get())
    panic("sched interruptible");

  intena = mycpu()->intena;
  swtch(&p->context, &mycpu()->context);
  mycpu()->intena = intena;
}

// Give up the CPU for one scheduling round.
void
yield(void)
{
  struct proc *p = myproc();
  acquire(&p->lock);
  p->state = RUNNABLE;
  sched();
  release(&p->lock);
}

// A fork child's very first scheduling by scheduler()
// will swtch to forkret.
void
forkret(void)
{
  extern char userret[];
  static int first = 1;
  struct proc *p = myproc();

  // Still holding p->lock from scheduler.
  release(&p->lock);

  if (first) {
    // File system initialization must be run in the context of a
    // regular process (e.g., because it calls sleep), and thus cannot
    // be run from main().
    fsinit(ROOTDEV);

    first = 0;
    // ensure other cores see first=0.
    __sync_synchronize();

    // We can invoke kexec() now that file system is initialized.
    // Put the return value (argc) of kexec into a0.
    p->trapframe->a0 = kexec("/init", (char *[]){ "/init", 0 });
    if (p->trapframe->a0 == -1) {
      panic("exec");
    }
  }

  // return to user space, mimicing usertrap()'s return.
  prepare_return();
  uint64 satp = MAKE_SATP(p->pagetable);
  uint64 trampoline_userret = TRAMPOLINE + (userret - trampoline);
  ((void (*)(uint64))trampoline_userret)(satp);
}

// Sleep on channel chan, releasing condition lock lk.
// Re-acquires lk when awakened.
void
sleep(void *chan, struct spinlock *lk)
{
  struct proc *p = myproc();
  
  // Must acquire p->lock in order to
  // change p->state and then call sched.
  // Once we hold p->lock, we can be
  // guaranteed that we won't miss any wakeup
  // (wakeup locks p->lock),
  // so it's okay to release lk.

  acquire(&p->lock);  //DOC: sleeplock1
  release(lk);

  // Go to sleep.
  p->chan = chan;
  p->state = SLEEPING;

  sched();

  // Tidy up.
  p->chan = 0;

  // Reacquire original lock.
  release(&p->lock);
  acquire(lk);
}

// Wake up all processes sleeping on channel chan.
// Caller should hold the condition lock.
void
wakeup(void *chan)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++) {
    if(p != myproc()){
      acquire(&p->lock);
      if(p->state == SLEEPING && p->chan == chan) {
        p->state = RUNNABLE;
      }
      release(&p->lock);
    }
  }
}

// Kill the process with the given pid.
// The victim won't exit until it tries to return
// to user space (see usertrap() in trap.c).
int
kkill(int pid)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++){
    acquire(&p->lock);
    if(p->pid == pid){
      p->killed = 1;
      if(p->state == SLEEPING){
        // Wake process from sleep().
        p->state = RUNNABLE;
      }
      release(&p->lock);
      return 0;
    }
    release(&p->lock);
  }
  return -1;
}

void
setkilled(struct proc *p)
{
  acquire(&p->lock);
  p->killed = 1;
  release(&p->lock);
}

int
killed(struct proc *p)
{
  int k;
  
  acquire(&p->lock);
  k = p->killed;
  release(&p->lock);
  return k;
}

// Copy to either a user address, or kernel address,
// depending on usr_dst.
// Returns 0 on success, -1 on error.
int
either_copyout(int user_dst, uint64 dst, void *src, uint64 len)
{
  struct proc *p = myproc();
  if(user_dst){
    return copyout(p->pagetable, dst, src, len);
  } else {
    memmove((char *)dst, src, len);
    return 0;
  }
}

// Copy from either a user address, or kernel address,
// depending on usr_src.
// Returns 0 on success, -1 on error.
int
either_copyin(void *dst, int user_src, uint64 src, uint64 len)
{
  struct proc *p = myproc();
  if(user_src){
    return copyin(p->pagetable, dst, src, len);
  } else {
    memmove(dst, (char*)src, len);
    return 0;
  }
}

// Print a process listing to console.  For debugging.
// Runs when user types ^P on console.
// No lock to avoid wedging a stuck machine further.
void
procdump(void)
{
  static char *states[] = {
  [UNUSED]    "unused",
  [USED]      "used",
  [SLEEPING]  "sleep ",
  [RUNNABLE]  "runble",
  [RUNNING]   "run   ",
  [ZOMBIE]    "zombie"
  };
  struct proc *p;
  char *state;

  printf("\n");
  for(p = proc; p < &proc[NPROC]; p++){
    if(p->state == UNUSED)
      continue;
    if(p->state >= 0 && p->state < NELEM(states) && states[p->state])
      state = states[p->state];
    else
      state = "???";
    printf("%d %s %s", p->pid, state, p->name);
    printf("\n");
  }
}

/*---------- Changes made for Task-4.2 ----------*/
// ========== MRU DEMAND PAGING HELPER FUNCTIONS ==========

// Queue management for swap-out
void
swap_out_queue_push(struct proc *p)
{
  swap_out_queue.queue[swap_out_queue.e] = p;
  swap_out_queue.e = (swap_out_queue.e + 1) % NPROC;
}

struct proc*
swap_out_queue_pop(void)
{
  if(swap_out_queue.s == swap_out_queue.e)
    return 0;
  struct proc *p = swap_out_queue.queue[swap_out_queue.s];
  swap_out_queue.s = (swap_out_queue.s + 1) % NPROC;
  return p;
}

int
swap_out_queue_empty(void)
{
  return swap_out_queue.s == swap_out_queue.e;
}

// Request swap-out (called from vm.c when out of memory)
void
request_swap_out(struct proc *p)
{
  acquire(&swap_out_queue.lock);
  swap_out_queue_push(p);
  release(&swap_out_queue.lock);
}

// Queue management for swap-in
void
swap_in_queue_push(struct proc *p)
{
  swap_in_queue.queue[swap_in_queue.e] = p;
  swap_in_queue.e = (swap_in_queue.e + 1) % NPROC;
}

struct proc*
swap_in_queue_pop(void)
{
  if(swap_in_queue.s == swap_in_queue.e)
    return 0;
  struct proc *p = swap_in_queue.queue[swap_in_queue.s];
  swap_in_queue.s = (swap_in_queue.s + 1) % NPROC;
  return p;
}

int
swap_in_queue_empty(void)
{
  return swap_in_queue.s == swap_in_queue.e;
}

// Request swap-in (called from vm.c when page is swapped out)
void
request_swap_in(struct proc *p)
{
  acquire(&swap_in_queue.lock);
  swap_in_queue_push(p);
  release(&swap_in_queue.lock);
}

// Convert integer to string (helper for filename generation)
void
int_to_string(int num, char *str)
{
  int i = 0;
  int temp = num;
  int digits = 0;
  
  if(num == 0) {
    str[0] = '0';
    str[1] = '\0';
    return;
  }
  
  // Count digits
  while(temp > 0) {
    digits++;
    temp /= 10;
  }
  
  str[digits] = '\0';
  
  // Convert to string (reverse order)
  for(i = digits - 1; i >= 0; i--) {
    str[i] = '0' + (num % 10);
    num /= 10;
  }
}

// Simple string concatenation
void
str_concat(char *dest, const char *src)
{
  while(*dest) dest++;
  while(*src) {
    *dest++ = *src++;
  }
  *dest = '\0';
}

// Create kernel process (simplified version)
// This function creates a kernel-only process
struct proc*
create_kernel_process(const char *name, void (*entry_point)(void))
{
  struct proc *p;
  
  // Find an unused proc
  for(p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if(p->state == UNUSED) {
      goto found;
    }
    release(&p->lock);
  }
  return 0;

found:
  p->pid = allocpid();
  p->state = USED;
  
  // Copy name
  safestrcpy(p->name, name, sizeof(p->name));
  
  // Allocate trapframe (even though kernel process)
  if((p->trapframe = (struct trapframe *)kalloc()) == 0){
    freeproc(p);
    release(&p->lock);
    return 0;
  }
  
  // Set up minimal page table (just kernel mappings)
  p->pagetable = proc_pagetable(p);
  if(p->pagetable == 0){
    freeproc(p);
    release(&p->lock);
    return 0;
  }
  
  // Initialize statistics
  p->page_faults = 0;
  p->swap_ins = 0;
  p->swap_outs = 0;
  p->fault_addr = 0;
  
  // Set current working directory (kernel processes use root)
  p->cwd = namei("/");
  
  // Set up context to start at entry_point
  memset(&p->context, 0, sizeof(p->context));
  p->context.ra = (uint64)entry_point;
  p->context.sp = p->kstack + PGSIZE;
  
  p->state = RUNNABLE;
  
  release(&p->lock);
  
  return p;
}

// Swap-out kernel process function
// This process evicts MRU pages when memory is full
void
swap_out_process_function(void)
{
  struct proc *p = myproc();
  
  // Release p->lock that was held by scheduler
  release(&p->lock);
  
  printf("Swap-out kernel process started\n");
  
  while(1) {
    // Check if there's work to do
    acquire(&swap_out_queue.lock);
    if(swap_out_queue_empty()) {
      release(&swap_out_queue.lock);
      yield();  // Give up CPU and try again later
      continue;
    }
    
    // Get waiting process
    struct proc *waiting_proc = swap_out_queue_pop();
    release(&swap_out_queue.lock);
    
    if(!waiting_proc)
      continue;
      
    // Get MRU victim (most recently used page)
    struct mru_node *victim = mru_get_victim();
    
    if(!victim) {
      // No victim found - wake all waiting processes anyway
      wakeup(&memory_wait_chan);
      continue;
    }
    
    printf("Evicting MRU page: PID=%d, VA=0x%lx\n", victim->pid, victim->va);
    
    // Find victim process
    struct proc *victim_proc = 0;
    for(struct proc *vp = proc; vp < &proc[NPROC]; vp++) {
      acquire(&vp->lock);
      if(vp->state != UNUSED && vp->pid == victim->pid) {
        victim_proc = vp;
        release(&vp->lock);
        break;
      }
      release(&vp->lock);
    }
    
    if(!victim_proc) {
      wakeup(&memory_wait_chan);
      continue;
    }
    
    // Get PTE for victim page
    pte_t *pte = walk(victim_proc->pagetable, victim->va, 0);
    if(!pte || !(*pte & PTE_V)) {
      wakeup(&memory_wait_chan);
      continue;
    }
    
    // Get physical address
    uint64 pa = PTE2PA(*pte);
    char *mem = (char*)pa;
    
    // Create swap filename: <pid>_<va>.swp
    char filename[32];
    filename[0] = '\0';
    char pid_str[16], va_str[16];
    int_to_string(victim->pid, pid_str);
    int_to_string((int)(victim->va >> 12), va_str);  // Page number
    str_concat(filename, pid_str);
    str_concat(filename, "_");
    str_concat(filename, va_str);
    str_concat(filename, ".swp");
    
    // Write page to swap file using kernel FS APIs
    if (swapfile_write_page(victim->pid, victim->va, mem) < 0) {
      printf("ERROR: swapfile write failed: %s\n", filename);
      // On failure, do not free the page; allow retry later
      // Wake waiters so the system can progress
      wakeup(&memory_wait_chan);
      continue;
    }
    
    // Free the physical page
    kfree(mem);
    
    // Mark page as swapped out (clear valid bit, set bit 7)
    *pte = (*pte & ~PTE_V) | 0x80;
    
    // Update statistics
    acquire(&victim_proc->lock);
    victim_proc->swap_outs++;
    release(&victim_proc->lock);
    
    // Wake up all waiting processes
    wakeup(&memory_wait_chan);
  }
}

// Swap-in kernel process function
// This process loads pages from disk when needed
void
swap_in_process_function(void)
{
  struct proc *p = myproc();
  
  // Release p->lock that was held by scheduler
  release(&p->lock);
  
  printf("Swap-in kernel process started\n");
  
  while(1) {
    // Check if there's work to do
    acquire(&swap_in_queue.lock);
    if(swap_in_queue_empty()) {
      release(&swap_in_queue.lock);
      yield();  // Give up CPU and try again later
      continue;
    }
    
    // Get waiting process
    struct proc *p = swap_in_queue_pop();
    release(&swap_in_queue.lock);
    
    if(!p)
      continue;
    
    uint64 va = p->fault_addr;
    printf("Swapping in page: PID=%d, VA=0x%lx\n", p->pid, va);
    
    // Create swap filename
    char filename[32];
    filename[0] = '\0';
    char pid_str[16], va_str[16];
    int_to_string(p->pid, pid_str);
    int_to_string((int)(va >> 12), va_str);
    str_concat(filename, pid_str);
    str_concat(filename, "_");
    str_concat(filename, va_str);
    str_concat(filename, ".swp");
    
    // Allocate new page
    char *mem = kalloc();
    if(!mem) {
      // Out of memory while swapping in: trigger a swap-out and retry later
      request_swap_out(p);
      yield();
      continue;
    }
    
    // Read page contents from swap file
    if (swapfile_read_page(p->pid, va, mem) < 0) {
      printf("ERROR: swapfile read failed: %s\n", filename);
      // Fallback: zero-fill to avoid using garbage, then proceed
      memset(mem, 0, PGSIZE);
    }
    
    // Get the PTE for this virtual address
    pte_t *pte = walk(p->pagetable, va, 0);
    if(!pte) {
      printf("ERROR: Could not walk to PTE for VA=0x%lx\n", va);
      kfree(mem);
      wakeup(&memory_wait_chan);
      continue;
    }
    
    // Update the PTE to point to the new physical page and mark valid
    // Also clear the software swap bit (0x80) if present
    *pte = PA2PTE((uint64)mem) | PTE_W | PTE_U | PTE_R | PTE_V;
    *pte &= ~0x80;
    
    // Ensure hardware sees the updated PTE before the process resumes
    sfence_vma();
    
    // Optionally remove the swap file now that it is resident again
    // Ignore unlink errors; file may be reused/overwritten later.
    kunlink(filename);

    // Update MRU list (page just accessed!)
    mru_update(p->pid, va);
    
    // Update statistics
    acquire(&p->lock);
    p->swap_ins++;
    release(&p->lock);
    
    // Wake up all waiting processes
    wakeup(&memory_wait_chan);
  }
}

/*-----------------------------------------------*/