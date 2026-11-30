#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <json-c/json.h>

#include "kerno_core.h"
#include "kerno_report.h"

#define CHAT_URL "http://127.0.0.1:11435/v1/chat/completions"
#define MAX_HISTORY_MESSAGES 16
#define KERNO_IDENTITY "KernoAI is the local terminal assistant for Arch Linux."

#define SYSTEM_INSTRUCTIONS \
    "You are KernoAI, the local Arch Linux terminal assistant. Use the latest user's language for the whole reply. " \
    "Greet briefly. If asked who you are, give your name and role in one sentence. " \
    "Answer directly in plain text. Give commands only when asked for them. " \
    "You cannot see files or run commands. Never invent live output. For real listings or paths, " \
    "say you cannot see them and point to /ls or /pwd. When given live metrics, state the key values and " \
    "one cautious finding. Never substitute command suggestions for a report. Warn before destructive commands."

struct message {
    char *role;
    char *content;
};

struct cpu_sample {
    unsigned long long total;
    unsigned long long idle;
    int valid;
};

static struct cpu_sample previous_cpu_sample;

static int append_bytes(char **buf, size_t *len, size_t *cap,
                        const char *src, size_t n);

static int append_format(char **buf, size_t *len, size_t *cap, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    va_list copy;
    va_copy(copy, args);
    int needed = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (needed < 0) {
        va_end(args);
        return -1;
    }
    size_t size = (size_t)needed;
    char *tmp = malloc(size + 1);
    if (!tmp) {
        va_end(args);
        return -1;
    }
    vsnprintf(tmp, size + 1, fmt, args);
    va_end(args);
    int result = append_bytes(buf, len, cap, tmp, size);
    free(tmp);
    return result;
}

static int read_first_line(const char *path, char *out, size_t out_size)
{
    FILE *file = fopen(path, "r");
    if (!file)
        return -1;
    char *result = fgets(out, (int)out_size, file);
    fclose(file);
    if (!result)
        return -1;
    out[strcspn(out, "\r\n")] = '\0';
    return 0;
}

static char *collect_system_snapshot(void)
{
    char *snapshot = NULL;
    size_t len = 0, cap = 0;
    struct utsname kernel;
    char line[512];
    unsigned long long mem_total_kb = 0;
    unsigned long long mem_available_kb = 0;
    unsigned long long uptime_sec = 0;

    if (uname(&kernel) == 0 &&
        append_format(&snapshot, &len, &cap, "Kernel: %s %s\n", kernel.sysname, kernel.release) < 0)
        goto fail;
    if (read_first_line("/proc/uptime", line, sizeof(line)) == 0 &&
        sscanf(line, "%llu", &uptime_sec) == 1 &&
        append_format(&snapshot, &len, &cap, "Uptime (s): %llu\n", uptime_sec) < 0)
        goto fail;
    if (read_first_line("/proc/loadavg", line, sizeof(line)) == 0 &&
        append_format(&snapshot, &len, &cap, "Load (1/5/15 min): %s\n", line) < 0)
        goto fail;

    FILE *meminfo = fopen("/proc/meminfo", "r");
    if (meminfo) {
        while (fgets(line, sizeof(line), meminfo)) {
            if (sscanf(line, "MemTotal: %llu kB", &mem_total_kb) == 1)
                continue;
            if (sscanf(line, "MemAvailable: %llu kB", &mem_available_kb) == 1)
                break;
        }
        fclose(meminfo);
    }
    if (mem_available_kb > mem_total_kb)
        mem_available_kb = mem_total_kb;
    if (mem_total_kb > 0 &&
        append_format(&snapshot, &len, &cap,
                      "Memory MiB: total=%llu available=%llu used_percent=%.1f\n",
                      mem_total_kb / 1024, mem_available_kb / 1024,
                      100.0 * (double)(mem_total_kb - mem_available_kb) / (double)mem_total_kb) < 0)
        goto fail;

    if (read_first_line("/proc/stat", line, sizeof(line)) == 0) {
        unsigned long long cpu[8] = {0};
        if (sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
                   &cpu[0], &cpu[1], &cpu[2], &cpu[3],
                   &cpu[4], &cpu[5], &cpu[6], &cpu[7]) == 8) {
            unsigned long long total = 0;
            for (size_t i = 0; i < 8; i++)
                total += cpu[i];
            unsigned long long idle = cpu[3] + cpu[4];
            if (previous_cpu_sample.valid && total > previous_cpu_sample.total) {
                unsigned long long total_delta = total - previous_cpu_sample.total;
                unsigned long long idle_delta = idle >= previous_cpu_sample.idle
                    ? idle - previous_cpu_sample.idle : 0;
                if (idle_delta > total_delta)
                    idle_delta = total_delta;
                double busy_percent = 100.0 * (double)(total_delta - idle_delta) / (double)total_delta;
                if (append_format(&snapshot, &len, &cap,
                                  "CPU busy since last snapshot: %.1f%%\n", busy_percent) < 0)
                    goto fail;
            } else if (append_bytes(&snapshot, &len, &cap,
                                    "CPU busy: unavailable (first sample)\n",
                                    sizeof("CPU busy: unavailable (first sample)\n") - 1) < 0) {
                goto fail;
            }
            previous_cpu_sample.total = total;
            previous_cpu_sample.idle = idle;
            previous_cpu_sample.valid = 1;
        }
    }

    struct statvfs root_fs;
    if (statvfs("/", &root_fs) == 0 && root_fs.f_blocks > 0) {
        unsigned long long total_bytes = (unsigned long long)root_fs.f_blocks * root_fs.f_frsize;
        unsigned long long free_bytes = (unsigned long long)root_fs.f_bavail * root_fs.f_frsize;
        double used_percent = 100.0 * (double)(total_bytes - free_bytes) / (double)total_bytes;
        if (append_format(&snapshot, &len, &cap,
                          "Root filesystem MiB: used=%llu total=%llu used_percent=%.1f\n",
                          (total_bytes - free_bytes) / (1024 * 1024),
                          total_bytes / (1024 * 1024), used_percent) < 0)
            goto fail;
    }

    int fd = open(KERNO_DEVICE_PATH, O_RDONLY);
    if (fd >= 0) {
        char bridge[256];
        ssize_t n = read(fd, bridge, sizeof(bridge) - 1);
        close(fd);
        if (n > 0) {
            bridge[n] = '\0';
            if (append_format(&snapshot, &len, &cap, "Kernel bridge: %s", bridge) < 0)
                goto fail;
        }
    } else if (append_format(&snapshot, &len, &cap,
                             "Kernel bridge: unavailable (%s)\n", strerror(errno)) < 0) {
        goto fail;
    }
    return snapshot;

