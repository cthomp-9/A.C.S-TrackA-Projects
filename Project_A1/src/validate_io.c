#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#define N (1024U*1024U)
static int read_full(int fd, void *buf) {
    size_t got = 0;
    while (got < N) {
        ssize_t n = pread(fd, (unsigned char *)buf + got, N - got, (off_t)got);
        if (n <= 0) { if (n < 0) perror("pread"); return -1; }
        got += (size_t)n;
    }
    return 0;
}
int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "Usage: validate_io FILE\n"); return 2; }
    void *a = NULL, *b = NULL;
    if (posix_memalign(&a, 4096, N) || posix_memalign(&b, 4096, N)) {
        fprintf(stderr, "aligned memory allocation failed\n"); free(a); free(b); return 1;
    }
    int fd1 = open(argv[1], O_RDONLY), fd2 = open(argv[1], O_RDONLY | O_DIRECT);
    if (fd1 < 0 || fd2 < 0 || read_full(fd1, a) || read_full(fd2, b)) {
        perror("open/read: check native Linux filesystem for O_DIRECT support");
        if (fd1 >= 0) close(fd1);
        if (fd2 >= 0) close(fd2);
        free(a); free(b); return 1;
    }
    int result = memcmp(a, b, N);
    printf("I/O correctness: %s (first 1 MiB buffered vs direct identical)\n",
           result ? "FAIL" : "PASS");
    close(fd1); close(fd2); free(a); free(b);
    return result != 0;
}
