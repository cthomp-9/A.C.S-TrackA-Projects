#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <unistd.h>

#define STEP 4096UL
static volatile uint32_t final_index;

static double seconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1.0e9;
}
static uint32_t next_rand(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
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
        if (sscanf(line, "%lx-%lx", &a, &b) == 2 && strchr(line, '-')) {
            matched = ((uintptr_t)a <= target && target < (uintptr_t)b);
        } else if (matched && sscanf(line, "AnonHugePages: %ld kB", &huge) == 1) {
            break;
        }
    }
    fclose(f);
    return huge;
}
static int usage(void) {
    fprintf(stderr, "Usage: memory_bench MODE SIZE_MB PASSES SEED\n"
                    "  MODE: small or huge; e.g. memory_bench huge 512 100 4320\n");
    return 2;
}
int main(int argc, char **argv) {
    if (argc != 5) return usage();
    bool huge = strcmp(argv[1], "huge") == 0;
    if (!huge && strcmp(argv[1], "small") != 0) return usage();
    char *end;
    unsigned long mb = strtoul(argv[2], &end, 10);
    if (*end || mb < 4 || mb > 16384) return usage();
    unsigned long passes = strtoul(argv[3], &end, 10);
    if (*end || passes < 1 || passes > 100000) return usage();
    uint32_t seed = (uint32_t)strtoul(argv[4], &end, 10);
    if (*end || !seed) return usage();
    size_t bytes = (size_t)mb * 1024UL * 1024UL;
    size_t pages = bytes / STEP;
    if (pages > UINT32_MAX) { fprintf(stderr, "Too many pages\n"); return 2; }

    uint8_t *buffer = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (buffer == MAP_FAILED) { perror("mmap"); return 1; }
    int advice = huge ? MADV_HUGEPAGE : MADV_NOHUGEPAGE;
    if (madvise(buffer, bytes, advice)) {
        perror("madvise"); munmap(buffer, bytes); return 1;
    }
    uint32_t *order = malloc(pages * sizeof *order);
    if (!order) { perror("malloc"); munmap(buffer, bytes); return 1; }
    for (size_t i = 0; i < pages; i++) order[i] = (uint32_t)i;
    uint32_t rng = seed;
    for (size_t i = pages - 1; i > 0; i--) {
        size_t j = next_rand(&rng) % (i + 1);
        uint32_t t = order[i]; order[i] = order[j]; order[j] = t;
    }
    struct rusage before_init, after_init, before_walk, after_walk;
    getrusage(RUSAGE_SELF, &before_init);
    // Put the next page index in the first four bytes of each 4-KiB page.
    // The chain visits every page in a shuffled order and returns to the start.
    for (size_t i = 0; i < pages; i++) {
        *(uint32_t *)(buffer + (size_t)order[i] * STEP) = order[(i + 1) % pages];
    }
    getrusage(RUSAGE_SELF, &after_init);
    uint32_t start = order[0], index = start;
    for (size_t i = 0; i < pages; i++) {
        index = *(volatile uint32_t *)(buffer + (size_t)index * STEP);
    }
    if (index != start) {
        fprintf(stderr, "ERROR: pointer chain did not complete a cycle\n");
        free(order); munmap(buffer, bytes); return 1;
    }
    long anon_huge_kb = huge_kb_for_mapping(buffer);
    index = start;
    getrusage(RUSAGE_SELF, &before_walk);
    double t0 = seconds();
    for (unsigned long rep = 0; rep < passes; rep++) {
        for (size_t i = 0; i < pages; i++) {
            index = *(volatile uint32_t *)(buffer + (size_t)index * STEP);
        }
    }
    double dt = seconds() - t0;
    getrusage(RUSAGE_SELF, &after_walk);
    if (index != start) {
        fprintf(stderr, "ERROR: post-timing correctness check failed\n");
        free(order); munmap(buffer, bytes); return 1;
    }
    final_index = index;
    unsigned long long access_count = (unsigned long long)passes * pages;
    printf("%s,%lu,%lu,%llu,%.9f,%.5f,%ld,%ld,%ld,%ld,%ld,%ld,%u\n",
           huge ? "huge" : "small", mb, passes, access_count, dt,
           dt * 1e9 / (double)access_count, anon_huge_kb,
           after_init.ru_minflt - before_init.ru_minflt,
           after_init.ru_majflt - before_init.ru_majflt,
           after_walk.ru_minflt - before_walk.ru_minflt,
           after_walk.ru_majflt - before_walk.ru_majflt,
           after_walk.ru_maxrss, final_index);
    if (huge && anon_huge_kb <= 0)
        fprintf(stderr, "WARNING: THP was requested but no 2-MiB AnonHugePages were verified. Do not interpret as a confirmed huge-page result.\n");
    free(order);
    munmap(buffer, bytes);
    return 0;
}
