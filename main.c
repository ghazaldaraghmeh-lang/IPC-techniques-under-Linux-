#include "common.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/msg.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int make_output_directories(const char *path)
{
    char directory[PATH_LEN];
    (void)snprintf(directory, sizeof(directory), "%s", path);
    char *end = strrchr(directory, '/');
    if (!end) return 0;
    *end = '\0';
    for (char *p = directory + 1; ; ++p) {
        if (*p == '/' || *p == '\0') {
            char saved = *p;
            *p = '\0';
            if (*directory && mkdir(directory, 0755) == -1) {
                struct stat status;
                if (errno != EEXIST || stat(directory, &status) == -1 || !S_ISDIR(status.st_mode)) return -1;
            }
            *p = saved;
            if (!saved) break;
        }
    }
    return 0;
}

int output_prepare(Ipc *ipc, const Config *cfg, char *error, size_t size)
{
    if (make_output_directories(cfg->output) == -1) {
        (void)snprintf(error, size, "create output directories: %s", strerror(errno)); return -1;
    }
    ipc->output_fd = open(cfg->output, O_RDWR | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (ipc->output_fd < 0) { (void)snprintf(error, size, "open output %.100s: %s", cfg->output, strerror(errno)); return -1; }
    struct stat output;
    if (fstat(ipc->output_fd, &output) == -1 || !S_ISREG(output.st_mode)) {
        (void)snprintf(error, size, "output must be a regular file"); return -1;
    }
    const char *inputs[] = { cfg->source, cfg->first_names, cfg->last_names, cfg->hospitals };
    for (size_t i = 0; i < sizeof(inputs)/sizeof(inputs[0]); ++i) {
        struct stat input;
        if (stat(inputs[i], &input) == -1) { (void)snprintf(error, size, "input stat failed: %s", strerror(errno)); return -1; }
        if (input.st_dev == output.st_dev && input.st_ino == output.st_ino) {
            (void)snprintf(error, size, "output aliases an input/configuration file; refusing to truncate it"); return -1;
        }
    }
    /* Prevent a second run from truncating the same file while this run owns it. */
    if (flock(ipc->output_fd, LOCK_EX | LOCK_NB) == -1) {
        (void)snprintf(error, size, "output is locked by another run: %s", strerror(errno)); return -1;
    }
    static const char header[] =
        "============================================================\n"
        "             CIVIL STATUS - BIRTH REGISTRATION              \n"
        "                  FORMATTED OUTPUT REPORT                  \n"
        "============================================================\n\n";
    if (ftruncate(ipc->output_fd, 0) == -1 || write_all(ipc->output_fd, header, sizeof(header)-1) == -1) {
        (void)snprintf(error, size, "prepare fresh output: %s", strerror(errno)); return -1;
    }
    return 0;
}

typedef struct { pid_t pid; int role, index; bool alive, term_sent, kill_sent; } Child;
enum { COUNTER_ROLE, ARRIVAL_ROLE, GUI_ROLE };

/* Directory holding the child executables (counter, families, gui): same as civil_status. */
static char program_dir[PATH_LEN] = ".";

static void find_program_dir(void)
{
    char path[PATH_LEN];
    ssize_t length = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (length <= 0) return;
    path[length] = '\0';
    char *slash = strrchr(path, '/');
    if (!slash) return;
    if (slash == path) slash[1] = '\0'; else *slash = '\0';
    (void)snprintf(program_dir, sizeof(program_dir), "%s", path);
}

/*
 * fork() + exec(): each child is replaced by its own program image, so ps/top show
 * "counter", "families" and "gui" instead of the parent's name "civil_status".
 * Everything the child needs is passed on the command line:
 *   <prog> CONFIG MSGID SHMID SEMID OUTPUT_FD OWNER_PID DEBUG INDEX
 */
static int spawn_child(Child *child, int role, int index, Ipc *ipc, const Config *cfg)
{
    static const char *const names[] = { "counter", "families", "gui" };
    char path[PATH_LEN + 16], a_msg[24], a_shm[24], a_sem[24], a_fd[24], a_owner[24], a_index[24];
    if (snprintf(path, sizeof(path), "%s/%s", program_dir, names[role]) >= (int)sizeof(path)) {
        fprintf(stderr, "program path too long\n"); return -1;
    }
    (void)snprintf(a_msg, sizeof(a_msg), "%d", ipc->msgid);
    (void)snprintf(a_shm, sizeof(a_shm), "%d", ipc->shmid);
    (void)snprintf(a_sem, sizeof(a_sem), "%d", ipc->semid);
    (void)snprintf(a_fd, sizeof(a_fd), "%d", role == COUNTER_ROLE ? ipc->output_fd : -1);
    (void)snprintf(a_owner, sizeof(a_owner), "%ld", (long)ipc->owner);
    (void)snprintf(a_index, sizeof(a_index), "%d", index);
    /* argv[0] is the display name: counter1, counter2, ... (the path above is what gets exec'd). */
    char display[32];
    if (role == COUNTER_ROLE) (void)snprintf(display, sizeof(display), "counter%d", index + 1);
    else (void)snprintf(display, sizeof(display), "%s", names[role]);
    char *args[] = { display, (char *)cfg->source, a_msg, a_shm, a_sem, a_fd,
                     a_owner, (char *)(ipc->debug ? "1" : "0"), a_index, NULL };
    pid_t pid = fork();
    if (pid == -1) { perror("fork"); return -1; }
    if (pid == 0) {
        /* Only counters write the report; the output fd is O_CLOEXEC, so keep it open for them. */
        if (role == COUNTER_ROLE) {
            if (fcntl(ipc->output_fd, F_SETFD, 0) == -1) { perror("fcntl"); _exit(EXIT_FAILURE); }
        }
        (void)execv(path, args);
        perror(path); /* exec only returns on failure */
        _exit(127);
    }
    *child = (Child){ .pid = pid, .role = role, .index = index, .alive = true };
    if (ipc->debug) printf("CHILD role=%s index=%d pid=%ld exec=%s\n",
        names[role], index + 1, (long)pid, path);
    return 0;
}

static void wake_receivers(Ipc *ipc, int counters)
{
    Job wake = { .mtype = 1, .ref = {0} };
    for (int i = 0; i < counters; ++i) {
        while (msgsnd(ipc->msgid, &wake, sizeof(wake.ref), IPC_NOWAIT) == -1) {
            if (errno == EINTR) continue;
            /* A full queue already supplies messages to unblock the receivers. */
            if (errno != EAGAIN && errno != EIDRM) perror("shutdown msgsnd");
            break;
        }
    }
}

static int supervise(Ipc *ipc, const Config *cfg, Child *children, int count)
{
    int alive = count, failed = 0;
    bool woken = false, workers_reported = false;
    double stopping_since = 0, closing_since = 0;
    while (alive > 0) {
        if (ipc_lock(ipc) == -1) {
            failed = 1;
            /* IPC itself is unusable: only signal/reap our recorded child PIDs. */
            for (int i = 0; i < count; ++i) if (children[i].alive) (void)kill(children[i].pid, SIGTERM);
            pause_ms(100);
            for (int i = 0; i < count; ++i) if (children[i].alive) {
                (void)kill(children[i].pid, SIGKILL);
                while (waitpid(children[i].pid, NULL, 0) < 0 && errno == EINTR) {}
                children[i].alive = false;
            }
            break;
        }
        Shared *shared = ipc->shared;
        if (caught_signal) { stop_locked(ipc, USER_SIGNAL, "supervisor received termination signal"); shared->close_gui = true; }
        check_limits_locked(ipc, cfg);
        if (shared->reason >= IO_FAILURE) shared->close_gui = true;
        bool running = shared->running, closing = shared->close_gui;
        ipc_unlock(ipc);
        double now = monotonic_now();
        if (!running && !woken) {
            stopping_since = now;
            wake_receivers(ipc, cfg->num_counters);
            woken = true;
        }
        if (closing && closing_since == 0) closing_since = now;
        int worker_count = 0;
        for (int i = 0; i < count; ++i) {
            Child *child = &children[i];
            if (!child->alive) continue;
            int status = 0;
            pid_t result = waitpid(child->pid, &status, WNOHANG);
            if (result == child->pid || (result < 0 && errno == ECHILD)) {
                child->alive = false; --alive;
                bool bad = result < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0;
                if (bad) failed = 1;
                if (ipc->debug) printf("REAP pid=%ld status=%d\n", (long)child->pid, status);
                if (ipc_lock(ipc) == -1) { failed = 1; continue; }
                if (ipc->shared->running) {
                    char detail[ERROR_LEN];
                    (void)snprintf(detail, sizeof(detail), "unexpected exit of %s pid=%ld status=%d",
                        child->role == GUI_ROLE ? "GUI" : child->role == ARRIVAL_ROLE ? "arrival process" : "counter",
                        (long)child->pid, status);
                    fprintf(stderr, "%s\n", detail);
                    stop_locked(ipc, CHILD_FAILURE, detail);
                    ipc->shared->close_gui = true;
                    failed = 1;
                }
                ipc_unlock(ipc);
                continue;
            }
            if (result < 0 && errno != EINTR) { perror("waitpid"); failed = 1; }
            if (child->role != GUI_ROLE) ++worker_count;
            double grace = child->role == GUI_ROLE ? closing_since : stopping_since;
            if (grace != 0 && now - grace > 2.0 && !child->term_sent) {
                fprintf(stderr, "shutdown: SIGTERM to owned child %ld\n", (long)child->pid);
                (void)kill(child->pid, SIGTERM); child->term_sent = true;
            }
            if (grace != 0 && now - grace > 3.0 && !child->kill_sent) {
                fprintf(stderr, "shutdown: SIGKILL to owned child %ld\n", (long)child->pid);
                (void)kill(child->pid, SIGKILL); child->kill_sent = true; failed = 1;
            }
        }
        if (!running && worker_count == 0 && !workers_reported) {
            if (ipc_lock(ipc) == 0) {
                ipc->shared->workers_done = true;
                event_locked(ipc, "supervisor", 0, "WORKERS_DONE; final GUI remains inspectable until Q/Esc/close");
                ipc_unlock(ipc);
            }
            workers_reported = true;
        }
        if (alive > 0) pause_ms(POLL_MS);
    }
    return failed;
}

/* Records are already in newly_born.txt (written live by the counters); only the footer remains. */
static int finish_report(const Ipc *ipc, uint64_t records)
{
    char footer[256];
    int length = snprintf(footer, sizeof(footer),
        "============================================================\n"
        " TOTAL REGISTERED BABIES: %" PRIu64 "\n"
        "============================================================\n", records);
    if (length < 0 || (size_t)length >= sizeof(footer) || write_all(ipc->output_fd, footer, (size_t)length) == -1) return -1;
    return fsync(ipc->output_fd) == -1 ? -1 : 0;
}

static void usage(const char *program)
{
    printf("Usage: %s [--headless] [--debug] CONFIG_FILE\n"
           "Default: OpenGL office window; Q/Esc or window close stops and cleans up.\n"
           "--headless: same simulation without a GUI process (for tests).\n"
           "--debug: print IPC IDs, seed, child PIDs and reap diagnostics.\n", program);
}

int main(int argc, char **argv)
{
    bool headless = false, debug = false;
    const char *filename = NULL;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--help") == 0) { usage(argv[0]); return 0; }
        if (strcmp(argv[i], "--headless") == 0) headless = true;
        else if (strcmp(argv[i], "--debug") == 0) debug = true;
        else if (argv[i][0] == '-' || filename) { usage(argv[0]); return 2; }
        else filename = argv[i];
    }
    if (!filename) { usage(argv[0]); return 2; }
    (void)setvbuf(stdout, NULL, _IONBF, 0);
    find_program_dir();
    if (install_signal_handlers() == -1) { perror("sigaction"); return 1; }
    Config cfg;
    char error[ERROR_LEN];
    Datasets *data = calloc(1, sizeof(*data));
    if (!data) { perror("calloc datasets"); return 1; }
    if (config_load(filename, &cfg, error, sizeof(error)) == -1 ||
        datasets_load(&cfg, data, error, sizeof(error)) == -1) {
        fprintf(stderr, "%s\n", error); free(data); return 2;
    }
    if (!headless && (!getenv("DISPLAY") || !*getenv("DISPLAY"))) {
        fprintf(stderr, "No DISPLAY set. Run in an X11 desktop, or use --headless for testing.\n");
        free(data); return 2;
    }
    Ipc ipc = { .msgid = -1, .shmid = -1, .semid = -1, .output_fd = -1,
                .owner = getpid(), .debug = debug, .shared = NULL };
    if (output_prepare(&ipc, &cfg, error, sizeof(error)) == -1) {
        fprintf(stderr, "%s\n", error); ipc_detach(&ipc); free(data); return 1;
    }
    uint32_t seed = cfg.seed;
    if (seed == 0) {
        struct timespec fresh;
        if (clock_gettime(CLOCK_REALTIME, &fresh) == -1) { perror("clock_gettime realtime"); ipc_detach(&ipc); free(data); return 1; }
        seed = (uint32_t)fresh.tv_sec ^ (uint32_t)fresh.tv_nsec ^ (uint32_t)getpid();
        if (!seed) seed = 1;
    }
    if (ipc_create(&ipc, &cfg, seed) == -1) { (void)ipc_cleanup(&ipc); free(data); return 1; }
    printf("START counters=%d processes=%d mode=%s seed=%" PRIu32 " datasets=%d/%d/%d/%d\n",
        cfg.num_counters, cfg.num_counters + (headless ? 2 : 3), headless ? "headless" : "OpenGL",
        seed, data->male_count, data->female_count, data->last_count, data->hospital_count);
    Child children[MAX_COUNTERS + 2];
    int count = 0, startup_failed = 0;
    for (int i = 0; i < cfg.num_counters; ++i) {
        if (caught_signal || spawn_child(&children[count], COUNTER_ROLE, i, &ipc, &cfg) == -1) { startup_failed = 1; break; }
        ++count;
    }
    if (!startup_failed) {
        if (spawn_child(&children[count], ARRIVAL_ROLE, 0, &ipc, &cfg) == -1) startup_failed = 1;
        else ++count;
    }
    if (!startup_failed && !headless) {
        if (spawn_child(&children[count], GUI_ROLE, 0, &ipc, &cfg) == -1) startup_failed = 1;
        else ++count;
    }
    if (startup_failed) (void)request_stop(&ipc, STARTUP_FAILURE, "partial startup; stopping already-created children", true);
    int failed = startup_failed | supervise(&ipc, &cfg, children, count);
    static Shared final;
    if (ipc_snapshot(&ipc, &final) == -1) { failed = 1; fprintf(stderr, "Final snapshot unavailable: IPC failed.\n"); }
    else {
        uint64_t sum = 0;
        for (int i = 0; i < cfg.num_counters; ++i) sum += final.counters[i].registered;
        printf("FINAL reason=%s elapsed=%.6f arrived=%" PRIu64 " registered=%" PRIu64
               " unhappy=%" PRIu64 " completed=%" PRIu64 " rejected=%" PRIu64
               " stopped=%" PRIu64 " waiting=%d counter_sum=%" PRIu64
               " storage_pauses=%" PRIu64 " queue_pauses=%" PRIu64 "\n",
            stop_reason_name(final.reason), final.stopped_at, final.arrived, final.registered,
            final.unhappy, final.completed, final.rejected, final.interrupted, final.waiting, sum,
            final.storage_pauses, final.queue_pauses);
        for (int i = 0; i < cfg.num_counters; ++i)
            printf("COUNTER index=%d pid=%ld registered=%" PRIu64 "\n", i + 1,
                   (long)final.counters[i].pid, final.counters[i].registered);
        if (sum != final.registered || final.waiting != 0 ||
            final.arrived != final.completed + final.rejected + final.unhappy + final.interrupted) {
            fprintf(stderr, "Final accounting invariant failed\n"); failed = 1;
        }
        if (final.reason >= IO_FAILURE) failed = 1;
    }
    if (finish_report(&ipc, final.registered) == -1) {
        fprintf(stderr, "Could not finalize output report: %s\n", strerror(errno));
        failed = 1;
    } else printf("REPORT formatted_output=%s records=%" PRIu64 "\n", cfg.output, final.registered);
    if (ipc_cleanup(&ipc) == -1) failed = 1;
    if (debug) printf("CLEANUP owned resources removed; all children reaped\n");
    free(data);
    if (caught_signal) return 128 + caught_signal;
    return failed ? 1 : 0;
}
