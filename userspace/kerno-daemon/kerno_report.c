#define _POSIX_C_SOURCE 200809L
#include "kerno_report.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>

#define TURKISH_REPORT_PATH "/usr/local/share/kernoai/locales/tr.json"

struct cpu_ticks {
    unsigned long long total;
    unsigned long long idle;
    unsigned long long io_wait;
};

static int read_cpu_ticks(struct cpu_ticks *ticks)
{
    FILE *file = fopen("/proc/stat", "r");
    if (!file)
        return 0;
    unsigned long long fields[8];
    int count = fscanf(file, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
                       &fields[0], &fields[1], &fields[2], &fields[3],
                       &fields[4], &fields[5], &fields[6], &fields[7]);
    fclose(file);
    if (count != 8)
        return 0;
    *ticks = (struct cpu_ticks){ .idle = fields[3], .io_wait = fields[4] };
    for (size_t i = 0; i < 8; i++)
        ticks->total += fields[i];
    return 1;
}

static int read_cpu_percent(double *busy, double *io_wait)
{
    struct cpu_ticks first, last;
    if (!read_cpu_ticks(&first))
        return 0;
    struct timespec interval = { .tv_nsec = 300000000 };
    int result;
    do {
        result = nanosleep(&interval, &interval);
    } while (result == -1 && errno == EINTR);
    if (result == -1 || !read_cpu_ticks(&last) || last.total <= first.total ||
        last.idle < first.idle || last.io_wait < first.io_wait)
        return 0;

    unsigned long long total = last.total - first.total;
    unsigned long long idle = last.idle - first.idle;
    unsigned long long waiting = last.io_wait - first.io_wait;
    if (idle > total || waiting > total - idle)
        return 0;
    *busy = 100.0 * (double)(total - idle - waiting) / (double)total;
    *io_wait = 100.0 * (double)waiting / (double)total;
    return 1;
}

static int read_memory(unsigned long long *total, unsigned long long *available)
{
    FILE *file = fopen("/proc/meminfo", "r");
    if (!file)
        return 0;
    char line[256];
    int have_total = 0, have_available = 0;
    while (fgets(line, sizeof(line), file) && !(have_total && have_available)) {
        if (sscanf(line, "MemTotal: %llu kB", total) == 1)
            have_total = 1;
        else if (sscanf(line, "MemAvailable: %llu kB", available) == 1)
            have_available = 1;
    }
    fclose(file);
    return have_total && have_available && *total > 0 && *available <= *total;
}

static double read_load(void)
{
    FILE *file = fopen("/proc/loadavg", "r");
    if (!file)
        return -1.0;
    double load = -1.0;
    if (fscanf(file, "%lf", &load) != 1)
        load = -1.0;
    fclose(file);
    return load;
}

struct json_object *load_turkish_report(void)
{
    return json_object_from_file(TURKISH_REPORT_PATH);
}

static char *normalize_question(const char *question)
{
    char *normalized = malloc(strlen(question) + 2);
    if (!normalized)
        return NULL;
    size_t pos = 0;
    mbstate_t state = {0};
    while (*question) {
        wchar_t letter;
        size_t size = mbrtowc(&letter, question, MB_CUR_MAX, &state);
        if (size == (size_t)-1 || size == (size_t)-2) {
            letter = L' ';
            size = 1;
            state = (mbstate_t){0};
        }
        const char *original = question;
        question += size;
        if (!iswalnum(letter)) {
            if (pos && normalized[pos - 1] != ' ')
                normalized[pos++] = ' ';
            continue;
        }
        letter = towlower(letter);
        if (letter == 0x131)
            letter = L'i';
        mbstate_t output = {0};
        char encoded[MB_LEN_MAX];
        size_t written = wcrtomb(encoded, letter, &output);
        if (written == (size_t)-1 || written > size) {
            memcpy(normalized + pos, original, size);
            pos += size;
        } else {
            memcpy(normalized + pos, encoded, written);
            pos += written;
        }
    }
    if (pos && normalized[pos - 1] == ' ')
        pos--;
    normalized[pos] = '\0';
    return normalized;
}

static int contains_phrase(const char *question, const char *phrase)
{
    size_t length = strlen(phrase);
    if (!length || (length == 1 && phrase[0] == '*'))
        return 0;
    int prefix = phrase[length - 1] == '*';
    length -= prefix;
    for (const char *word = question; *word;) {
        if (strncmp(word, phrase, length) == 0 &&
            (prefix || word[length] == ' ' || word[length] == '\0'))
            return 1;
        const char *space = strchr(word, ' ');
        if (!space)
            break;
        word = space + 1;
    }
    return 0;
}

static int any_phrase(const char *question, const char *const phrases[])
{
    for (size_t i = 0; phrases[i]; i++)
        if (contains_phrase(question, phrases[i]))
            return 1;
    return 0;
}

static int catalog_matches(struct json_object *catalog, const char *key, const char *question)
{
    struct json_object *phrases;
    if (!catalog || !json_object_object_get_ex(catalog, key, &phrases) ||
        !json_object_is_type(phrases, json_type_array))
        return 0;
    for (size_t i = 0; i < json_object_array_length(phrases); i++) {
        const char *phrase = json_object_get_string(json_object_array_get_idx(phrases, i));
        if (phrase && contains_phrase(question, phrase))
            return 1;
    }
    return 0;
}

