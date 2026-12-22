// The browser's swapchain crashes (gaps L25) on the PC: the built EGL, zink and Turnip under qemu-aarch64, with a fake
// KGSL (nothing is drawn), a fake window and a stand-in for HarmonyOS's swapchain layer. See run-zink.sh.
//   resize     one window resized 400 times (rotation): every size gets drawn frames
//   surfaces   400 EGL surfaces one after the other (pages and windows opened and closed)
//   refuse-resize N, refuse-surface N   the GPU really is out of memory for a while, N as fake_layer.refuse: the app
//              is told (eglSwapBuffers fails), nothing crashes, and the same window draws again once there is memory.
//              With N = 3 the window itself is lost: the app is told, and a new window works
#define _GNU_SOURCE
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <dlfcn.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>
#include <unistd.h>
#include "fake_kgsl.h"
#include "fake_window.h"

struct OH_NativeBuffer;
const void *OH_NativeBuffer_GetBufferHandle(const struct OH_NativeBuffer *b) { (void)b; return NULL; }
int32_t OH_NativeBuffer_Reference(struct OH_NativeBuffer *b) { (void)b; return 0; }
int32_t OH_NativeBuffer_Unreference(struct OH_NativeBuffer *b) { (void)b; return 0; }
void *OH_NativeWindow_GetBufferHandleFromNative(void *b) { (void)b; return NULL; }
int32_t OH_NativeWindow_NativeObjectReference(void *w) { ((struct fake_window *)w)->refs++; return 0; }
int32_t OH_NativeWindow_NativeObjectUnreference(void *w) { ((struct fake_window *)w)->refs--; return 0; }
int32_t OH_NativeWindow_NativeWindowHandleOpt(struct fake_window *w, int code, ...) {
    enum { GET_BUFFER_GEOMETRY = 1, GET_FORMAT = 2 };
    va_list ap;
    va_start(ap, code);
    if (code == GET_BUFFER_GEOMETRY) { *va_arg(ap, int *) = w->height; *va_arg(ap, int *) = w->width; }
    else if (code == GET_FORMAT) *va_arg(ap, int *) = w->format;
    else { fprintf(stderr, "native window code %d\n", code); _exit(99); }
    va_end(ap);
    return 0;
}
int HiLogPrint(int type, int level, unsigned domain, const char *tag, const char *format, ...) {
    (void)type, (void)level, (void)domain;
    if (!strcmp(tag, "ShengGeometry")) return 0;  // the platform's resize trace
    char plain[1024], *out = plain;               // hilog's %{public}s to printf's %s
    for (const char *in = format; *in && out < plain + sizeof plain - 1;) {
        *out++ = *in++;
        if (out[-1] == '%' && *in == '{') in += strcspn(in, "}") + 1;
    }
    *out = 0;
    va_list ap;
    va_start(ap, format);
    fprintf(stderr, "hilog %s: ", tag);
    vfprintf(stderr, plain, ap);
    fputc('\n', stderr);
    va_end(ap);
    return 0;
}

static void crashed(int sig, siginfo_t *info, void *context) {
    const ucontext_t *u = context;
    Dl_info pc = {0}, lr = {0};
    dladdr((void *)u->uc_mcontext.pc, &pc);
    dladdr((void *)u->uc_mcontext.regs[30], &lr);
    printf("CRASH  signal %d at address %p: pc %s+%#lx, caller +%#lx (after %d swapchains, %ld bytes of window buffers held)\n", sig,
           info->si_addr, pc.dli_fname ? strrchr(pc.dli_fname, '/') + 1 : "?", (long)u->uc_mcontext.pc - (long)pc.dli_fbase,
           (long)u->uc_mcontext.regs[30] - (long)lr.dli_fbase, fake_layer.swapchains, (long)fake_kgsl.imported_bytes);
    for (const unsigned long *f = (void *)u->uc_mcontext.regs[29]; f && !((long)f & 7) && f[0] > (unsigned long)f; f = (void *)f[0]) {
        Dl_info i = {0};
        if (dladdr((void *)f[1], &i)) printf("       %s+%#lx\n", strrchr(i.dli_fname, '/') + 1, f[1] - (long)i.dli_fbase);
    }
    _exit(1);
}

static int failures;
static void check(int ok, const char *what) { printf("%s  %s\n", ok ? "PASS" : "FAIL", what); failures += !ok; }

// Each surface opens a window of its own (zink keeps the swapchain of a window it knows).
static struct fake_window windows[500], *window;
static EGLDisplay dpy;
static EGLConfig config;
static EGLContext context;
static EGLSurface surface;
static GLuint program;

static GLuint shader(GLenum type, const char *text) {
    const GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &text, NULL);
    glCompileShader(s);
    return s;
}

