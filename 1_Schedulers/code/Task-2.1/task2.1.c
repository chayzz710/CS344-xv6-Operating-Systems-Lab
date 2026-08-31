#include "kernel/types.h"
#include "user/user.h"

int main(void) {
    int pid;

    printf("=== Simple WRR test ===\n");

    // Child 1: high priority
    if ((pid = fork()) == 0) {
        set_priority(10);  // high priority
        for (long i = 0; i < 500000000; i++) {
            if (i % 10000000 == 0) write(1, "A ", 1);
        }

        fprintf(1, "\nProcess A with priority 10 finished\n");
        exit(0);
    }

    // Child 2: medium priority
    if ((pid = fork()) == 0) {
        set_priority(3);  // medium priority
        for (long i = 0; i < 500000000; i++) {
            if (i % 10000000 == 0) write(1, "B ", 1);
        }

        fprintf(1, "\nProcess B with priority 3 finished\n");
        exit(0);
    }

    // Child 3: low priority
    if ((pid = fork()) == 0) {
        set_priority(5);  // low priority
        for (long i = 0; i < 500000000; i++) {
            if (i % 10000000 == 0) write(1, "C ", 1);
        }

        fprintf(1, "\nProcess C with priority 5 finished\n");
        exit(0);
    }

    // Parent waits for all children
    wait(0);
    wait(0);
    wait(0);

    printf("\n=== WRR test finished ===\n");
    exit(0);
}