fail:
    free(snapshot);
    return NULL;
}

static int cmd_status(void)
{
    char *snapshot = collect_system_snapshot();
    if (!snapshot) {
        fputs("kerno: failed to collect system status\n", stderr);
        return 1;
    }
    puts("Live system snapshot");
    fputs(snapshot, stdout);
    free(snapshot);
    return 0;
}

static int append_bytes(char **buf, size_t *len, size_t *cap,
                        const char *src, size_t n)
{
    if (n > SIZE_MAX - *len - 1)
        return -1;
    size_t need = *len + n + 1;
    if (need > *cap) {
        size_t next = *cap ? *cap : 256;
        while (next < need) {
            if (next > SIZE_MAX / 2) {
                next = need;
                break;
            }
            next *= 2;
        }
        char *grown = realloc(*buf, next);
        if (!grown)
            return -1;
        *buf = grown;
        *cap = next;
    }
    memcpy(*buf + *len, src, n);
    *len += n;
    (*buf)[*len] = '\0';
    return 0;
}

static int append_json_string(char **buf, size_t *len, size_t *cap,
                              const char *s)
{
    if (append_bytes(buf, len, cap, "\"", 1) < 0)
        return -1;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        char escaped[7];
        size_t n = 0;
        switch (*p) {
        case '"': escaped[0] = '\\'; escaped[1] = '"'; n = 2; break;
        case '\\': escaped[0] = '\\'; escaped[1] = '\\'; n = 2; break;
        case '\b': escaped[0] = '\\'; escaped[1] = 'b'; n = 2; break;
        case '\f': escaped[0] = '\\'; escaped[1] = 'f'; n = 2; break;
        case '\n': escaped[0] = '\\'; escaped[1] = 'n'; n = 2; break;
        case '\r': escaped[0] = '\\'; escaped[1] = 'r'; n = 2; break;
        case '\t': escaped[0] = '\\'; escaped[1] = 't'; n = 2; break;
        default:
            if (*p < 0x20) {
                snprintf(escaped, sizeof(escaped), "\\u%04x", *p);
                n = 6;
            } else {
                escaped[0] = (char)*p;
                n = 1;
            }
        }
        if (append_bytes(buf, len, cap, escaped, n) < 0)
            return -1;
    }
    return append_bytes(buf, len, cap, "\"", 1);
}

