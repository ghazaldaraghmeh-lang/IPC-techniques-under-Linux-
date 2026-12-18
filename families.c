#include "common.h"
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/msg.h>

static char *trim(char *text)
{
    while (isspace((unsigned char)*text)) ++text;
    size_t size = strlen(text);
    while (size && isspace((unsigned char)text[size-1])) text[--size] = '\0';
    return text;
}

/* Fixed storage also rejects NUL bytes; malformed input cannot grow a getline buffer. */
int read_text_line(FILE *file, char *line, size_t capacity)
{
    size_t used = 0;
    int c;
    while ((c = fgetc(file)) != EOF) {
        if (c == '\n') { line[used] = '\0'; return 1; }
        if (c == 0 || used + 1 >= capacity) return -1;
        line[used++] = (char)c;
    }
    line[used] = '\0';
    return used ? 1 : 0;
}

static int add_entry(char *array, int *count, int capacity, size_t width,
                     const char *entry, char *error, size_t size)
{
    if (!valid_label(entry, width)) {
        (void)snprintf(error, size, "entry must be 1..%zu printable ASCII characters, include a letter, and contain no |/#/tab", width - 1);
        return -1;
    }
    for (int i = 0; i < *count; ++i) {
        if (strcmp(array + (size_t)i * width, entry) == 0) {
            (void)snprintf(error, size, "duplicate entry: %.65s", entry);
            return -1;
        }
    }
    if (*count == capacity) {
        (void)snprintf(error, size, "dataset exceeds supported maximum of %d entries in this group", capacity);
        return -1;
    }
    (void)snprintf(array + (size_t)*count * width, width, "%s", entry);
    ++*count;
    return 0;
}

static int load_file(const char *path, Datasets *data, int kind, char *error, size_t size)
{
    FILE *file = fopen(path, "r");
    char line[513], detail[ERROR_LEN];
    int number = 0, result = 0;
    if (file == NULL) { (void)snprintf(error, size, "%.110s: %s", path, strerror(errno)); return -1; }
    int read_result;
    while ((read_result = read_text_line(file, line, sizeof(line))) != 0) {
        ++number;
        if (read_result < 0) {
            (void)snprintf(detail, sizeof(detail), "line too long or embedded NUL");
            result = -1;
        } else {
            char *entry = trim(line);
            if (*entry == '\0' || *entry == '#') continue;
            if (kind == 0) {
                if ((entry[0] != 'M' && entry[0] != 'F') || entry[1] != '|') {
                    (void)snprintf(detail, sizeof(detail), "expected M|First name or F|First name");
                    result = -1;
                } else if (entry[0] == 'M') {
                    result = add_entry((char *)data->male, &data->male_count, MAX_NAMES,
                                       NAME_LEN, entry + 2, detail, sizeof(detail));
                } else {
                    result = add_entry((char *)data->female, &data->female_count, MAX_NAMES,
                                       NAME_LEN, entry + 2, detail, sizeof(detail));
                }
            } else if (kind == 1) {
                result = add_entry((char *)data->last, &data->last_count, MAX_NAMES,
                                   NAME_LEN, entry, detail, sizeof(detail));
            } else {
                result = add_entry((char *)data->hospital, &data->hospital_count, MAX_HOSPITALS,
                                   HOSPITAL_LEN, entry, detail, sizeof(detail));
            }
        }
        if (result == -1) {
            (void)snprintf(error, size, "%.75s:%d: %.95s", path, number, detail);
            break;
        }
    }
    if (ferror(file)) { (void)snprintf(error, size, "read failed: %.120s", path); result = -1; }
    if (fclose(file) != 0) { (void)snprintf(error, size, "close failed: %.120s", path); result = -1; }
    return result;
}

int datasets_load(const Config *cfg, Datasets *data, char *error, size_t size)
{
    memset(data, 0, sizeof(*data));
    if (load_file(cfg->first_names, data, 0, error, size) == -1 ||
        load_file(cfg->last_names, data, 1, error, size) == -1 ||
        load_file(cfg->hospitals, data, 2, error, size) == -1) return -1;
    if (data->male_count < 100 || data->female_count < 100 ||
        data->last_count < 100 || data->hospital_count < 20) {
        (void)snprintf(error, size, "dataset minimums: need M>=100 F>=100 last>=100 hospitals>=20; got %d/%d/%d/%d",
                       data->male_count, data->female_count, data->last_count, data->hospital_count);
        return -1;
    }
    return 0;
}

