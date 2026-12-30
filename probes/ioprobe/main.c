/* PS5LM ioprobe: how fast can expert weights come off a drive?
 *
 * Streaming MoE experts from storage (docs/OFFLOAD.md) reads one expert slab
 * per tensor, about 0.6 MiB at Q4_K_M for Qwen3.6/Ornith 35B-A3B, from random
 * places in the GGUF, from a few threads at once. This reads a big file that
 * way: sequential 8 MiB reads first, then random 4 KiB-aligned reads of 0.5,
 * 1 and 2 MiB from 1, 4 and 8 threads, with O_DIRECT (no page cache) and
 * buffered. 512 MiB per run, a 2 MiB buffer per thread: safe next to the app.
 *
 * usage (elfldr): ioprobe.elf?args=/data/PS5LM/models/<big>.gguf
 * When launched with no arguments (e.g. from a GUI payload manager), it scans
 * /data/PS5LM/models and /data/ps5-drive for a file >= 1 GiB; if none exists,
 * it creates a temporary 1.5 GiB file at /data/ioprobe-tmp.bin, benchmarks it,
 * and deletes it. Results are mirrored to /data/ps5-drive/ioprobe-results.txt.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MiB ((size_t)1024 * 1024)
#define TOTAL (512 * MiB)
#define TMP_BENCH_BYTES ((off_t)3 * (off_t)TOTAL)
#define TMP_PATH "/data/ioprobe-tmp.bin"
#define RESULTS_PATH "/data/ps5-drive/ioprobe-results.txt"

static FILE *g_log = NULL;

__attribute__((format(printf, 1, 2)))
static void log_msg(const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    vprintf(fmt, ap);
    fflush(stdout);
    if (g_log != NULL) {
        vfprintf(g_log, fmt, ap2);
        fflush(g_log);
    }
    va_end(ap2);
    va_end(ap);
}

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void find_largest_file(const char *dir_path, char *out_path, size_t out_sz, off_t *out_size) {
    DIR *dir = opendir(dir_path);
    if (dir == NULL)
        return;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        char cand[1024];
        int n = snprintf(cand, sizeof(cand), "%s/%s", dir_path, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(cand))
            continue;
        struct stat st;
        if (stat(cand, &st) != 0 || !S_ISREG(st.st_mode))
            continue;
        if (st.st_size >= (off_t)(2 * TOTAL) && st.st_size > *out_size) {
            int m = snprintf(out_path, out_sz, "%s", cand);
            if (m >= 0 && (size_t)m < out_sz)
                *out_size = st.st_size;
        }
    }
    closedir(dir);
}

static int create_temp_file(const char *path, off_t total_bytes) {
    const size_t chunk = 8 * MiB;
    uint8_t *buf = malloc(chunk);
    if (buf == NULL) {
        log_msg("ioprobe: malloc(%zu) failed\n", chunk);
        return -1;
    }
    /* Non-zero pattern so storage cannot compress/skip zero blocks. */
    uint32_t x = 0x9e3779b9u;
    for (size_t i = 0; i < chunk; i += 4) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        memcpy(buf + i, &x, 4);
    }

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        log_msg("ioprobe: open(%s) failed: %s\n", path, strerror(errno));
        free(buf);
        return -1;
    }
    const double t0 = now_s();
    off_t written = 0;
    while (written < total_bytes) {
        size_t todo = chunk;
        if (total_bytes - written < (off_t)todo)
            todo = (size_t)(total_bytes - written);
        size_t off = 0;
        while (off < todo) {
            ssize_t w = write(fd, buf + off, todo - off);
            if (w <= 0) {
                log_msg("ioprobe: write(%s) failed: %s\n", path, strerror(errno));
                close(fd);
                unlink(path);
                free(buf);
                return -1;
            }
            off += (size_t)w;
        }
        written += (off_t)todo;
    }
    if (fsync(fd) != 0)
        log_msg("ioprobe: fsync(%s) warning: %s\n", path, strerror(errno));
    close(fd);
    free(buf);
    const double dt = now_s() - t0;
    log_msg("ioprobe: created temp %.2f GiB file %s (%.0f MB/s write)\n",
            (double)total_bytes / (double)(1024 * MiB), path, (double)total_bytes / dt / 1e6);
    return 0;
}

struct job {
    int fd;
    off_t file_len;
    size_t chunk;
    size_t reads;
    unsigned seed;
    int seq;     // sequential from offset 0 instead of random
    int failed;
};

