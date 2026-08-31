#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

void cpu_bound(char id, int tickets) {
    set_tickets(tickets);
    for (long i = 0; i < 300000000; i++) {
        if (i % 50000000 == 0) {
            printf("%c\n", id);
        }
    }
    printf("\nCPU-bound %c finished.\n", id);
    exit(0);
}

void io_bound(char id, int tickets) {
    set_tickets(tickets);
    for (int i = 0; i < 10; i++) {
        printf("%c\n", id);
        sleep(3);  // I/O wait
    }
    printf("\nIO-bound %c finished.\n", id);
    exit(0);
}

int main(void) {
    printf("Starting lottery scheduling mixed test...\n");

    int pid1 = fork();
    if (pid1 == 0) {
        cpu_bound('X', 50);
    }

    int pid2 = fork();
    if (pid2 == 0) {
        cpu_bound('Y', 300); 
    }

    int pid3 = fork();
    if (pid3 == 0) {
        io_bound('Z', 200); // IO-BOUND
    }
    wait(0);
    wait(0);
    wait(0);
    printf("\nLottery mixed test finished.\n");
    exit(0);
}