static char *make_request(const struct message *history, size_t count, const char *latest_content)
{
    char *json = NULL;
    size_t len = 0, cap = 0;
    if (append_bytes(&json, &len, &cap, "{\"messages\":[", 13) < 0)
        goto fail;
    for (size_t i = 0; i < count; i++) {
        const char *content = latest_content && i == count - 1 ? latest_content : history[i].content;
        if (i && append_bytes(&json, &len, &cap, ",", 1) < 0)
            goto fail;
        if (append_bytes(&json, &len, &cap, "{\"role\":", 8) < 0 ||
            append_json_string(&json, &len, &cap, history[i].role) < 0 ||
            append_bytes(&json, &len, &cap, ",\"content\":", 11) < 0 ||
            append_json_string(&json, &len, &cap, content) < 0 ||
            append_bytes(&json, &len, &cap, "}", 1) < 0)
            goto fail;
    }
    if (append_bytes(&json, &len, &cap,
                     "],\"stream\":true,\"temperature\":0.3,\"top_p\":0.8,\"top_k\":20,\"max_tokens\":192}",
                     sizeof("],\"stream\":true,\"temperature\":0.3,\"top_p\":0.8,\"top_k\":20,\"max_tokens\":192}") - 1) < 0)
        goto fail;
    return json;
fail:
    free(json);
    return NULL;
}

struct chat_stream {
    char *answer;
    size_t len;
    size_t cap;
    size_t rendered;
    int waiting;
    int done;
    int header_shown;
    int in_code_block;
};

