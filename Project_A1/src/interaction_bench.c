#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/resource.h>

#define STEP 4096UL
#define CHUNK (1024UL * 1024UL)
static volatile uint64_t last_checksum;
static double seconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1.0e9;
}
static uint32_t next_rand(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return *state = x;
}
static long huge_kb_for_mapping(void *addr) {
    FILE *f = fopen("/proc/self/smaps", "r");
    if (!f) return -1;
    char line[512];
    uintptr_t target = (uintptr_t)addr;
    bool matched = false;
    long huge = -1;
    while (fgets(line, sizeof line, f)) {
        unsigned long a, b;
        if (sscanf(line, "%lx-%lx", &a, &b) == 2 && strchr(line, '-'))
            matched = ((uintptr_t)a <= target && target < (uintptr_t)b);
        else if (matched && sscanf(line, "AnonHugePages: %ld kB", &huge) == 1)
            break;
    }
    fclose(f);
    return huge;
}
static int usage(void) {
    fprintf(stderr, "Usage: interaction_bench MODE IOMODE FILE SIZE_MB PASSES SEED\n"
                    "  MODE: small|huge; IOMODE: buffered|direct\n");
    return 2;
}
int main(int argc, char **argv) {
    if (argc != 7) return usage();
    bool huge = strcmp(argv[1], "huge") == 0;
    bool direct = strcmp(argv[2], "direct") == 0;
    if ((!huge && strcmp(argv[1], "small")) ||
        (!direct && strcmp(argv[2], "buffered"))) return usage();
    const char *path = argv[3];
    char *end;
    unsigned long mb = strtoul(argv[4], &end, 10);
    if (*end || mb < 4 || mb > 16384) return usage();
    unsigned long passes = strtoul(argv[5], &end, 10);
    if (*end || passes < 1 || passes > 100000) return usage();
    uint32_t seed = (uint32_t)strtoul(argv[6], &end, 10);
    if (*end || !seed) return usage();
    size_t bytes = (size_t)mb * 1024UL * 1024UL;
    size_t pages = bytes / STEP;
    if (pages > UINT32_MAX) return usage();

    // Anonymous mmap is 4-KiB aligned, which is sufficient for 1-MiB O_DIRECT reads.
    uint8_t *buffer = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (buffer == MAP_FAILED) { perror("mmap"); return 1; }
    if (madvise(buffer, bytes, huge ? MADV_HUGEPAGE : MADV_NOHUGEPAGE)) {
        perror("madvise"); munmap(buffer, bytes); return 1;
    }
    for (size_t off = 0; off < bytes; off += STEP) buffer[off] = 0;
    int fd = open(path, O_RDONLY | (direct ? O_DIRECT : 0));
    if (fd < 0) {
        perror("open (O_DIRECT may be unsupported on this filesystem)");
        munmap(buffer, bytes); return 1;
    }
    size_t got = 0;
    double t0 = seconds();
    while (got < bytes) {
        size_t amount = bytes - got < CHUNK ? bytes - got : CHUNK;
        ssize_t n = pread(fd, buffer + got, amount, (off_t)got);
        if (n < 0) {
            perror("pread (check direct-I/O alignment and native Linux filesystem)");
            close(fd); munmap(buffer, bytes); return 1;
        }
        if (n == 0) {
            fprintf(stderr, "File too small: requested %zu bytes, read %zu\n", bytes, got);
            close(fd); munmap(buffer, bytes); return 1;
        }
        got += (size_t)n;
    }
    double read_seconds = seconds() - t0;
    close(fd);

    uint32_t *next = malloc(pages * sizeof *next);
    uint32_t *order = malloc(pages * sizeof *order);
    if (!next || !order) { perror("malloc"); free(next); free(order); munmap(buffer, bytes); return 1; }
    for (size_t i = 0; i < pages; i++) order[i] = (uint32_t)i;
    uint32_t rng = seed;
    for (size_t i = pages - 1; i > 0; i--) {
        size_t j = next_rand(&rng) % (i + 1);
        uint32_t tmp = order[i]; order[i] = order[j]; order[j] = tmp;
    }
    for (size_t i = 0; i < pages; i++) next[order[i]] = order[(i + 1) % pages];
    uint32_t index = order[0];
    uint64_t checksum = 0;
    volatile uint8_t *v = buffer;
    // The timed phase samples one byte per page in randomized dependent order.
    // Every page is sampled equally, so checksum must match for all four cases.
    t0 = seconds();
    for (unsigned long rep = 0; rep < passes; rep++) {
        for (size_t i = 0; i < pages; i++) {
            checksum += v[(size_t)index * STEP];
            index = next[index];
        }
    }
    double scan_seconds = seconds() - t0;
    if (index != order[0]) {
        fprintf(stderr, "ERROR: randomized permutation did not close\n");
        free(next); free(order); munmap(buffer, bytes); return 1;
    }
    last_checksum = checksum;
    long anon_huge_kb = huge_kb_for_mapping(buffer);
    printf("%s,%s,%lu,%lu,%.9f,%.9f,%.9f,%ld,%llu,%llu\n",
           huge ? "huge" : "small", direct ? "direct" : "buffered", mb, passes,
           read_seconds, scan_seconds, read_seconds + scan_seconds,
           anon_huge_kb, (unsigned long long)got,
           (unsigned long long)last_checksum);
    if (huge && anon_huge_kb <= 0)
        fprintf(stderr, "WARNING: THP not verified; huge-page result may be invalid.\n");
    free(next); free(order); munmap(buffer, bytes);
    return 0;
}
