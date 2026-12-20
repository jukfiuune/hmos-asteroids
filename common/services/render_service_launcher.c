// Retain the init-assigned native identity while preserving Vulkan stderr.
// Turnip's pipeline disk cache lives in render_service's own data directory (uid graphics): without it the UIFirst
// sub-threads compiled ~85 pipelines (~0.9 s, frames up to 83 ms) in the first app opens after every boot; Skia's
// persistent cache there only keeps SPIR-V (docs/baseline/2026-12-16-graphics.md, round 2026-12-18).
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
int main(void)
{
#ifndef ASTEROIDS_USER
    // Debug logs, dev builds only (build/flavor.py): render_service's stderr and Mesa's log in /data/local/tmp.
    const char *path = "/data/local/tmp/render-stderr.log";
    // O_CREAT: render_service must start even when the log is missing (gaps.md L9).
    int fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0666);
    if (fd >= 0) {
        if (dup2(fd, STDOUT_FILENO) < 0 || dup2(fd, STDERR_FILENO) < 0) return 3;
        close(fd);
    }
    setenv("MESA_LOG_FILE", "/data/local/tmp/render-mesa.log", 1);
#endif
    setenv("MESA_SHADER_CACHE_DIR", "/data/service/el0/render_service/mesa_cache", 1);
    // The Drawing particle backend DDGR would provide (notification delete/clear-all dissolve; gaps.md L10).
    setenv("LD_PRELOAD", "/system/lib64/libasteroids_particles.so", 1);
    dprintf(STDERR_FILENO, "RENDER_NATIVE_LAUNCH uid=%d gid=%d\n", getuid(), getgid());
    execl("/system/bin/render_service", "render_service", (char *)0);
    perror("render exec");
    return 4;
}