enum report_language match_performance_request(const char *question, struct json_object *turkish,
                                               enum report_language previous_report)
{
    static const char *const english_reports[] = {
        "system status", "system health", "performance report", "performance status",
        "how is my system doing", "how is the system performing", NULL,
    };
    static const char *const english_subjects[] = {
        "system", "computer", "machine", "performance", "cpu", "memory", "disk", NULL,
    };
    static const char *const english_actions[] = {
        "check", "inspect", "assess", "analyze", "analyse", "diagnose", "review",
        "usage", "how much", "give me a report", NULL,
    };
    static const char *const english_instructions[] = {
        "how do i", "how can i", "which command", "what command", "what is system",
        "what is cpu usage", "what does cpu usage", "do not check", "don t check", NULL,
    };
    static const char *const english_followups[] = {
        "run the commands and report", "run them and report", "check again", "refresh the report", NULL,
    };
    char *normalized = normalize_question(question);
    if (!normalized)
        return REPORT_NONE;

    enum report_language match = REPORT_NONE;
    if (!catalog_matches(turkish, "instruction_phrases", normalized) &&
        (catalog_matches(turkish, "report_phrases", normalized) ||
         (catalog_matches(turkish, "subjects", normalized) && catalog_matches(turkish, "actions", normalized)) ||
         (previous_report != REPORT_NONE && catalog_matches(turkish, "followups", normalized)))) {
        match = REPORT_TURKISH;
    } else if (!any_phrase(normalized, english_instructions) &&
               (any_phrase(normalized, english_reports) ||
                (any_phrase(normalized, english_subjects) && any_phrase(normalized, english_actions)) ||
                (previous_report != REPORT_NONE && any_phrase(normalized, english_followups)))) {
        match = REPORT_ENGLISH;
    }
    free(normalized);
    return match;
}

static const char *label(struct json_object *catalog, const char *key, const char *fallback)
{
    struct json_object *value;
    if (catalog && json_object_object_get_ex(catalog, key, &value) &&
        json_object_is_type(value, json_type_string))
        return json_object_get_string(value);
    return fallback;
}

void print_performance_report(enum report_language language, struct json_object *turkish)
{
    struct json_object *words = language == REPORT_TURKISH ? turkish : NULL;
    struct statvfs root;
    unsigned long long total = 0, available = 0;
    double busy = 0.0, waiting = 0.0;
    int have_cpu = read_cpu_percent(&busy, &waiting);
    int have_memory = read_memory(&total, &available);
    int have_root = statvfs("/", &root) == 0 && root.f_blocks &&
                    root.f_bfree <= root.f_blocks && root.f_bavail <= root.f_bfree;
    double load = read_load();
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    double memory_percent = have_memory ? 100.0 * (double)(total - available) / (double)total : 0.0;
    double root_percent = have_root ? 100.0 * (double)(root.f_blocks - root.f_bfree) /
                                      (double)root.f_blocks : 0.0;

    printf("\n\033[1;32mKernoAI\033[0m\n%s\n", label(words, "heading", "Live performance report"));
    if (have_cpu)
        printf("- CPU: %.1f%% (%s) | %s: %.1f%%\n", busy,
               label(words, "cpu_window", "0.3 s sample"), label(words, "io_wait", "I/O wait"), waiting);
    if (have_memory)
        printf("- RAM: %.1f%% | %s: %.0f / %.0f MiB\n", memory_percent,
               label(words, "available", "available"), (double)available / 1024, (double)total / 1024);
    if (load >= 0.0 && cpus > 0)
        printf("- %s: %.2f | %s: %ld\n", label(words, "load", "1-minute load"), load,
               label(words, "logical_cpus", "logical CPUs"), cpus);
    if (have_root)
        printf("- %s: %.1f%% | %s: %.0f MiB\n", label(words, "root", "Root filesystem (/)"), root_percent,
               label(words, "available", "available"), (double)root.f_bavail * (double)root.f_frsize / 1048576);

    int high_cpu = have_cpu && busy >= 85.0;
    int high_wait = have_cpu && waiting >= 15.0;
    int low_memory = have_memory && memory_percent >= 90.0;
    int low_space = have_root && root.f_bavail <= root.f_blocks / 10;
    int high_load = load >= 0.0 && cpus > 0 && load >= (double)cpus;
    putchar('\n');
    if (high_cpu)
        puts(label(words, "high_cpu", "CPU use is high in this sample. If it persists, check which process is busiest."));
    if (high_wait)
        puts(label(words, "high_wait", "I/O wait is high in this sample. Check storage activity if the slowdown persists."));
    if (low_memory)
        puts(label(words, "low_memory", "Available RAM is low. Check which applications use the most memory."));
    if (low_space)
        puts(label(words, "low_space", "The root filesystem has little space available."));
    if (high_load)
        puts(label(words, "high_load", "The 1-minute load is at or above the logical CPU count. Check if it stays elevated."));
    if (!(high_cpu || high_wait || low_memory || low_space || high_load) &&
        (have_cpu || have_memory || have_root || load >= 0.0))
        puts(label(words, "no_pressure", "The available measurements show no clear sign of high resource pressure."));
    if (!have_cpu || !have_memory || !have_root || load < 0.0 || cpus < 1)
        puts(label(words, "incomplete", "Some measurements could not be collected."));
    puts(label(words, "limits", "This is a snapshot. Repeat the report during a slowdown to check whether it persists."));
    putchar('\n');
}
