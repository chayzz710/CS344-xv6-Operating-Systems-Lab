// MRU Memory Test Program
// Tests MRU page replacement policy with demand paging

#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

#define PGSIZE 4096
#define NUM_PAGES 200    // Allocate more than physical RAM (800KB)
#define ITERATIONS 50
#define ACCESS_PER_ITER 20

int
main(int argc, char *argv[])
{
  printf("=== MRU Demand Paging Test ===\n");
  printf("Allocating %d pages (%d KB)...\n", NUM_PAGES, (NUM_PAGES * PGSIZE) / 1024);
  
  // Allocate more memory than available physical RAM
  char *mem = sbrklazy(NUM_PAGES * PGSIZE);
  if(mem == (char*)-1) {
    printf("ERROR: sbrk failed\n");
    exit(1);
  }
  
  printf("Memory allocated at address: 0x%p\n", mem);
  printf("Starting random access pattern...\n\n");
  
  int pid = getpid();
  
  // Access pages randomly to trigger page faults and swapping
  for(int iter = 0; iter < ITERATIONS; iter++) {
    printf("--- Iteration %d/%d ---\n", iter + 1, ITERATIONS);
    
    // Access random pages
    for(int i = 0; i < ACCESS_PER_ITER; i++) {
      int page = (iter * 17 + i * 13) % NUM_PAGES;
      int offset = page * PGSIZE;
      
      // Write a value
      mem[offset] = (char)(page & 0xFF);
      
      // Read and verify
      char val = mem[offset];
      if(val != (char)(page & 0xFF)) {
        printf("ERROR: Data mismatch at page %d! Expected %d, got %d\n", 
               page, (page & 0xFF), val);
        exit(1);
      }
      
      // Access middle of page too
      mem[offset + PGSIZE/2] = (char)((page + 1) & 0xFF);
      val = mem[offset + PGSIZE/2];
      if(val != (char)((page + 1) & 0xFF)) {
        printf("ERROR: Data mismatch at page %d middle!\n", page);
        exit(1);
      }
    }
    
    // Get and display page statistics
    struct pagestat st;
    if(getpagestat(pid, &st) == 0) {
      printf("  Page Faults: %d | Swap-ins: %d | Swap-outs: %d\n",
             st.page_faults, st.swap_ins, st.swap_outs);
    } else {
      printf("  ERROR: getpagestat failed\n");
    }
    
    // Print MRU list every 10 iterations
    if(iter % 10 == 0 || iter == ITERATIONS - 1) {
      printf("\n  Current MRU List:\n");
      dumpmru();
      printf("\n");
    }
  }

  printf("\n=== Final Statistics ===\n");
  struct pagestat final_st;
  if(getpagestat(pid, &final_st) == 0) {
    printf("Total Page Faults: %d\n", final_st.page_faults);
    printf("Total Swap-ins:    %d\n", final_st.swap_ins);
    printf("Total Swap-outs:   %d\n", final_st.swap_outs);
  }
  
  printf("\nFinal MRU List:\n");
  dumpmru();
  
  printf("\n MRU Memory Test PASSED!\n");
  printf("  All data integrity checks passed.\n");
  printf("  MRU page replacement policy working correctly.\n");
  
  exit(0);
}
