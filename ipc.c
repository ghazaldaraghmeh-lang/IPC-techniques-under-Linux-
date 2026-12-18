#include "common.h"
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/sem.h>
#include <sys/shm.h>
#include <time.h>
#include <unistd.h>

volatile sig_atomic_t caught_signal = 0;
union semun { int val; struct semid_ds *buf; unsigned short *array; };

int write_all(int fd, const char *buffer, size_t size)
{
    size_t written = 0;
    while (written < size) {
        ssize_t count = write(fd, buffer + written, size - written);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) { if (count == 0) errno = EIO; return -1; }
        written += (size_t)count;
    }
    return 0;
}

static void catch_signal(int number) { caught_signal = number; }

int install_signal_handlers(void)
{
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = catch_signal;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL) == -1 ||
        sigaction(SIGTERM, &action, NULL) == -1 ||
        sigaction(SIGHUP, &action, NULL) == -1) return -1;
    action.sa_handler = SIG_IGN;
    /* Broken console pipes must not kill a process inside a critical section. */
    if (sigaction(SIGPIPE, &action, NULL) == -1 ||
        sigaction(SIGXFSZ, &action, NULL) == -1) return -1;
    return 0;
}

double monotonic_now(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) == -1) {
        perror("clock_gettime(CLOCK_MONOTONIC)");
        abort();
    }
    return (double)time.tv_sec + (double)time.tv_nsec / 1000000000.0;
}

void pause_ms(int ms)
{
    struct timespec delay = { ms / 1000, (long)(ms % 1000) * 1000000L };
    /* Return promptly on a signal; normal control flow examines the flag. */
    (void)nanosleep(&delay, NULL);
}

void seed_process(uint32_t base, uint32_t stream)
{
    uint32_t seed = base + stream * UINT32_C(0x9e3779b9);
    seed ^= seed >> 16;
    seed *= UINT32_C(0x85ebca6b);
    seed ^= seed >> 13;
    seed *= UINT32_C(0xc2b2ae35);
    seed ^= seed >> 16;
    srand(seed);
}

int random_inclusive(int min, int max)
{
    unsigned long span = (unsigned long)(max - min) + 1UL;
    unsigned long range = (unsigned long)RAND_MAX + 1UL;
    unsigned long limit = range - range % span, value;
    do { value = (unsigned long)rand(); } while (value >= limit);
    return min + (int)(value % span);
}

int days_in_month(int year, int month)
{
    static const int days[] = { 31,28,31,30,31,30,31,31,30,31,30,31 };
    if (month < 1 || month > 12) return 0;
    if (month == 2 && year % 4 == 0 && (year % 100 != 0 || year % 400 == 0))
        return 29;
    return days[month - 1];
}

bool valid_label(const char *text, size_t capacity)
{
    size_t length = strnlen(text, capacity);
    bool letter = false;
    if (length == 0 || length == capacity || text[0] == ' ' || text[length-1] == ' ')
        return false;
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = (unsigned char)text[i];
        if (c < 32 || c > 126 || c == '|' || c == '#') return false;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) letter = true;
    }
    return letter;
}

const char *family_state_name(FamilyState state)
{
    static const char *names[] = {
        "EMPTY", "WAITING", "IN_SERVICE", "COMPLETED", "LEFT_UNHAPPY", "REJECTED", "STOPPED"
    };
    return state >= EMPTY && state <= STOPPED ? names[state] : "INVALID";
}
const char *counter_state_name(CounterState state)
{
    static const char *names[] = { "AVAILABLE", "PROCESSING", "RESTING", "STOPPED" };
    return state >= AVAILABLE && state <= COUNTER_STOPPED ? names[state] : "INVALID";
}
const char *stop_reason_name(StopReason reason)
{
    static const char *names[] = {
        "NONE", "RUNTIME_LIMIT", "REGISTERED_LIMIT", "UNHAPPY_LIMIT", "COUNTER_LIMIT",
        "USER_SIGNAL", "GUI_CLOSED", "IO_FAILURE", "IPC_FAILURE", "CHILD_FAILURE", "STARTUP_FAILURE"
    };
    return reason >= NO_STOP && reason <= STARTUP_FAILURE ? names[reason] : "INVALID";
}