void generate_family(Family *family, const Config *cfg, const Datasets *data)
{
    memset(family, 0, sizeof(*family));
    family->counter = -1;
    family->baby_count = random_inclusive(cfg->babies_min, cfg->babies_max);
    family->father_id = (uint32_t)random_inclusive(100000000, 999999999);
    do { family->mother_id = (uint32_t)random_inclusive(100000000, 999999999); }
    while (family->mother_id == family->father_id);
    (void)snprintf(family->last_name, sizeof(family->last_name), "%s", data->last[random_inclusive(0, data->last_count - 1)]);
    (void)snprintf(family->hospital, sizeof(family->hospital), "%s", data->hospital[random_inclusive(0, data->hospital_count - 1)]);
    BirthDate date;
    date.year = random_inclusive(2026, 2030);
    date.month = random_inclusive(1, 12);
    date.day = random_inclusive(1, days_in_month(date.year, date.month));
    for (int i = 0; i < family->baby_count; ++i) {
        Baby *baby = &family->babies[i];
        baby->gender = random_inclusive(0, 1) ? 'F' : 'M';
        bool duplicate;
        do {
            const char *name = baby->gender == 'M'
                ? data->male[random_inclusive(0, data->male_count - 1)]
                : data->female[random_inclusive(0, data->female_count - 1)];
            (void)snprintf(baby->first_name, sizeof(baby->first_name), "%s", name);
            duplicate = false;
            for (int j = 0; j < i; ++j)
                if (strcmp(baby->first_name, family->babies[j].first_name) == 0) duplicate = true;
        } while (duplicate);
        baby->date = date;
        baby->time.hour = random_inclusive(0, 23);
        baby->time.minute = random_inclusive(0, 59);
        baby->time.second = random_inclusive(0, 59);
    }
}

static int enqueue_locked(Ipc *ipc, const JobRef *ref)
{
    Job job = { .mtype = 1, .ref = *ref };
    while (msgsnd(ipc->msgid, &job, sizeof(job.ref), IPC_NOWAIT) == -1) {
        if (errno == EINTR) continue;
        if (errno == EAGAIN) return 0;
        char detail[ERROR_LEN];
        (void)snprintf(detail, sizeof(detail), "msgsnd: %s", strerror(errno));
        fprintf(stderr, "%s\n", detail);
        stop_locked(ipc, IPC_FAILURE, detail);
        return -1;
    }
    return 1;
}

int parents_run(Ipc *ipc, const Config *cfg, const Datasets *data)
{
    seed_process(ipc->shared->base_seed, 1);
    double next_arrival = monotonic_now() - ipc->shared->start + random_inclusive(cfg->arrival_min, cfg->arrival_max);
    JobRef pending = {0};
    bool storage_warning = false;
    for (;;) {
        if (ipc_lock(ipc) == -1) return 1;
        Shared *shared = ipc->shared;
        if (caught_signal) stop_locked(ipc, USER_SIGNAL, "arrival process received termination signal");
        check_limits_locked(ipc, cfg);
        double elapsed = elapsed_locked(shared);
        for (int i = 0; i < FAMILY_SLOTS && shared->running; ++i)
            expire_family_locked(ipc, cfg, i, elapsed);
        if (!shared->running) { ipc_unlock(ipc); break; }

        /* Keep at most one arrived family pending a full queue; still scan timeouts. */
        if (pending.ticket != 0) {
            Family *family = &shared->families[pending.slot];
            if (family->ticket != pending.ticket || family->state != WAITING) pending.ticket = 0;
            else if (enqueue_locked(ipc, &pending) != 0) pending.ticket = 0;
        }
        bool generated = false;
        if (shared->running && pending.ticket == 0 && elapsed >= next_arrival) {
            int slot = -1;
            for (int i = 0; i < FAMILY_SLOTS; ++i)
                if (shared->families[i].state == EMPTY) { slot = i; break; }
            if (slot < 0) {
                if (!storage_warning) {
                    ++shared->storage_pauses;
                    event_locked(ipc, "arrival", 0, "CAPACITY: admissions paused; timeout monitoring continues");
                    storage_warning = true;
                }
            } else {
                Family *family = &shared->families[slot];
                generate_family(family, cfg, data);
                family->ticket = shared->next_ticket++;
                family->state = WAITING;
                family->arrived = monotonic_now() - shared->start;
                ++shared->arrived;
                ++shared->waiting;
                event_locked(ipc, "arrival", family->ticket, "WAITING babies=%d", family->baby_count);
                JobRef ref = { .ticket = family->ticket, .slot = (uint32_t)slot, .reserved = 0 };
                int sent = enqueue_locked(ipc, &ref);
                if (sent == 0) {
                    pending = ref;
                    ++shared->queue_pauses;
                    event_locked(ipc, "arrival", family->ticket, "QUEUE_FULL: pending delivery; timeout remains active");
                }
                next_arrival = family->arrived + random_inclusive(cfg->arrival_min, cfg->arrival_max);
                generated = true;
                storage_warning = false;
            }
        }
        bool running = shared->running;
        ipc_unlock(ipc);
        if (!running) break;
        /* A zero delay can produce immediately; sleep whenever no useful work is due. */
        if (!generated || cfg->arrival_max != 0) pause_ms(POLL_MS);
    }
    return 0;
}