// One frame as a page would draw it; whether the app was told that it reached the screen.
static EGLBoolean frame(void) {
    static const float triangle[] = {-1, -1, 3, -1, -1, 3};
    if (!program) {
        program = glCreateProgram();
        glAttachShader(program, shader(GL_VERTEX_SHADER, "attribute vec4 p; void main() { gl_Position = p; }"));
        glAttachShader(program, shader(GL_FRAGMENT_SHADER, "precision mediump float; void main() { gl_FragColor = vec4(1); }"));
        glLinkProgram(program);
    }
    glViewport(0, 0, window->width, window->height);
    glClearColor(0, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(program);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, triangle);
    glEnableVertexAttribArray(0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    return eglSwapBuffers(dpy, surface);
}

static void rotate(void) { const int w = window->width; window->width = window->height; window->height = w; }

// Frames until one of the window's present size is on the screen; the platform drops a frame or two at a resize.
static int drawn(int frames) {
    const int w = window->width, h = window->height;
    for (int i = 0; i < frames; i++) {
        const int before = fake_layer.presents;
        const EGLBoolean ok = frame();
        for (int ms = 0; ok && ms < 20 && fake_layer.presents == before; ms++) usleep(1000);  // zink presents on a thread
        if (ok && fake_layer.presents > before && fake_layer.last_width == w && fake_layer.last_height == h &&
            window->width == w && window->height == h) return 1;
    }
    return 0;
}

static int open_surface(void) {
    window = window ? window + 1 : windows;
    *window = (struct fake_window){1080, 2392, 12, 1};
    surface = eglCreateWindowSurface(dpy, config, (EGLNativeWindowType)window, NULL);
    return surface != EGL_NO_SURFACE && eglMakeCurrent(dpy, surface, surface, context);
}
static void close_surface(void) {
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroySurface(dpy, surface);
}

// Frames while memory is refused, some read back first: how many times the app was told that a frame was lost.
static int told(int frames) {
    int n = 0, error = 0;
    for (int i = 0; i < frames; i++) {
        unsigned pixel;
        if (i % 3 == 2) glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixel);
        if (!frame()) { n++; error = eglGetError(); }
    }
    printf("      eglSwapBuffers failed %d of %d times, last error %#x\n", n, frames, error);
    return n;
}

int main(int argc, char **argv) {
    const char *mode = argv[1];
    const int refuse = argc > 2 ? atoi(argv[2]) : 0;
    setvbuf(stdout, NULL, _IONBF, 0);
    const struct sigaction sa = {.sa_sigaction = crashed, .sa_flags = SA_SIGINFO};
    sigaction(SIGSEGV, &sa, NULL), sigaction(SIGBUS, &sa, NULL), sigaction(SIGABRT, &sa, NULL);

    dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(dpy, NULL, NULL)) { printf("eglInitialize: %#x\n", eglGetError()); return 99; }
    const EGLint want[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                           EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 0, EGL_NONE};
    const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLint n = 0;
    eglBindAPI(EGL_OPENGL_ES_API);
    if (!eglChooseConfig(dpy, want, &config, 1, &n) || !n) { printf("no config\n"); return 99; }
    context = eglCreateContext(dpy, config, EGL_NO_CONTEXT, version);
    if (!context || !open_surface()) { printf("no context or surface: %#x\n", eglGetError()); return 99; }
    printf("%s, mode %s %d\n", glGetString(GL_RENDERER), mode, refuse);
    check(drawn(3), "the window is drawn");

    if (!strcmp(mode, "resize")) {
        int good = 0;
        for (int i = 0; i < 400; i++) { rotate(); good += drawn(6); }
        printf("      %d of 400 sizes drawn, %d swapchains made, %d alive\n", good, fake_layer.swapchains, fake_layer.swapchains_alive);
        check(good == 400, "every new size is drawn");
        check(fake_layer.swapchains_alive <= 3, "old swapchains are destroyed");
    } else if (!strcmp(mode, "surfaces")) {
        int good = 0;
        for (int i = 0; i < 400; i++) { close_surface(); good += open_surface() && drawn(3); }
        printf("      %d of 400 surfaces drawn, %d swapchains made, %d alive\n", good, fake_layer.swapchains, fake_layer.swapchains_alive);
        check(good == 400, "every new surface is drawn");
        check(fake_layer.surfaces_alive <= 40, "old surfaces are destroyed (some wait in zink's finished batches)");
    } else if (!strcmp(mode, "refuse-resize")) {
        fake_layer.refuse = refuse;
        rotate();
        check(told(8) >= 5, "the app is told that frames are lost");
        fake_layer.refuse = 0;
        if (refuse != 3) {
            check(drawn(6), "the same surface draws again once there is memory");
            rotate();
            check(drawn(6), "and after another resize");
        }
        close_surface();
        check(open_surface() && drawn(3), "a new window is drawn");
    } else if (!strcmp(mode, "refuse-surface")) {
        close_surface();
        fake_layer.refuse = refuse;
        const int opened = open_surface();
        printf("      new surface: %s\n", opened ? "made" : "refused by EGL");
        if (opened) check(told(8) == 8, "the app is told that frames are lost");
        fake_layer.refuse = 0;
        if (opened) check(drawn(6), "the same surface draws again once there is memory");
        close_surface();
        check(open_surface() && drawn(3), "a new window is drawn");
    }
    close_surface();
    check(eglDestroyContext(dpy, context) && eglTerminate(dpy), "EGL closes");
    int references = 0;
    for (struct fake_window *w = windows; w <= window; w++) references += w->refs - 1;
    printf("      left: %d swapchains, %d surfaces, %ld window buffers, %d window references\n", fake_layer.swapchains_alive,
           fake_layer.surfaces_alive, fake_kgsl.imports, references);
    check(!fake_layer.swapchains_alive && !fake_layer.surfaces_alive && !fake_kgsl.imports && !references, "nothing is left behind");
    printf("%s\n", failures ? "FAILED" : "OK");
    fflush(NULL);
    _exit(failures ? 1 : 0);
}
