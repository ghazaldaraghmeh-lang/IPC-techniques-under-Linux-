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

typedef enum { NUMBER, SEED, PATH } SettingKind;
typedef struct {
    const char *name;
    size_t offset;
    SettingKind kind;
    unsigned long long min, max;
} Setting;
#define NUM(key, field, low, high) { key, offsetof(Config, field), NUMBER, low, high }
#define FILE_KEY(key, field) { key, offsetof(Config, field), PATH, 0, 0 }
static const Setting settings[] = {
    NUM("NUM_COUNTERS", num_counters, 1, MAX_COUNTERS),
    NUM("ARRIVAL_INTERVAL_MIN_SEC", arrival_min, 0, 86400),
    NUM("ARRIVAL_INTERVAL_MAX_SEC", arrival_max, 0, 86400),
    NUM("BABIES_PER_FAMILY_MIN", babies_min, 1, MAX_BABIES),
    NUM("BABIES_PER_FAMILY_MAX", babies_max, 1, MAX_BABIES),
    NUM("MAX_WAIT_BEFORE_SERVICE_SEC", max_wait, 0, 86400),
    NUM("EMPLOYEE_REST_MIN_SEC", rest_min, 0, 86400),
    NUM("EMPLOYEE_REST_MAX_SEC", rest_max, 0, 86400),
    NUM("MAX_RUNTIME_SEC", max_runtime, 0, 86400),
    NUM("REGISTERED_BABIES_THRESHOLD", registered_limit, 0, 1000000000),
    NUM("UNHAPPY_FAMILIES_THRESHOLD", unhappy_limit, 0, 1000000000),
    NUM("COUNTER_REGISTERED_BABIES_THRESHOLD", counter_limit, 0, 1000000000),
    NUM("PROCESSING_PER_BABY_MIN_SEC", processing_min, 0, 86400),
    NUM("PROCESSING_PER_BABY_MAX_SEC", processing_max, 0, 86400),
    FILE_KEY("FIRST_NAMES_FILE", first_names),
    FILE_KEY("LAST_NAMES_FILE", last_names),
    FILE_KEY("HOSPITALS_FILE", hospitals),
    FILE_KEY("REGISTRATION_OUTPUT_FILE", output),
    { "RANDOM_SEED", offsetof(Config, seed), SEED, 0, UINT32_MAX },
    NUM("GUI_REFRESH_MS", gui_refresh_ms, 16, 2000)
};
#define SETTING_COUNT (sizeof(settings) / sizeof(settings[0]))

static char *trim(char *text)
{
    while (isspace((unsigned char)*text)) ++text;
    size_t size = strlen(text);
    while (size && isspace((unsigned char)text[size-1])) text[--size] = '\0';
    return text;
}

int config_load(const char *filename, Config *cfg, char *error, size_t size)
{
    char resolved[PATH_MAX], directory[PATH_LEN];
    if (realpath(filename, resolved) == NULL) {
        (void)snprintf(error, size, "configuration %.100s: %s", filename, strerror(errno));
        return -1;
    }
    if (strlen(resolved) >= PATH_LEN) { (void)snprintf(error, size, "configuration path exceeds %d bytes", PATH_LEN-1); return -1; }
    memset(cfg, 0, sizeof(*cfg));
    memcpy(cfg->source, resolved, strlen(resolved)+1);
    memcpy(directory, resolved, strlen(resolved)+1);
    char *slash = strrchr(directory, '/');
    if (slash == directory) slash[1] = '\0'; else *slash = '\0';
    FILE *file = fopen(resolved, "r");
    if (!file) { (void)snprintf(error, size, "open configuration: %s", strerror(errno)); return -1; }
    bool seen[SETTING_COUNT];
    memset(seen, 0, sizeof(seen));
    char line[2 * PATH_LEN + 1];
    int number = 0, failed = 0;
    int read_result;
    while ((read_result = read_text_line(file, line, sizeof(line))) != 0) {
        ++number;
        if (read_result < 0) {
            (void)snprintf(error, size, "config line %d: overlong line or embedded NUL", number); failed = 1; break;
        }
        char *key = trim(line);
        if (!*key || *key == '#') continue;
        char *equals = strchr(key, '=');
        if (!equals) { (void)snprintf(error, size, "config line %d: expected KEY=VALUE", number); failed = 1; break; }
        *equals = '\0';
        key = trim(key);
        char *value = trim(equals + 1);
        size_t index;
        for (index = 0; index < SETTING_COUNT; ++index) if (strcmp(key, settings[index].name) == 0) break;
        if (index == SETTING_COUNT || seen[index]) {
            (void)snprintf(error, size, "config line %d: %s key %.80s", number,
                           index == SETTING_COUNT ? "unknown" : "duplicate", key);
            failed = 1; break;
        }
        const Setting *setting = &settings[index];
        char *destination = (char *)cfg + setting->offset;
        if (setting->kind == PATH) {
            if (!*value || strlen(value) >= PATH_LEN) {
                (void)snprintf(error, size, "config line %d: invalid path for %s", number, key); failed = 1; break;
            }
            int written = value[0] == '/'
                ? snprintf(destination, PATH_LEN, "%s", value)
                : snprintf(destination, PATH_LEN, "%s/%s", directory, value);
            if (written < 0 || written >= PATH_LEN) {
                (void)snprintf(error, size, "config line %d: resolved path too long", number); failed = 1; break;
            }
        } else {
            bool digits = *value != '\0';
            for (const char *p = value; *p; ++p) if (*p < '0' || *p > '9') digits = false;
            errno = 0;
            char *end;
            unsigned long long parsed = strtoull(value, &end, 10);
            if (!digits || errno == ERANGE || *end || parsed < setting->min || parsed > setting->max) {
                (void)snprintf(error, size, "config line %d: %s requires integer %llu..%llu", number, key, setting->min, setting->max);
                failed = 1; break;
            }
            if (setting->kind == SEED) *(uint32_t *)destination = (uint32_t)parsed;
            else *(int *)destination = (int)parsed;
        }
        seen[index] = true;
    }
    if (ferror(file)) { (void)snprintf(error, size, "configuration read failed: %s", strerror(errno)); failed = 1; }
    if (fclose(file) != 0) { (void)snprintf(error, size, "configuration close failed"); failed = 1; }
    if (failed) return -1;
    for (size_t i = 0; i < SETTING_COUNT; ++i) if (!seen[i]) {
        (void)snprintf(error, size, "configuration missing required key %s", settings[i].name); return -1;
    }
    if (cfg->arrival_min > cfg->arrival_max || cfg->babies_min > cfg->babies_max ||
        cfg->rest_min > cfg->rest_max || cfg->processing_min > cfg->processing_max) {
        (void)snprintf(error, size, "reversed range: every MIN must be <= its MAX"); return -1;
    }
    return 0;
}

