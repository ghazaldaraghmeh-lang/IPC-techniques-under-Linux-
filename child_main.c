/*
 * Entry point shared by the three programs that civil_status starts with fork()+exec():
 *   counter  (-DROLE_COUNTER)  one registration counter / employee
 *   families (-DROLE_FAMILIES) the process that generates arriving families
 *   gui      (-DROLE_GUI)      the OpenGL office window
 *
 * Usage (called by civil_status, not by hand):
 *   <prog> CONFIG MSGID SHMID SEMID OUTPUT_FD OWNER_PID DEBUG INDEX
 */
#include "common.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/prctl.h>
#include <sys/shm.h>
#include <unistd.h>

static int parse_int(const char *text, long min, long max, long *out)
{
    char *end;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno || end == text || *end || value < min || value > max) return -1;
    *out = value;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 9) {
        fprintf(stderr, "%s is started by civil_status (fork+exec); do not run it directly.\n", argv[0]);
        return 2;
    }
    long msgid, shmid, semid, fd, owner, debug, index;
    if (parse_int(argv[2], 0, INT32_MAX, &msgid) || parse_int(argv[3], 0, INT32_MAX, &shmid) ||
        parse_int(argv[4], 0, INT32_MAX, &semid) || parse_int(argv[5], -1, INT32_MAX, &fd) ||
        parse_int(argv[6], 1, INT32_MAX, &owner) || parse_int(argv[7], 0, 1, &debug) ||
        parse_int(argv[8], 0, MAX_COUNTERS, &index)) {
        fprintf(stderr, "%s: bad arguments\n", argv[0]);
        return 2;
    }
    /* exec reset the signal handlers to default: install them again before doing anything. */
    if (install_signal_handlers() == -1) { perror("sigaction"); return 1; }

    /* Name shown by ps/top (comm): counter1, counter2, ... instead of plain "counter". */
    {
        char name[32]; /* kernel keeps the first 15 chars */
#if defined(ROLE_COUNTER)
        (void)snprintf(name, sizeof(name), "counter%d", (int)index + 1);
#elif defined(ROLE_FAMILIES)
        (void)snprintf(name, sizeof(name), "families");
#else
        (void)snprintf(name, sizeof(name), "gui");
#endif
        (void)prctl(PR_SET_NAME, name, 0, 0, 0);
    }

    Ipc ipc = { .msgid = (int)msgid, .shmid = (int)shmid, .semid = (int)semid,
                .output_fd = (int)fd, .owner = (pid_t)owner, .debug = debug != 0, .shared = NULL };
    /* The attachment did not survive exec: attach to the existing segment again. */
    ipc.shared = shmat(ipc.shmid, NULL, 0);
    if (ipc.shared == (void *)-1) { ipc.shared = NULL; perror("shmat"); return 1; }

    Config cfg;
    char error[ERROR_LEN];
    if (config_load(argv[1], &cfg, error, sizeof(error)) == -1) {
        fprintf(stderr, "%s: %s\n", argv[0], error);
        ipc_detach(&ipc);
        return 2;
    }
    int result;
#if defined(ROLE_GUI)
    (void)index;
    result = gui_run(&ipc, &cfg);
#else
    Datasets *data = calloc(1, sizeof(*data));
    if (!data) { perror("calloc datasets"); ipc_detach(&ipc); return 1; }
    if (datasets_load(&cfg, data, error, sizeof(error)) == -1) {
        fprintf(stderr, "%s: %s\n", argv[0], error);
        free(data); ipc_detach(&ipc);
        return 2;
    }
#if defined(ROLE_COUNTER)
    result = counter_run(&ipc, &cfg, data, (int)index);
#elif defined(ROLE_FAMILIES)
    (void)index;
    result = parents_run(&ipc, &cfg, data);
#else
#error "define ROLE_COUNTER, ROLE_FAMILIES or ROLE_GUI"
#endif
    free(data);
#endif
    ipc_detach(&ipc);
    return result ? EXIT_FAILURE : EXIT_SUCCESS;
}
