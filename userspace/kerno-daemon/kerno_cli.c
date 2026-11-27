#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "kerno_core.h"

static int cmd_status(void)
{
    int fd = open(KERNO_DEVICE_PATH, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "kerno: cannot open %s (%s). Is kerno_core loaded?\n",
                KERNO_DEVICE_PATH, strerror(errno));
        return 1;
    }

    char buf[512];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);

    if (n <= 0) {
        fprintf(stderr, "kerno: failed to read %s\n", KERNO_DEVICE_PATH);
        return 1;
    }

    buf[n] = '\0';
    printf("Ring-0 Kernel Bridge (%s):\n  %s", KERNO_DEVICE_PATH, buf);
    return 0;
}

static int cmd_ask(const char *prompt)
{
    /* Escape double quotes/backslashes minimally for JSON payload */
    size_t len = strlen(prompt);
    char *escaped = malloc(len * 2 + 1);
    if (!escaped)
        return 1;

    size_t j = 0;
    for (size_t i = 0; i < len; i++) {
        if (prompt[i] == '"' || prompt[i] == '\\')
            escaped[j++] = '\\';
        escaped[j++] = prompt[i];
    }
    escaped[j] = '\0';

    size_t cmd_sz = j + 512;
    char *cmd = malloc(cmd_sz);
    if (!cmd) {
        free(escaped);
        return 1;
    }

    snprintf(cmd, cmd_sz,
             "curl -sS http://127.0.0.1:11435/v1/chat/completions "
             "-H 'Content-Type: application/json' "
             "-d '{\"messages\":[{\"role\":\"user\",\"content\":\"%s\"}]}'",
             escaped);

    int rc = system(cmd);
    printf("\n");

    free(cmd);
    free(escaped);
    return rc == 0 ? 0 : 1;
}

static void print_usage(void)
{
    printf("KernoAI CLI\n"
           "Usage:\n"
           "  kerno status          Show Ring-0 kerno_core protection status\n"
           "  kerno ask \"<prompt>\"  Query the embedded local AI model\n");
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        print_usage();
        return 1;
    }

    if (strcmp(argv[1], "status") == 0)
        return cmd_status();

    if (strcmp(argv[1], "ask") == 0 && argc >= 3)
        return cmd_ask(argv[2]);

    print_usage();
    return 1;
}