int ipc_create(Ipc *ipc, const Config *cfg, uint32_t seed)
{
    union semun argument;
    struct msqid_ds queue;
    /* IPC_PRIVATE creates fresh objects; fork inherits these IDs and the attachment. */
    ipc->msgid = msgget(IPC_PRIVATE, IPC_CREAT | 0600);
    if (ipc->msgid == -1) { perror("msgget"); return -1; }
    if (msgctl(ipc->msgid, IPC_STAT, &queue) == -1) { perror("msgctl IPC_STAT"); return -1; }
    if (queue.msg_qbytes < FAMILY_SLOTS * sizeof(JobRef)) {
        fprintf(stderr, "Queue capacity %lu is smaller than required %zu bytes\n",
                (unsigned long)queue.msg_qbytes, FAMILY_SLOTS * sizeof(JobRef));
        return -1;
    }
    ipc->shmid = shmget(IPC_PRIVATE, sizeof(Shared), IPC_CREAT | 0600);
    if (ipc->shmid == -1) { perror("shmget"); return -1; }
    ipc->shared = shmat(ipc->shmid, NULL, 0);
    if (ipc->shared == (void *)-1) { ipc->shared = NULL; perror("shmat"); return -1; }
    ipc->semid = semget(IPC_PRIVATE, 1, IPC_CREAT | 0600);
    if (ipc->semid == -1) { perror("semget"); return -1; }
    argument.val = 1;
    if (semctl(ipc->semid, 0, SETVAL, argument) == -1) { perror("semctl SETVAL"); return -1; }
    memset(ipc->shared, 0, sizeof(Shared));
    ipc->shared->running = true;
    ipc->shared->start = monotonic_now();
    ipc->shared->base_seed = seed;
    ipc->shared->next_ticket = ipc->shared->next_registration = 1;
    for (int i = 0; i < cfg->num_counters; ++i) ipc->shared->counters[i].state = AVAILABLE;
    if (ipc->debug)
        printf("IPC owner=%ld msgid=%d shmid=%d semid=%d shared_bytes=%zu job_bytes=%zu queue_bytes=%lu seed=%" PRIu32 "\n",
               (long)ipc->owner, ipc->msgid, ipc->shmid, ipc->semid, sizeof(Shared),
               sizeof(JobRef), (unsigned long)queue.msg_qbytes, seed);
    return 0;
}

int ipc_lock(Ipc *ipc)
{
    struct sembuf operation = { 0, -1, SEM_UNDO };
    while (semop(ipc->semid, &operation, 1) == -1) {
        if (errno == EINTR) continue;
        perror("semop acquire");
        if (getpid() != ipc->owner) (void)kill(ipc->owner, SIGTERM);
        return -1;
    }
    return 0;
}

void ipc_unlock(Ipc *ipc)
{
    /* Balanced SEM_UNDO: normal acquire/release leaves no pending adjustment. */
    struct sembuf operation = { 0, 1, SEM_UNDO };
    while (semop(ipc->semid, &operation, 1) == -1) {
        if (errno == EINTR) continue;
        perror("semop release");
        caught_signal = SIGTERM;
        if (getpid() != ipc->owner) (void)kill(ipc->owner, SIGTERM);
        break;
    }
}

void ipc_detach(Ipc *ipc)
{
    if (ipc->shared != NULL) {
        if (shmdt(ipc->shared) == -1) perror("shmdt");
        ipc->shared = NULL;
    }
    if (ipc->output_fd >= 0) { (void)close(ipc->output_fd); ipc->output_fd = -1; }
}

