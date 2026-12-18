#ifndef CIVIL_STATUS_COMMON_H
#define CIVIL_STATUS_COMMON_H

#define _POSIX_C_SOURCE 200809L
#include <stdbool.h>
#include <stdint.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/types.h>

/* Deliberate resource limits, checked before forking. Not customer settings. */
#define MAX_COUNTERS 12
#define MAX_BABIES 8
#define FAMILY_SLOTS 128
#define HISTORY_SIZE 32
#define EVENT_SIZE 16
#define MAX_NAMES 512
#define MAX_HOSPITALS 128
#define NAME_LEN 48
#define HOSPITAL_LEN 80
#define PATH_LEN 1024
#define ERROR_LEN 192
#define POLL_MS 20

typedef struct {
    int num_counters, arrival_min, arrival_max, babies_min, babies_max;
    int max_wait, rest_min, rest_max, max_runtime;
    int registered_limit, unhappy_limit, counter_limit;
    int processing_min, processing_max, gui_refresh_ms;
    uint32_t seed;
    char first_names[PATH_LEN], last_names[PATH_LEN];
    char hospitals[PATH_LEN], output[PATH_LEN], source[PATH_LEN];
} Config;

typedef struct {
    char male[MAX_NAMES][NAME_LEN], female[MAX_NAMES][NAME_LEN];
    char last[MAX_NAMES][NAME_LEN], hospital[MAX_HOSPITALS][HOSPITAL_LEN];
    int male_count, female_count, last_count, hospital_count;
} Datasets;

typedef struct { int year, month, day; } BirthDate;
typedef struct { int hour, minute, second; } BirthTime;
typedef struct {
    char first_name[NAME_LEN];
    char gender;
    BirthDate date;
    BirthTime time;
    uint64_t registration;
    bool saved;
} Baby;

typedef enum {
    EMPTY, WAITING, IN_SERVICE, COMPLETED, LEFT_UNHAPPY, REJECTED, STOPPED
} FamilyState;
typedef enum { AVAILABLE, PROCESSING, RESTING, COUNTER_STOPPED } CounterState;
typedef enum {
    NO_STOP, RUNTIME_LIMIT, REGISTERED_LIMIT, UNHAPPY_LIMIT, COUNTER_LIMIT,
    USER_SIGNAL, GUI_CLOSED, IO_FAILURE, IPC_FAILURE, CHILD_FAILURE, STARTUP_FAILURE
} StopReason;

/* No pointers in shared models. Shared family fields cannot disagree across siblings. */
typedef struct {
    uint64_t ticket;
    FamilyState state;
    int baby_count, saved_count, counter; /* counter is zero-based; -1 = unassigned */
    double arrived, service_started, departed;
    uint32_t father_id, mother_id;
    char last_name[NAME_LEN], hospital[HOSPITAL_LEN];
    Baby babies[MAX_BABIES];
} Family;
typedef struct {
    pid_t pid;
    CounterState state;
    uint64_t ticket, registered;
    int saved_count, baby_count;
} Counter;
typedef struct { double elapsed; char text[160]; } Event;

typedef struct {
    bool running, gui_ready, gui_closed, close_gui, workers_done;
    StopReason reason;
    char stop_detail[ERROR_LEN];
    double start, stopped_at;
    uint32_t base_seed;
    int waiting;
    uint64_t arrived, registered, unhappy, completed, rejected, interrupted;
    uint64_t next_ticket, next_registration;
    uint64_t storage_pauses, queue_pauses;
    Counter counters[MAX_COUNTERS];
    Family families[FAMILY_SLOTS];
    Family history[HISTORY_SIZE];
    int history_next, history_count;
    Event events[EVENT_SIZE];
    int event_next, event_count;
} Shared;

typedef struct { uint64_t ticket; uint32_t slot, reserved; } JobRef;
typedef struct { long mtype; JobRef ref; } Job;
/* msgsz is sizeof(JobRef), NEVER sizeof(Job): mtype is excluded. */
_Static_assert(offsetof(Job, ref) == sizeof(long), "message body must follow mtype without padding");

typedef struct {
    int msgid, shmid, semid, output_fd;
    pid_t owner;
    bool debug;
    Shared *shared; /* process-local attachment pointer; never sent in a message */
} Ipc;

extern volatile sig_atomic_t caught_signal; /* defined once in ipc.c */
int install_signal_handlers(void);
double monotonic_now(void);
void pause_ms(int ms);
void seed_process(uint32_t base, uint32_t stream);
int random_inclusive(int min, int max);
int days_in_month(int year, int month);
bool valid_label(const char *text, size_t capacity);
int read_text_line(FILE *file, char *line, size_t capacity);
const char *family_state_name(FamilyState state);
const char *counter_state_name(CounterState state);
const char *stop_reason_name(StopReason reason);

int config_load(const char *filename, Config *cfg, char *error, size_t size);
int datasets_load(const Config *cfg, Datasets *data, char *error, size_t size);
void generate_family(Family *family, const Config *cfg, const Datasets *data);
int validate_family(const Family *family, const Config *cfg,
                    const Datasets *data, char *error, size_t size);
int parents_run(Ipc *ipc, const Config *cfg, const Datasets *data);
int counter_run(Ipc *ipc, const Config *cfg, const Datasets *data, int index);
int gui_run(Ipc *ipc, const Config *cfg);

int output_prepare(Ipc *ipc, const Config *cfg, char *error, size_t size);
int write_all(int fd, const char *buffer, size_t size);
int ipc_create(Ipc *ipc, const Config *cfg, uint32_t seed);
void ipc_detach(Ipc *ipc);
int ipc_cleanup(Ipc *ipc); /* owner only; call after reaping children */
int ipc_lock(Ipc *ipc);
void ipc_unlock(Ipc *ipc);
int ipc_snapshot(Ipc *ipc, Shared *snapshot);
int request_stop(Ipc *ipc, StopReason reason, const char *detail, bool close_gui);
int responsive_delay(Ipc *ipc, const Config *cfg, int seconds);

/* All *_locked calls require the one shared semaphore. They do not acquire it. */
double elapsed_locked(const Shared *shared);
void event_locked(Ipc *ipc, const char *role, uint64_t ticket, const char *format, ...);
void finish_family_locked(Ipc *ipc, int slot, FamilyState state);
void stop_locked(Ipc *ipc, StopReason reason, const char *detail);
void check_limits_locked(Ipc *ipc, const Config *cfg);
void expire_family_locked(Ipc *ipc, const Config *cfg, int slot, double elapsed);
int claim_family_locked(Ipc *ipc, const Config *cfg, const JobRef *ref, int counter);

#endif