static void *reader(void *arg) {
    struct job *j = arg;
    void *buf = NULL;
    if (posix_memalign(&buf, 4096, j->chunk) != 0) {
        j->failed = 1;
        return NULL;
    }
    const off_t span = (j->file_len - (off_t)j->chunk) / 4096;
    for (size_t i = 0; i < j->reads; i++) {
        off_t off = j->seq ? (off_t)(i * j->chunk) : (off_t)(rand_r(&j->seed) % span) * 4096;
        if (pread(j->fd, buf, j->chunk, off) != (ssize_t)j->chunk) {
            j->failed = 1;
            break;
        }
    }
    free(buf);
    return NULL;
}

static void run(const char *path, off_t len, int direct, int seq, size_t chunk, int threads) {
    pthread_t th[8];
    struct job jobs[8];
    int fds[8];
    for (int i = 0; i < threads; i++) {
        fds[i] = open(path, O_RDONLY | (direct ? O_DIRECT : 0));
        if (fds[i] < 0) {
            log_msg("%-8s open failed: %s\n", direct ? "direct" : "buffered", strerror(errno));
            for (int k = 0; k < i; k++)
                close(fds[k]);
            return;
        }
        jobs[i] = (struct job){fds[i], len, chunk, TOTAL / chunk / threads, 12345u + i * 7919u, seq, 0};
    }
    const double t0 = now_s();
    for (int i = 0; i < threads; i++)
        pthread_create(&th[i], NULL, reader, &jobs[i]);
    int failed = 0;
    for (int i = 0; i < threads; i++) {
        pthread_join(th[i], NULL);
        failed |= jobs[i].failed;
        close(fds[i]);
    }
    const double dt = now_s() - t0;
    log_msg("%-8s %-10s %4zu KiB x %d threads: %7.0f MB/s%s\n", direct ? "direct" : "buffered",
            seq ? "sequential" : "random", chunk / 1024, threads, TOTAL / dt / 1e6, failed ? " (a read failed)" : "");
}

int main(int argc, char **argv) {
    g_log = fopen(RESULTS_PATH, "w");
    char target_path[1024];
    target_path[0] = '\0';
    off_t target_size = 0;
    int created_tmp = 0;

    if (argc >= 2) {
        struct stat st;
        if (stat(argv[1], &st) != 0 || st.st_size < (off_t)(2 * TOTAL)) {
            log_msg("ioprobe: %s is missing or under 1 GiB\n", argv[1]);
            if (g_log != NULL)
                fclose(g_log);
            return 1;
        }
        snprintf(target_path, sizeof(target_path), "%s", argv[1]);
        target_size = st.st_size;
    } else {
        log_msg("ioprobe: no args; scanning /data/PS5LM/models and /data/ps5-drive for a >= 1 GiB file...\n");
        find_largest_file("/data/PS5LM/models", target_path, sizeof(target_path), &target_size);
        find_largest_file("/data/ps5-drive", target_path, sizeof(target_path), &target_size);
        if (target_path[0] == '\0') {
            log_msg("ioprobe: none found; creating temporary %.2f GiB file at %s\n",
                    (double)TMP_BENCH_BYTES / (double)(1024 * MiB), TMP_PATH);
            if (create_temp_file(TMP_PATH, TMP_BENCH_BYTES) != 0) {
                if (g_log != NULL)
                    fclose(g_log);
                return 1;
            }
            snprintf(target_path, sizeof(target_path), "%s", TMP_PATH);
            target_size = TMP_BENCH_BYTES;
            created_tmp = 1;
        }
    }

    log_msg("PS5LM ioprobe: %s, %.2f GiB\n", target_path, target_size / (double)(1024 * MiB));
    static const size_t chunks[] = {MiB / 2, MiB, 2 * MiB};
    static const int threads[] = {1, 4, 8};
    for (int direct = 1; direct >= 0; direct--) {
        run(target_path, target_size, direct, 1, 8 * MiB, 1);
        for (size_t c = 0; c < 3; c++)
            for (size_t t = 0; t < 3; t++)
                run(target_path, target_size, direct, 0, chunks[c], threads[t]);
    }

    if (created_tmp) {
        if (unlink(TMP_PATH) == 0)
            log_msg("ioprobe: removed temporary file %s\n", TMP_PATH);
        else
            log_msg("ioprobe: warning: failed to remove %s: %s\n", TMP_PATH, strerror(errno));
    }
    log_msg("done\n");
    if (g_log != NULL)
        fclose(g_log);
    return 0;
}