int ipc_cleanup(Ipc *ipc)
{
    int failed = 0;
    if (getpid() != ipc->owner) { errno = EPERM; return -1; }
    ipc_detach(ipc);
    if (ipc->msgid >= 0 && msgctl(ipc->msgid, IPC_RMID, NULL) == -1 && errno != EIDRM && errno != EINVAL)
        { perror("msgctl IPC_RMID"); failed = -1; }
    if (ipc->shmid >= 0 && shmctl(ipc->shmid, IPC_RMID, NULL) == -1 && errno != EIDRM && errno != EINVAL)
        { perror("shmctl IPC_RMID"); failed = -1; }
    if (ipc->semid >= 0 && semctl(ipc->semid, 0, IPC_RMID) == -1 && errno != EIDRM && errno != EINVAL)
        { perror("semctl IPC_RMID"); failed = -1; }
    ipc->msgid = ipc->shmid = ipc->semid = -1;
    return failed;
}

double elapsed_locked(const Shared *shared)
{
    return shared->running ? monotonic_now() - shared->start : shared->stopped_at;
}

void event_locked(Ipc *ipc, const char *role, uint64_t ticket, const char *format, ...)
{
    Shared *shared = ipc->shared;
    Event *event = &shared->events[shared->event_next];
    char message[112], line[256];
    va_list arguments;
    va_start(arguments, format);
    (void)vsnprintf(message, sizeof(message), format, arguments);
    va_end(arguments);
    event->elapsed = elapsed_locked(shared);
    (void)snprintf(event->text, sizeof(event->text), "%s ticket=%" PRIu64 " %s", role, ticket, message);
    shared->event_next = (shared->event_next + 1) % EVENT_SIZE;
    if (shared->event_count < EVENT_SIZE) ++shared->event_count;
    int n = snprintf(line, sizeof(line), "t=%.3f %s\n", event->elapsed, event->text);
    if (n > 0 && (size_t)n < sizeof(line)) (void)write_all(STDOUT_FILENO, line, (size_t)n);
}

void finish_family_locked(Ipc *ipc, int slot, FamilyState state)
{
    Shared *shared = ipc->shared;
    Family *family = &shared->families[slot];
    family->state = state;
    family->departed = elapsed_locked(shared);
    shared->history[shared->history_next] = *family;
    shared->history_next = (shared->history_next + 1) % HISTORY_SIZE;
    if (shared->history_count < HISTORY_SIZE) ++shared->history_count;
    event_locked(ipc, "departure", family->ticket, "%s saved=%d/%d counter=%d",
                 family_state_name(state), family->saved_count, family->baby_count,
                 family->counter < 0 ? 0 : family->counter + 1);
    if (state == COMPLETED) ++shared->completed;
    else if (state == REJECTED) ++shared->rejected;
    else if (state == STOPPED) ++shared->interrupted;
    /* Preserve interrupted slots for final GUI inspection. No reuse occurs after stop. */
    if (state != STOPPED) memset(family, 0, sizeof(*family));
    /* For reused terminal slots, stale queued references still carry the old ticket. */
}

void stop_locked(Ipc *ipc, StopReason reason, const char *detail)
{
    Shared *shared = ipc->shared;
    if (!shared->running) return; /* first stop wins */
    shared->stopped_at = monotonic_now() - shared->start;
    shared->running = false;
    shared->reason = reason;
    (void)snprintf(shared->stop_detail, sizeof(shared->stop_detail), "%s", detail);
    for (int i = 0; i < FAMILY_SLOTS; ++i) {
        if (shared->families[i].state == WAITING) {
            --shared->waiting;
            finish_family_locked(ipc, i, STOPPED);
        } else if (shared->families[i].state == IN_SERVICE) finish_family_locked(ipc, i, STOPPED);
    }
    for (int i = 0; i < MAX_COUNTERS; ++i) shared->counters[i].state = COUNTER_STOPPED;
    event_locked(ipc, "supervisor", 0, "STOP %s: %.65s", stop_reason_name(reason), detail);
}

