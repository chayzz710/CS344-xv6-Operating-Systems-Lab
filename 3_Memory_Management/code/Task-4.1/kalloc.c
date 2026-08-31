// Physical memory allocator, for user processes,
// kernel stacks, page-table pages,
// and pipe buffers. Allocates whole 4096-byte pages.

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"

/*---------- Changes made for Task-4.1 ----------*/
// Reference counts for each physical page.
uint ref_counts[(PHYSTOP - KERNBASE) / PGSIZE];
/*-----------------------------------------------*/

void freerange(void *pa_start, void *pa_end);

extern char end[]; // first address after kernel.
                   // defined by kernel.ld.

struct run {
  struct run *next;
};

struct {
  struct spinlock lock;
  struct run *freelist;
} kmem;

void
kinit()
{
  /*---------- Changes made for Task-4.1 ----------*/
  // Initialize all reference counts to 0.
  memset(ref_counts, 0, sizeof(ref_counts));
  /*-----------------------------------------------*/

  initlock(&kmem.lock, "kmem");
  freerange(end, (void*)PHYSTOP);
}

/*---------- Changes made for Task-4.1 ----------*/
// Helper function to get the reference count for a physical page.
uint
get_ref(uint64 pa)
{
  return ref_counts[(pa - KERNBASE) / PGSIZE];
}

// Helper function to increment the reference count for a physical page.
void
inc_ref(uint64 pa)
{
  acquire(&kmem.lock);
  ref_counts[(pa - KERNBASE) / PGSIZE]++;
  release(&kmem.lock);
}

// Helper function to decrement the reference count for a physical page.
void
dec_ref(uint64 pa)
{
  acquire(&kmem.lock);
  ref_counts[(pa - KERNBASE) / PGSIZE]--;
  release(&kmem.lock);
}
/*-----------------------------------------------*/

void
freerange(void *pa_start, void *pa_end)
{
  char *p;
  p = (char*)PGROUNDUP((uint64)pa_start);
  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE)
    kfree(p);
}

// Free the page of physical memory pointed at by pa,
// which normally should have been returned by a
// call to kalloc().  (The exception is when
// initializing the allocator; see kinit above.)
void
kfree(void *pa)
{
  struct run *r;

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");

  
/*---------- Changes made for Task-4.1 ----------*/
  // Decrement reference count
  acquire(&kmem.lock);
  if(ref_counts[((uint64)pa - KERNBASE) / PGSIZE] > 1) {
    ref_counts[((uint64)pa - KERNBASE) / PGSIZE]--;
    release(&kmem.lock);
    return;
  }

  ref_counts[((uint64)pa - KERNBASE) / PGSIZE] = 0;
  release(&kmem.lock);
/*-----------------------------------------------*/

  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);

  r = (struct run*)pa;

  acquire(&kmem.lock);
  r->next = kmem.freelist;
  kmem.freelist = r;
  release(&kmem.lock);
}

// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void *
kalloc(void)
{
  struct run *r;

  acquire(&kmem.lock);
  r = kmem.freelist;
  if(r){
    kmem.freelist = r->next;    
    /*---------- Changes made for Task-4.1 ----------*/
    // Initialize reference count to 1 on allocation.
    ref_counts[((uint64)r - KERNBASE) / PGSIZE] = 1;
    /*-----------------------------------------------*/
  }
  release(&kmem.lock);

  if(r)
    memset((char*)r, 5, PGSIZE); // fill with junk
  return (void*)r;
}
