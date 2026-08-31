#include "user/user.h"
#include "kernel/fcntl.h"
#include "kernel/types.h"
#include "kernel/stat.h"

long 
recursive_sum(long n){
    long ans = 0;
    for(long i = 0; i <= n; i++){
        ans += i;
    }
    return ans;
}

int 
main(void) {
    int pid;
    long p = 0;
    int a = 0;
    int b = 0;
    int c = 0;
    printf("=== Simple WRR test ===\n");

    int fd;
    char buf[100];
    int n;

    fd = open("file.txt", O_RDONLY);

    // Child 1: mid priority
    if ((pid = fork()) == 0) {
        set_tickets(20);  // mid priority
        for (long i = 0; i < 500000000; i++) {
            if (i % 10000000 == 0) {p = recursive_sum(2000000); printf("A%d \n", ++a);}
        }
        printf("\nRecursive sum completed!\n");
        exit(0);
    }

    // Child 2: high priority
    if ((pid = fork()) == 0) {
        set_tickets(30);  // high priority
        for (long i = 0; i < 500000000; i++) {
            if (i % 10000000 == 0){
                while((n = read(fd, buf, sizeof(buf)-1)) > 0){
                    buf[n] = '\0';
                }
                printf("B%d \n", ++c);
            }
        }
        printf("\nfile.txt read completely!\n");
        exit(0);
    }

    // Child 3: low priority
    if ((pid = fork()) == 0) {
        set_tickets(3);  // low priority
        for (long i = 0; i < 500000000; i++) {
            if (i % 10000000 == 0) {printf("C%d \n", ++b);}
        }
        printf("\nPrinted Random Characters!!\n");
        exit(0);
    }
    
    // Parent waits for all children
    wait(0);
    wait(0);
    wait(0);
    a = p;
    printf("\n=== WRR test finished ===\n");
    exit(0);
}