void check_limits_locked(Ipc *ipc, const Config *cfg)
{
    Shared *shared = ipc->shared;
    if (!shared->running) return;
    if (monotonic_now() - shared->start >= (double)cfg->max_runtime)
        stop_locked(ipc, RUNTIME_LIMIT, "elapsed seconds reached MAX_RUNTIME_SEC");
    else if (shared->registered >= (uint64_t)cfg->registered_limit)
        stop_locked(ipc, REGISTERED_LIMIT, "saved babies reached REGISTERED_BABIES_THRESHOLD");
    else if (shared->unhappy >= (uint64_t)cfg->unhappy_limit)
        stop_locked(ipc, UNHAPPY_LIMIT, "unhappy families reached UNHAPPY_FAMILIES_THRESHOLD");
    else for (int i = 0; i < cfg->num_counters; ++i) {
        if (shared->counters[i].registered >= (uint64_t)cfg->counter_limit) {
            char detail[96];
            (void)snprintf(detail, sizeof(detail), "counter %d reached COUNTER_REGISTERED_BABIES_THRESHOLD", i + 1);
            stop_locked(ipc, COUNTER_LIMIT, detail);
            break;
        }
    }
}

void expire_family_locked(Ipc *ipc, const Config *cfg, int slot, double elapsed)
{
    Shared *shared = ipc->shared;
    Family *family = &shared->families[slot];
    if (shared->running && family->state == WAITING && elapsed - family->arrived > cfg->max_wait) {
        --shared->waiting;
        ++shared->unhappy;
        finish_family_locked(ipc, slot, LEFT_UNHAPPY);
        check_limits_locked(ipc, cfg);
    }
}

int claim_family_locked(Ipc *ipc, const Config *cfg, const JobRef *ref, int counter)
{
    Shared *shared = ipc->shared;
    check_limits_locked(ipc, cfg);
    if (!shared->running || ref->slot >= FAMILY_SLOTS || ref->ticket == 0) return 0;
    Family *family = &shared->families[ref->slot];
    if (family->ticket != ref->ticket || family->state != WAITING) return 0;
    double elapsed = monotonic_now() - shared->start;
    expire_family_locked(ipc, cfg, (int)ref->slot, elapsed);
    if (!shared->running || family->state != WAITING || family->ticket != ref->ticket) return 0;
    family->state = IN_SERVICE;
    family->counter = counter;
    family->service_started = elapsed;
    --shared->waiting;
    Counter *worker = &shared->counters[counter];
    worker->state = PROCESSING;
    worker->ticket = family->ticket;
    worker->saved_count = 0;
    worker->baby_count = family->baby_count;
    char role[24];
    (void)snprintf(role, sizeof(role), "counter%d", counter + 1);
    event_locked(ipc, role, family->ticket, "START babies=%d wait=%.3f", family->baby_count, elapsed - family->arrived);
    return 1;
}

int ipc_snapshot(Ipc *ipc, Shared *snapshot)
{
    if (ipc_lock(ipc) == -1) return -1;
    memcpy(snapshot, ipc->shared, sizeof(*snapshot));
    ipc_unlock(ipc);
    return 0;
}

int request_stop(Ipc *ipc, StopReason reason, const char *detail, bool close_gui)
{
    if (ipc_lock(ipc) == -1) return -1;
    stop_locked(ipc, reason, detail);
    if (close_gui) ipc->shared->close_gui = true;
    ipc_unlock(ipc);
    return 0;
}

int responsive_delay(Ipc *ipc, const Config *cfg, int seconds)
{
    double until = monotonic_now() + (double)seconds;
    for (;;) {
        if (ipc_lock(ipc) == -1) return -1;
        if (caught_signal) stop_locked(ipc, USER_SIGNAL, "termination signal received");
        check_limits_locked(ipc, cfg);
        bool running = ipc->shared->running;
        ipc_unlock(ipc);
        if (!running) return 0;
        double remaining = until - monotonic_now();
        if (remaining <= 0) return 1;
        int ms = remaining * 1000.0 < POLL_MS ? (int)(remaining * 1000.0) + 1 : POLL_MS;
        pause_ms(ms);
    }
}