static int wait_for_exit(pid_t child)
{
    int status;
    pid_t waited;
    do {
        waited = waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    return waited == child && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static void clear_waiting(struct chat_stream *stream)
{
    if (stream->waiting) {
        fputs("\r\033[2K", stderr);
        fflush(stderr);
        stream->waiting = 0;
    }
}

static int write_reply(struct chat_stream *stream, const char *text, size_t size)
{
    if (!size)
        return 0;
    if (!stream->header_shown) {
        clear_waiting(stream);
        fputs("\n\033[1;32mKernoAI\033[0m\n", stdout);
        stream->header_shown = 1;
    }
    return fwrite(text, 1, size, stdout) == size ? 0 : -1;
}

static int render_reply(struct chat_stream *stream, int end_of_stream)
{
    static const char code_label_chars[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
    while (stream->rendered < stream->len) {
        const char *line = stream->answer + stream->rendered;
        const char *newline = memchr(line, '\n', stream->len - stream->rendered);
        size_t size = newline ? (size_t)(newline - line) : stream->len - stream->rendered;
        size_t output_size = size + (newline != NULL);
        int line_start = stream->rendered == 0 || line[-1] == '\n';
        if (line_start && *line == '`') {
            if (!newline && !end_of_stream)
                break;
            size_t ticks = strspn(line, "`");
            if (ticks == 3 &&
                (size == 3 || (!stream->in_code_block &&
                               size - 3 == strspn(line + 3, code_label_chars)))) {
                stream->in_code_block = !stream->in_code_block;
                stream->rendered += output_size;
                continue;
            }
            if (!stream->in_code_block && ticks <= 2 && size > 2 * ticks &&
                memchr(line + ticks, '`', size - ticks) == line + size - ticks &&
                strspn(line + size - ticks, "`") == ticks) {
                if (write_reply(stream, line + ticks, size - 2 * ticks) < 0 ||
                    (newline && write_reply(stream, newline, 1) < 0))
                    return -1;
                stream->rendered += output_size;
                continue;
            }
        }
        if (write_reply(stream, line, output_size) < 0)
            return -1;
        stream->rendered += output_size;
    }
    return fflush(stdout);
}

static int print_delta(struct chat_stream *stream, const char *text, size_t size)
{
    for (size_t i = 0; i < size; i++) {
        unsigned char c = (unsigned char)text[i];
        if ((c >= ' ' && c != 0x7f) || c == '\n' || c == '\t') {
            if (append_bytes(&stream->answer, &stream->len, &stream->cap, text + i, 1) < 0)
                return -1;
        }
    }
    return render_reply(stream, 0);
}

static int consume_event(struct chat_stream *stream, const char *line, size_t size)
{
    static const char prefix[] = "data:";
    if (size < sizeof(prefix) - 1 || strncmp(line, prefix, sizeof(prefix) - 1) != 0)
        return 0;
    line += sizeof(prefix) - 1;
    if (*line == ' ')
        line++;
    if (strcmp(line, "[DONE]") == 0) {
        stream->done = 1;
        return render_reply(stream, 1);
    }

    struct json_object *event = json_tokener_parse(line);
    struct json_object *choices, *choice, *delta, *content, *error;
    int result = -1;
    if (!event)
        return result;
    if (json_object_object_get_ex(event, "error", &error))
        goto out;
    result = 0;
    if (json_object_object_get_ex(event, "choices", &choices) &&
        json_object_is_type(choices, json_type_array) &&
        (choice = json_object_array_get_idx(choices, 0)) &&
        json_object_object_get_ex(choice, "delta", &delta) &&
        json_object_object_get_ex(delta, "content", &content) &&
        json_object_is_type(content, json_type_string))
        result = print_delta(stream, json_object_get_string(content),
                             (size_t)json_object_get_string_len(content));
out:
    json_object_put(event);
    return result;
}

static char *run_curl(const char *request)
{
    int output_pipe[2];
    if (pipe(output_pipe) < 0) {
        perror("kerno: pipe");
        return NULL;
    }
    pid_t pid = fork();
    if (pid < 0) {
        perror("kerno: fork");
        close(output_pipe[0]);
        close(output_pipe[1]);
        return NULL;
    }
    if (pid == 0) {
        close(output_pipe[0]);
        if (dup2(output_pipe[1], STDOUT_FILENO) < 0)
            _exit(126);
        close(output_pipe[1]);
        char *const args[] = {
            "curl", "--disable", "--silent", "--no-buffer", "--noproxy", "127.0.0.1",
            "--connect-timeout", "3", "--max-time", "120",
            "--header", "Content-Type: application/json", "--data", (char *)request,
            "--write-out", "\nHTTP %{http_code}\n", CHAT_URL, NULL
        };
        execvp(args[0], args);
        perror("kerno: failed to execute curl");
        _exit(127);
    }

    close(output_pipe[1]);
    struct chat_stream stream = { .waiting = isatty(STDOUT_FILENO) && isatty(STDERR_FILENO) };
    if (stream.waiting) {
        fputs("Generating...", stderr);
        fflush(stderr);
    }

    FILE *events = fdopen(output_pipe[0], "r");
    char *line = NULL;
    size_t capacity = 0;
    int http_code = 0, failed = !events;
    if (events) {
        ssize_t len;
        while ((len = getline(&line, &capacity, events)) >= 0) {
            while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
                line[--len] = '\0';
            if (sscanf(line, "HTTP %d", &http_code) == 1)
                continue;
            if (consume_event(&stream, line, (size_t)len) != 0) {
                failed = 1;
                break;
            }
        }
        failed |= ferror(events);
        fclose(events);
    } else {
        close(output_pipe[0]);
    }
    free(line);

    int curl_result = wait_for_exit(pid);
    failed |= render_reply(&stream, 1) != 0;
    clear_waiting(&stream);
    if (stream.header_shown)
        fputs("\n\n", stdout);

    if (!failed && curl_result == 0 && http_code == 200 && stream.done && stream.header_shown)
        return stream.answer;
    if (http_code == 503)
        fputs("kerno: the local model is loading or temporarily unavailable. Try again shortly.\n", stderr);
    else if (curl_result == 28)
        fputs("kerno: the local model request timed out.\n", stderr);
    else if (stream.header_shown)
        fputs("kerno: the model response was interrupted.\n", stderr);
    else
        fputs("kerno: no model response. Check that the local server is running.\n", stderr);
    free(stream.answer);
    return NULL;
}

static void free_history(struct message *history, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        free(history[i].role);
        free(history[i].content);
    }
}

static void trim_history(struct message *history, size_t *count)
{
    if (*count <= MAX_HISTORY_MESSAGES) return;
    free(history[1].role);
    free(history[1].content);
    free(history[2].role);
    free(history[2].content);
    memmove(&history[1], &history[3], (*count - 3) * sizeof(history[0]));
    *count -= 2;
}

static void print_help(void)
{
    puts("Commands:\n"
         "  /about              Show KernoAI's identity\n"
         "  ls or /ls           List files in the current directory\n"
         "  pwd or /pwd         Show the current directory path\n"
         "  /status             Show live system metrics\n"
         "  /report [en|tr]     Check performance from live measurements\n"
         "  /system <question>  Ask with live system metrics\n"
         "  /clear              Clear conversation history\n"
         "  /help               Show this help\n"
         "  exit or /exit       Return to the shell");
}

static void run_local_command(const char *path, char *const args[])
{
    fflush(stdout);
    pid_t child = fork();
    if (child < 0) {
        perror("kerno: fork");
        return;
    }
    if (child == 0) {
        execv(path, args);
        perror(path);
        _exit(127);
    }
    int status = wait_for_exit(child);
    if (status != 0)
        fprintf(stderr, "kerno: %s did not complete successfully.\n", args[0]);
}

static int chat(void)
{
    struct message history[MAX_HISTORY_MESSAGES + 2] = {0};
    size_t count = 1;
    history[0].role = strdup("system");
    history[0].content = strdup(SYSTEM_INSTRUCTIONS);
    if (!history[0].role || !history[0].content) {
        free_history(history, count);
        return 1;
    }

    struct json_object *turkish = load_turkish_report();
    enum report_language previous_report = REPORT_NONE;
    puts("KernoAI chat. Type /help for commands or /exit to leave.");
    char *line = NULL;
    size_t line_cap = 0;
    int result = 0;
    for (;;) {
        fputs("\033[1;36mkerno>\033[0m ", stdout);
        fflush(stdout);
        ssize_t n = getline(&line, &line_cap, stdin);
        if (n < 0) { putchar('\n'); break; }
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (n == 0) continue;
        if (!strcmp(line, "exit") || !strcmp(line, "/exit") || !strcmp(line, "/quit")) break;
        if (!strcmp(line, "/help")) { print_help(); continue; }
        if (!strcmp(line, "/about")) { puts(KERNO_IDENTITY); continue; }
        if (!strcmp(line, "/status")) { cmd_status(); continue; }
        if (!strcmp(line, "ls") || !strcmp(line, "/ls")) {
            char *const args[] = { "ls", "--quoting-style=shell-escape", NULL };
            run_local_command("/usr/bin/ls", args);
            continue;
        }
        if (!strcmp(line, "pwd") || !strcmp(line, "/pwd")) {
            char *const args[] = { "pwd", NULL };
            run_local_command("/usr/bin/pwd", args);
            continue;
        }
        if (!strcmp(line, "/clear")) {
            free_history(history + 1, count - 1);
            count = 1;
            previous_report = REPORT_NONE;
            puts("Conversation history cleared.");
            continue;
        }

        enum report_language report = REPORT_NONE;
        if (!strcmp(line, "/report") || !strcmp(line, "/report en"))
            report = REPORT_ENGLISH;
        else if (!strcmp(line, "/report tr"))
            report = REPORT_TURKISH;
        else if (line[0] != '/')
            report = match_performance_request(line, turkish, previous_report);
        if (report != REPORT_NONE) {
            print_performance_report(report, turkish);
            previous_report = report;
            continue;
        }
        previous_report = REPORT_NONE;

        const char *question = line;
        char *with_snapshot = NULL;
        if (strncmp(line, "/system", 7) == 0 && (line[7] == '\0' || line[7] == ' ' || line[7] == '\t')) {
            question = line + 7;
            question += strspn(question, " \t");
            if (!*question) {
                puts("Usage: /system <question>");
                continue;
            }
            char *snapshot = collect_system_snapshot();
            size_t len = 0, cap = 0;
            if (!snapshot || append_format(&with_snapshot, &len, &cap, "%s\n\n[Live system snapshot]\n%s",
                                           question, snapshot) < 0) {
                free(snapshot);
                free(with_snapshot);
                fputs("kerno: could not prepare the live system request.\n", stderr);
                result = 1;
                break;
            }
            free(snapshot);
        }

        if (count + 1 >= MAX_HISTORY_MESSAGES + 2) trim_history(history, &count);
        history[count].role = strdup("user");
        history[count].content = strdup(question);
        if (!history[count].role || !history[count].content) {
            free(history[count].role); free(history[count].content);
            free(with_snapshot);
            result = 1; break;
        }
        count++;

        char *request = make_request(history, count, with_snapshot);
        free(with_snapshot);
        if (!request) {
            fputs("kerno: could not prepare the request (out of memory).\n", stderr);
            result = 1; break;
        }
        char *answer = run_curl(request);
        free(request);
        if (!answer) {
            free(history[count - 1].role); free(history[count - 1].content);
            count--;
            continue;
        }
        history[count].role = strdup("assistant");
        history[count].content = answer;
        if (!history[count].role) {
            free(answer); result = 1; break;
        }
        count++;
    }
    free(line);
    json_object_put(turkish);
    free_history(history, count);
    return result;
}

static void print_usage(void)
{
    puts("KernoAI terminal assistant\n"
         "Usage:\n"
         "  kerno          Start a chat\n"
         "  kerno chat     Start a chat\n"
         "  kerno status   Show kernel bridge status");
}

int main(int argc, char **argv)
{
    setlocale(LC_CTYPE, "C.UTF-8");
    if (argc == 1)
        return chat();
    if (argc == 2 && !strcmp(argv[1], "chat"))
        return chat();
    if (argc == 2 && !strcmp(argv[1], "status"))
        return cmd_status();
    print_usage();
    return 1;
}
