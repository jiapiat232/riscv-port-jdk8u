#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

int main(int argc, char **argv, char **envp) {
    char exe[PATH_MAX];
    ssize_t len = readlink("/proc/self/exe", exe, sizeof(exe) - 5);
    if (len <= 0) return 127;
    exe[len] = '\0';
    memcpy(exe + len, ".bin", 5);

    char **new_argv = malloc((argc + 8) * sizeof(char *));
    if (!new_argv) return 127;
    int k = 0;
    const char *cpu_env = getenv("QEMU_CPU");
    new_argv[k++] = "/workspace/docker/bin/qemu-riscv64-static";
    new_argv[k++] = "-L";
    new_argv[k++] = "/workspace/build/riscv64-sysroot";
    new_argv[k++] = "-cpu";
    new_argv[k++] = (cpu_env && cpu_env[0]) ? (char *)cpu_env : "rv64,zba=true,zbb=true,zbc=true,zbs=true,zicond=true,v=true,vlen=256,vext_spec=v1.0,zvbb=true,zvbc=true,zvkg=true,zvkned=true,zvknhb=true";
    if (argc > 0 && argv[0]) {
        new_argv[k++] = "-0";
        new_argv[k++] = argv[0];
    }
    new_argv[k++] = exe;
    for (int i = 1; i < argc; i++) {
        new_argv[k++] = argv[i];
    }
    new_argv[k] = NULL;
    execve(new_argv[0], new_argv, envp);
    return 127;
}
