#include "common.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/msg.h>
#include <unistd.h>

static bool listed(const char *array, int count, size_t width, const char *value)
{
    for (int i = 0; i < count; ++i)
        if (strcmp(array + (size_t)i * width, value) == 0) return true;
    return false;
}

int validate_family(const Family *family, const Config *cfg,
                    const Datasets *data, char *error, size_t size)
{
    const char *problem = NULL;
    if (family->ticket == 0 || family->baby_count < cfg->babies_min ||
        family->baby_count > cfg->babies_max || family->baby_count > MAX_BABIES)
        problem = "invalid ticket or family size";
    else if (family->father_id < 100000000 || family->father_id > 999999999 ||
             family->mother_id < 100000000 || family->mother_id > 999999999 ||
             family->father_id == family->mother_id) problem = "parent IDs must be distinct nine-digit numbers";
    else if (!valid_label(family->last_name, NAME_LEN) ||
             !listed((const char *)data->last, data->last_count, NAME_LEN, family->last_name))
        problem = "surname is missing or absent from dataset";
    else if (!valid_label(family->hospital, HOSPITAL_LEN) ||
             !listed((const char *)data->hospital, data->hospital_count, HOSPITAL_LEN, family->hospital))
        problem = "hospital is missing or absent from dataset";
    if (problem) { (void)snprintf(error, size, "%s", problem); return -1; }
    for (int i = 0; i < family->baby_count; ++i) {
        const Baby *baby = &family->babies[i];
        if (baby->gender != 'M' && baby->gender != 'F') problem = "gender must be M or F";
        else if (!valid_label(baby->first_name, NAME_LEN) ||
                 !(baby->gender == 'M'
                   ? listed((const char *)data->male, data->male_count, NAME_LEN, baby->first_name)
                   : listed((const char *)data->female, data->female_count, NAME_LEN, baby->first_name)))
            problem = "first name must match gender dataset";
        else if (baby->date.year < 2026 || baby->date.year > 2030 ||
                 baby->date.month < 1 || baby->date.month > 12 || baby->date.day < 1 ||
                 baby->date.day > days_in_month(baby->date.year, baby->date.month))
            problem = "invalid calendar date (years 2026..2030; day starts at 1)";
        else if (baby->time.hour < 0 || baby->time.hour > 23 ||
                 baby->time.minute < 0 || baby->time.minute > 59 ||
                 baby->time.second < 0 || baby->time.second > 59) problem = "invalid birth time";
        else if (baby->saved || baby->registration != 0) problem = "new request contains an existing registration";
        else if (baby->date.year != family->babies[0].date.year ||
                 baby->date.month != family->babies[0].date.month ||
                 baby->date.day != family->babies[0].date.day) problem = "siblings must share a birth date";
        if (problem) { (void)snprintf(error, size, "baby %d: %s", i + 1, problem); return -1; }
    }
    return 0;
}

/* Caller holds the mutex across append + ID/statistics update. */
static int save_baby_locked(Ipc *ipc, const Config *cfg, int slot, int baby_index, int counter)
{
    Shared *shared = ipc->shared;
    check_limits_locked(ipc, cfg);
    if (!shared->running) return 0;
    Family *family = &shared->families[slot];
    Baby *baby = &family->babies[baby_index];
    uint64_t registration = shared->next_registration;
    char line[1536], role[24];
    const char *gender = baby->gender == 'M' ? "Male" : baby->gender == 'F' ? "Female" : "Unknown";
    /* Written straight into the final newly_born.txt while the simulation runs. */
    int length = snprintf(line, sizeof(line),
        "------------------------------------------------------------\n"
        " REGISTRATION #%" PRIu64 "\n"
        "------------------------------------------------------------\n"
        " Family Ticket       : %" PRIu64 "\n"
        " Assigned Counter    : %d\n"
        " Baby                : %d of %d\n"
        " Full Name           : %s %s\n"
        " Gender              : %s (%c)\n"
        " Date of Birth       : %04d-%02d-%02d\n"
        " Time of Birth       : %02d:%02d:%02d\n"
        " Father's National ID: %09" PRIu32 "\n"
        " Mother's National ID: %09" PRIu32 "\n"
        " Hospital            : %s\n\n",
        registration, family->ticket, counter + 1, baby_index + 1, family->baby_count,
        baby->first_name, family->last_name, gender, baby->gender,
        baby->date.year, baby->date.month, baby->date.day,
        baby->time.hour, baby->time.minute, baby->time.second,
        family->father_id, family->mother_id, family->hospital);
    off_t previous_end = lseek(ipc->output_fd, 0, SEEK_END);
    if (length < 0 || (size_t)length >= sizeof(line) || previous_end < 0 ||
        write_all(ipc->output_fd, line, (size_t)length) == -1) {
        int saved_errno = errno;
        if (previous_end >= 0 && ftruncate(ipc->output_fd, previous_end) == -1)
            perror("could not remove incomplete last record");
        char detail[ERROR_LEN];
        (void)snprintf(detail, sizeof(detail), "registration append failed: %s", strerror(saved_errno));
        fprintf(stderr, "counter %d ticket=%" PRIu64 ": %s\n", counter + 1, family->ticket, detail);
        stop_locked(ipc, IO_FAILURE, detail);
        return -1;
    }
    /* A saved record is the commit point. No other counter can observe half an update. */
    baby->registration = registration;
    baby->saved = true;
    ++shared->next_registration;
    ++shared->registered;
    ++family->saved_count;
    ++shared->counters[counter].registered;
    shared->counters[counter].saved_count = family->saved_count;
    (void)snprintf(role, sizeof(role), "counter%d", counter + 1);
    event_locked(ipc, role, family->ticket, "SAVED reg=%" PRIu64 " baby=%d/%d", registration, baby_index + 1, family->baby_count);
    if (family->saved_count == family->baby_count) {
        finish_family_locked(ipc, slot, COMPLETED);
        shared->counters[counter].state = RESTING;
        event_locked(ipc, role, shared->counters[counter].ticket, "RESTING");
    }
    check_limits_locked(ipc, cfg); /* stop at the configured limit, after each committed baby */
    return shared->running ? 1 : 0;
}

