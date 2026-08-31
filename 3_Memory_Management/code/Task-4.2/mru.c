// MRU (Most Recently Used) list management for demand paging
// The MRU list tracks all resident user pages across all processes
// Head of list = Most Recently Used (first to be evicted in MRU policy!)
// Tail of list = Least Recently Used

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"

// Global MRU list
struct {
  struct spinlock lock;
  struct mru_node *head;  // Most recently used (MRU - evict this!)
  struct mru_node *tail;  // Least recently used
} mru_list;

// Pre-allocated pool of MRU nodes
#define MRU_POOL_SIZE 1000
struct mru_node mru_pool[MRU_POOL_SIZE];
int mru_pool_index = 0;

// Initialize MRU list
void
mru_init(void)
{
  initlock(&mru_list.lock, "mru");
  mru_list.head = 0;
  mru_list.tail = 0;
  mru_pool_index = 0;
  printf("MRU list initialized\n");
}

// Add or update page to HEAD (most recent)
// This is called whenever a page is accessed
void
mru_update(int pid, uint64 va)
{
  acquire(&mru_list.lock);
  
  // Round to page boundary
  va = PGROUNDDOWN(va);
  
  // Check if already in list
  struct mru_node *n;
  for(n = mru_list.head; n != 0; n = n->next) {
    if(n->pid == pid && n->va == va) {
      // Already in list - move to head
      if(n == mru_list.head) {
        // Already at head, nothing to do
        release(&mru_list.lock);
        return;
      }
      
      // Remove from current position
      if(n->prev)
        n->prev->next = n->next;
      if(n->next)
        n->next->prev = n->prev;
      if(n == mru_list.tail)
        mru_list.tail = n->prev;
      
      // Insert at head
      n->next = mru_list.head;
      n->prev = 0;
      if(mru_list.head)
        mru_list.head->prev = n;
      mru_list.head = n;
      if(!mru_list.tail)
        mru_list.tail = n;
      
      release(&mru_list.lock);
      return;
    }
  }
  
  // Not in list - add new node at head
  if(mru_pool_index >= MRU_POOL_SIZE) {
    printf("MRU pool exhausted!\n");
    release(&mru_list.lock);
    return;
  }
  
  n = &mru_pool[mru_pool_index++];
  n->pid = pid;
  n->va = va;
  n->next = mru_list.head;
  n->prev = 0;
  
  if(mru_list.head)
    mru_list.head->prev = n;
  mru_list.head = n;
  if(!mru_list.tail)
    mru_list.tail = n;
  
  release(&mru_list.lock);
}

// Remove page from MRU list (called when page is swapped out or freed)
void
mru_remove(int pid, uint64 va)
{
  acquire(&mru_list.lock);
  va = PGROUNDDOWN(va);
  
  struct mru_node *n;
  for(n = mru_list.head; n != 0; n = n->next) {
    if(n->pid == pid && n->va == va) {
      if(n->prev)
        n->prev->next = n->next;
      if(n->next)
        n->next->prev = n->prev;
      if(n == mru_list.head)
        mru_list.head = n->next;
      if(n == mru_list.tail)
        mru_list.tail = n->prev;
      break;
    }
  }
  
  release(&mru_list.lock);
}

// Get MRU victim (HEAD of list - most recently used!)
// This implements the MRU page replacement policy
struct mru_node*
mru_get_victim(void)
{
  struct mru_node *victim = 0;
  
  acquire(&mru_list.lock);
  
  if(mru_list.head) {
    victim = mru_list.head;
    
    // Remove from list
    mru_list.head = victim->next;
    if(mru_list.head)
      mru_list.head->prev = 0;
    else
      mru_list.tail = 0;
  }
  
  release(&mru_list.lock);
  return victim;
}

// Print MRU list (for dumpmru syscall)
// Shows pages from most recent to least recent
void
mru_print(void)
{
  acquire(&mru_list.lock);
  
  printf("=== MRU List (Most Recent -> Least Recent) ===\n");
  
  struct mru_node *n;
  int count = 0;
  for(n = mru_list.head; n != 0; n = n->next) {
    printf("  [%d] PID=%d, VA=0x%lx\n", count++, n->pid, n->va);
  }
  
  if(count == 0)
    printf("  (empty)\n");
  
  printf("Total pages in MRU list: %d\n", count);
  
  release(&mru_list.lock);
}
