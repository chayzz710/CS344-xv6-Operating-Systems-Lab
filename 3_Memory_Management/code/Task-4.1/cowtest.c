#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

void
cowtest()
{
  printf("starting cowtest\n");

  char *p = sbrk(4096); // Allocate one page
  if (p == (char*)-1) {
    printf("sbrk failed\n");
    exit(1);
  }

  // Write to the page in the parent
  memset(p, 'A', 4096);
  printf("Parent: page content is '%c'\n", p[0]);

  int pid = fork();
  if (pid < 0) {
    printf("fork failed\n");
    exit(1);
  }

  if (pid == 0) {
    // Child process
    printf("Child: page content before write is '%c'\n", p[0]);
    printf("Child: attempting to write to the shared page...\n");

    // This write should trigger a page fault and a copy.
    p[0] = 'B';
    
    printf("Child: write successful. New content is '%c'\n", p[0]);
    printf("Child exiting.\n");
    exit(0);
  } else {
    // Parent process
    wait(0);
    printf("Parent: child has finished.\n");
    printf("Parent: checking page content after child's write...\n");

    // The parent's page should remain unchanged.
    if (p[0] == 'A') {
      printf("SUCCESS: Parent's page content is still '%c'. COW works!\n", p[0]);
    } else {
      printf("FAILURE: Parent's page content changed to '%c'. COW failed.\n", p[0]);
    }
  }
}

int
main(void)
{
  cowtest();
  exit(0);
}