int counter_run(Ipc *ipc, const Config *cfg, const Datasets *data, int index)
{
    seed_process(ipc->shared->base_seed, (uint32_t)index + 2);
    char role[24];
    (void)snprintf(role, sizeof(role), "counter%d", index + 1);
    if (ipc_lock(ipc) == -1) return 1;
    ipc->shared->counters[index].pid = getpid();
    ipc_unlock(ipc);
    for (;;) {
        if (ipc_lock(ipc) == -1) return 1;
        if (caught_signal) stop_locked(ipc, USER_SIGNAL, "counter received termination signal");
        check_limits_locked(ipc, cfg);
        bool running = ipc->shared->running;
        if (running) {
            Counter *counter = &ipc->shared->counters[index];
            counter->state = AVAILABLE;
            counter->ticket = 0;
            counter->saved_count = counter->baby_count = 0;
        }
        ipc_unlock(ipc);
        if (!running) break;
        Job job;
        ssize_t received = msgrcv(ipc->msgid, &job, sizeof(job.ref), 1, 0);
        if (received == -1) {
            if (errno == EINTR) continue;
            char detail[ERROR_LEN];
            (void)snprintf(detail, sizeof(detail), "msgrcv: %s", strerror(errno));
            fprintf(stderr, "%s: %s\n", role, detail);
            (void)request_stop(ipc, IPC_FAILURE, detail, true);
            return 1;
        }
        if (ipc_lock(ipc) == -1) return 1;
        if (received != (ssize_t)sizeof(job.ref)) {
            stop_locked(ipc, IPC_FAILURE, "malformed queue message size");
            ipc_unlock(ipc);
            return 1;
        }
        if (!claim_family_locked(ipc, cfg, &job.ref, index)) { ipc_unlock(ipc); continue; }
        int slot = (int)job.ref.slot;
        Family request = ipc->shared->families[slot];
        char error[ERROR_LEN];
        bool valid = validate_family(&request, cfg, data, error, sizeof(error)) == 0;
        if (!valid) {
            event_locked(ipc, role, request.ticket, "REJECTED: %.80s", error);
            finish_family_locked(ipc, slot, REJECTED);
            ipc->shared->counters[index].state = RESTING;
        }
        ipc_unlock(ipc);
        if (valid) {
            for (int i = 0; i < request.baby_count; ++i) {
                int delay = responsive_delay(ipc, cfg, random_inclusive(cfg->processing_min, cfg->processing_max));
                if (delay < 0) return 1;
                if (delay == 0) break;
                if (ipc_lock(ipc) == -1) return 1;
                if (caught_signal) stop_locked(ipc, USER_SIGNAL, "counter received termination signal");
                int saved = save_baby_locked(ipc, cfg, slot, i, index);
                ipc_unlock(ipc);
                if (saved < 0) return 1;
                if (saved == 0) break;
            }
        }
        int rested = responsive_delay(ipc, cfg, random_inclusive(cfg->rest_min, cfg->rest_max));
        if (rested < 0) return 1;
        if (rested == 0) break;
    }
    return 0;
}
