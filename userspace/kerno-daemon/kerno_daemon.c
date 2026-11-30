#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "kerno_core.h"

#define MODELS_DIR "/usr/local/share/kernoai/models"
#define AI_HOST    "127.0.0.1"
#define AI_PORT    "11435"

static int find_first_gguf(char *out_path, size_t out_sz)
{
    const char *preferred = MODELS_DIR "/Qwen_Qwen3-1.7B-Q4_K_M.gguf";
    if (access(preferred, R_OK) == 0) {
        if (snprintf(out_path, out_sz, "%s", preferred) >= (int)out_sz)
            return -1;
        return 0;
    }

    DIR *dir = opendir(MODELS_DIR);
    if (!dir)
        return -1;

    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        size_t len = strlen(ent->d_name);
        if (len > 5 && strcmp(ent->d_name + len - 5, ".gguf") == 0) {
            snprintf(out_path, out_sz, "%s/%s", MODELS_DIR, ent->d_name);
            closedir(dir);
            return 0;
        }
    }

    closedir(dir);
    return -1;
}

static int register_with_kernel(void)
{
    int fd = open(KERNO_DEVICE_PATH, O_RDWR);
    if (fd < 0) {
        fprintf(stderr, "kerno-daemon: required device %s could not be opened (%s)\n",
                KERNO_DEVICE_PATH, strerror(errno));
        return -1;
    }

    int32_t my_pid = (int32_t)getpid();
    if (ioctl(fd, KERNO_IOC_REGISTER_PID, &my_pid) < 0) {
        fprintf(stderr, "kerno-daemon: KERNO_IOC_REGISTER_PID failed: %s\n",
                strerror(errno));
        close(fd);
        return -1;
    } else {
        printf("kerno-daemon: registered PID %d in Ring-0 kerno_core\n", my_pid);
    }

    if (ioctl(fd, KERNO_IOC_LOCK_MODULE) < 0) {
        fprintf(stderr, "kerno-daemon: KERNO_IOC_LOCK_MODULE failed: %s\n",
                strerror(errno));
        close(fd);
        return -1;
    } else {
        printf("kerno-daemon: kerno_core module locked (rmmod disabled)\n");
    }

    close(fd);
    return 0;
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IOLBF, 0);

    printf("kerno-daemon: starting KernoAI supervisor...\n");
    if (register_with_kernel() < 0) {
        fprintf(stderr, "kerno-daemon: kernel protection setup failed; refusing to start\n");
        return EXIT_FAILURE;
    }

    long nprocs = sysconf(_SC_NPROCESSORS_ONLN);
    if (nprocs < 1)
        nprocs = 2;

    char threads_str[24];
    snprintf(threads_str, sizeof(threads_str), "%ld", nprocs);

    for (;;) {
        char model_path[PATH_MAX];
        if (find_first_gguf(model_path, sizeof(model_path)) != 0) {
            fprintf(stderr, "kerno-daemon: no .gguf model found in %s; waiting...\n",
                    MODELS_DIR);
            sleep(10);
            continue;
        }

        printf("kerno-daemon: launching llama-server with model %s (threads=%s)\n",
               model_path, threads_str);

        pid_t child = fork();
        if (child == 0) {
            char *argv[] = {
                "llama-server",
                "-m", model_path,
                "--host", AI_HOST,
                "--port", AI_PORT,
                "-t", threads_str,
                "-c", "4096",
                "--parallel", "1",
                "--cache-ram", "256",
                "--jinja",
                "--reasoning", "off",
                NULL
            };
            execvp("llama-server", argv);
            fprintf(stderr, "kerno-daemon: failed to exec llama-server: %s\n",
                    strerror(errno));
            _exit(127);
        } else if (child < 0) {
            fprintf(stderr, "kerno-daemon: fork failed: %s\n", strerror(errno));
            sleep(5);
            continue;
        }

        int status = 0;
        waitpid(child, &status, 0);
        fprintf(stderr, "kerno-daemon: llama-server exited (status=%d), restarting in 2s...\n",
                status);
        sleep(2);
    }

    return 0;
}
