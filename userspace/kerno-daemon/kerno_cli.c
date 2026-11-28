#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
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

#include "kerno_core.h"

#define CHAT_URL "http://127.0.0.1:11435/v1/chat/completions"
#define MAX_HISTORY_MESSAGES 16

#define SYSTEM_INSTRUCTIONS \
    "You are KernoAI, a concise and helpful local assistant. Help with Linux and Arch Linux " \
    "commands, explain what commands do, and use live system snapshots included with user " \
    "messages to discuss current metrics and changes. Respond in the same language as the user; " \
    "support Turkish, English, and other languages you can handle. Never claim to have run a " \
    "command or changed the system. Prefer standard, well-known Linux commands; do not invent " \
    "package names or command options. If unsure, say so. Explain potentially destructive commands before suggesting " \
    "them. Do not claim access to information that is not present in the conversation. /no_think"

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

    if (append_bytes(&snapshot, &len, &cap, "Live system snapshot\n",
                     sizeof("Live system snapshot\n") - 1) < 0)
        goto fail;
    if (uname(&kernel) == 0 &&
        append_format(&snapshot, &len, &cap, "Kernel: %s %s\n", kernel.sysname, kernel.release) < 0)
        goto fail;
    if (read_first_line("/proc/uptime", line, sizeof(line)) == 0 &&
        sscanf(line, "%llu", &uptime_sec) == 1 &&
        append_format(&snapshot, &len, &cap, "Uptime seconds: %llu\n", uptime_sec) < 0)
        goto fail;
    if (read_first_line("/proc/loadavg", line, sizeof(line)) == 0 &&
        append_format(&snapshot, &len, &cap, "Load averages (1, 5, 15 min): %s\n", line) < 0)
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
                                    "CPU busy since last snapshot: unavailable (first sample)\n",
                                    sizeof("CPU busy since last snapshot: unavailable (first sample)\n") - 1) < 0) {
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

static char *make_request(const struct message *history, size_t count)
{
    char *json = NULL;
    size_t len = 0, cap = 0;
    if (append_bytes(&json, &len, &cap, "{\"messages\":[", 13) < 0)
        goto fail;
    for (size_t i = 0; i < count; i++) {
        if (i && append_bytes(&json, &len, &cap, ",", 1) < 0)
            goto fail;
        if (append_bytes(&json, &len, &cap, "{\"role\":", 8) < 0 ||
            append_json_string(&json, &len, &cap, history[i].role) < 0 ||
            append_bytes(&json, &len, &cap, ",\"content\":", 11) < 0 ||
            append_json_string(&json, &len, &cap, history[i].content) < 0 ||
            append_bytes(&json, &len, &cap, "}", 1) < 0)
            goto fail;
    }
    if (append_bytes(&json, &len, &cap,
                     "],\"temperature\":0.3,\"top_p\":0.8,\"top_k\":20,"
                     "\"presence_penalty\":0.0,\"max_tokens\":192}",
                     sizeof("],\"temperature\":0.3,\"top_p\":0.8,\"top_k\":20,"
                            "\"presence_penalty\":0.0,\"max_tokens\":192}") - 1) < 0)
        goto fail;
    return json;
fail:
    free(json);
    return NULL;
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
            "curl", "--silent", "--show-error", "--fail", "--max-time", "120",
            CHAT_URL, "-H", "Content-Type: application/json", "-d", (char *)request,
            NULL
        };
        execvp(args[0], args);
        perror("kerno: failed to execute curl");
        _exit(127);
    }

    close(output_pipe[1]);
    char *response = NULL;
    size_t len = 0, cap = 0;
    char chunk[4096];
    ssize_t n;
    while ((n = read(output_pipe[0], chunk, sizeof(chunk))) > 0) {
        if (append_bytes(&response, &len, &cap, chunk, (size_t)n) < 0) {
            free(response);
            response = NULL;
            break;
        }
    }
    close(output_pipe[0]);
    int status = 0;
    pid_t waited;
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);
    if (!response || waited < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        if (response)
            fprintf(stderr, "kerno: local model request failed\n");
        free(response);
        return NULL;
    }
    return response;
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int append_utf8(char **out, size_t *len, size_t *cap, unsigned int cp)
{
    char bytes[4];
    size_t n;
    if (cp <= 0x7f) { bytes[0] = (char)cp; n = 1; }
    else if (cp <= 0x7ff) {
        bytes[0] = (char)(0xc0 | (cp >> 6));
        bytes[1] = (char)(0x80 | (cp & 0x3f)); n = 2;
    } else if (cp <= 0xffff) {
        bytes[0] = (char)(0xe0 | (cp >> 12));
        bytes[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
        bytes[2] = (char)(0x80 | (cp & 0x3f)); n = 3;
    } else {
        bytes[0] = (char)(0xf0 | (cp >> 18));
        bytes[1] = (char)(0x80 | ((cp >> 12) & 0x3f));
        bytes[2] = (char)(0x80 | ((cp >> 6) & 0x3f));
        bytes[3] = (char)(0x80 | (cp & 0x3f)); n = 4;
    }
    return append_bytes(out, len, cap, bytes, n);
}

static int read_hex4(const char *p, unsigned int *value)
{
    unsigned int v = 0;
    for (int i = 0; i < 4; i++) {
        int h = hex_value(p[i]);
        if (h < 0) return -1;
        v = (v << 4) | (unsigned int)h;
    }
    *value = v;
    return 0;
}

static char *response_content(const char *json)
{
    const char *p = json;
    while ((p = strstr(p, "\"content\"")) != NULL) {
        p += strlen("\"content\"");
        while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
        if (*p++ != ':') continue;
        while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
        if (*p++ != '"') continue;
        char *out = NULL;
        size_t len = 0, cap = 0;
        while (*p && *p != '"') {
            unsigned int cp;
            if (*p != '\\') {
                if (append_bytes(&out, &len, &cap, p++, 1) < 0) goto fail;
                continue;
            }
            p++;
            if (!*p) goto fail;
            switch (*p++) {
            case '"': cp = '"'; break;
            case '\\': cp = '\\'; break;
            case '/': cp = '/'; break;
            case 'b': cp = '\b'; break;
            case 'f': cp = '\f'; break;
            case 'n': cp = '\n'; break;
            case 'r': cp = '\r'; break;
            case 't': cp = '\t'; break;
            case 'u':
                if (strlen(p) < 4 || read_hex4(p, &cp) < 0) goto fail;
                p += 4;
                if (cp >= 0xd800 && cp <= 0xdbff && p[0] == '\\' && p[1] == 'u') {
                    unsigned int low;
                    if (strlen(p + 2) < 4 || read_hex4(p + 2, &low) < 0 ||
                        low < 0xdc00 || low > 0xdfff) goto fail;
                    cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
                    p += 6;
                }
                break;
            default: goto fail;
            }
            if (append_utf8(&out, &len, &cap, cp) < 0) goto fail;
        }
        if (*p == '"') return out ? out : strdup("");
fail:
        free(out);
        return NULL;
    }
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
    puts("Commands: /help for help, /status for system status, /clear to clear history, /exit to quit.");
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
        if (!strcmp(line, "/exit") || !strcmp(line, "/quit")) break;
        if (!strcmp(line, "/help")) { print_help(); continue; }
        if (!strcmp(line, "/status")) { cmd_status(); continue; }
        if (!strcmp(line, "/clear")) {
            free_history(history + 1, count - 1);
            count = 1;
            puts("Conversation history cleared.");
            continue;
        }

        if (count + 1 >= MAX_HISTORY_MESSAGES + 2) trim_history(history, &count);
        char *snapshot = collect_system_snapshot();
        if (!snapshot) {
            fputs("kerno: failed to collect live system metrics\n", stderr);
            result = 1;
            break;
        }
        size_t user_len = 0, user_cap = 0;
        char *user_content = NULL;
        if (append_bytes(&user_content, &user_len, &user_cap, line, strlen(line)) < 0 ||
            append_bytes(&user_content, &user_len, &user_cap,
                         "\n\n[Live system snapshot]\n",
                         sizeof("\n\n[Live system snapshot]\n") - 1) < 0 ||
            append_bytes(&user_content, &user_len, &user_cap, snapshot, strlen(snapshot)) < 0) {
            free(snapshot);
            free(user_content);
            fputs("kerno: could not prepare the request (out of memory).\n", stderr);
            result = 1;
            break;
        }
        free(snapshot);
        history[count].role = strdup("user");
        history[count].content = user_content;
        if (!history[count].role || !history[count].content) {
            free(history[count].role); free(history[count].content);
            result = 1; break;
        }
        count++;

        char *request = make_request(history, count);
        if (!request) {
            fputs("kerno: could not prepare the request (out of memory).\n", stderr);
            result = 1; break;
        }
        char *response = run_curl(request);
        free(request);
        char *answer = response ? response_content(response) : NULL;
        free(response);
        if (!answer) {
            fputs("kerno: no model response. Check that a model is installed and the local server is running.\n", stderr);
            free(history[count - 1].role); free(history[count - 1].content);
            count--;
            continue;
        }
        printf("\n\033[1;32mKernoAI\033[0m\n%s\n\n", answer);
        history[count].role = strdup("assistant");
        history[count].content = answer;
        if (!history[count].role) {
            free(answer); result = 1; break;
        }
        count++;
    }
    free(line);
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
    if (argc == 1)
        return chat();
    if (argc == 2 && !strcmp(argv[1], "chat"))
        return chat();
    if (argc == 2 && !strcmp(argv[1], "status"))
        return cmd_status();
    print_usage();
    return 1;
}
