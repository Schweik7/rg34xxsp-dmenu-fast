/*
 * dmenu_fast.c - Warm-suspend & PageCache accelerator for Anbernic RG34XXSP dmenu.bin
 *
 * Overview:
 *   Anbernic Stock OS / Stock OS Mod's frontend (/mnt/vendor/bin/dmenu.bin) exits completely
 *   every time a game/app is launched, runs `sync` and `echo 3 > /proc/sys/vm/drop_caches`,
 *   destroys all cached UI surfaces/fonts/gamelists, and cold-restarts after the game exits.
 *
 *   This LD_PRELOAD library accelerates both launch and exit via two layers:
 *     1) Plan A (always active): skips `drop_caches=3` and blocking `sync`, and replaces
 *        `system("chmod 777 /tmp/.next")` with an in-process `chmod()` syscall.
 *     2) Plan B (when dmenu.bin code fingerprint matches): hot-patches the main-loop exit at
 *        0x12e04 to release only exclusive hardware (evdev input, ALSA sound, SDL video fb0/tty,
 *        and Allwinner ion/disp), run /tmp/.next in a child process, restore /dev/fb0 using
 *        /mnt/mod/ctrl/configs/fb.cfg, and seamlessly resume the warm dmenu.bin main loop.
 *
 * Target:
 *   Anbernic RG34XXSP (Allwinner H700, Stock OS / Mod, Ubuntu 22.04 aarch64 with armhf dmenu.bin)
 *   dmenu.bin BuildID: 879d25b2891857831af6496c291b7b79422e977c (non-PIE ELF32 ARM, base 0x10000)
 */

#define RTLD_DEFAULT ((void *)0)
#define RTLD_NEXT    ((void *)-1)

#define PROT_READ  1
#define PROT_WRITE 2
#define PROT_EXEC  4

#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR   2
#define O_CREAT  0100
#define O_TRUNC  01000
#define O_APPEND 02000
#define O_NONBLOCK 04000

#define FBIOGET_VSCREENINFO 0x4600u
#define FBIOPUT_VSCREENINFO 0x4601u
#define VT_UNLOCKSWITCH     0x560Cu

typedef unsigned int uint32_t;
typedef unsigned short uint16_t;
typedef int pid_t;
typedef unsigned int size_t;

extern void *dlsym(void *handle, const char *symbol);
extern int strcmp(const char *s1, const char *s2);
extern int strncmp(const char *s1, const char *s2, size_t n);
extern char *strstr(const char *haystack, const char *needle);
extern void *memset(void *s, int c, size_t n);
extern int chmod(const char *pathname, unsigned int mode);
extern int unsetenv(const char *name);
extern int mprotect(void *addr, size_t len, int prot);
extern int access(const char *pathname, int mode);
extern int unlink(const char *pathname);
extern int open(const char *pathname, int flags, ...);
extern int read(int fd, void *buf, size_t count);
extern int write(int fd, const void *buf, size_t count);
extern int close(int fd);
extern int dup2(int oldfd, int newfd);
extern int ioctl(int fd, unsigned long request, ...);
extern pid_t fork(void);
extern pid_t waitpid(pid_t pid, int *status, int options);
extern int execl(const char *pathname, const char *arg, ...);
extern void _exit(int status);
extern int usleep(unsigned int usec);
extern int sprintf(char *str, const char *format, ...);
extern int gettimeofday(void *tv, void *tz);
extern long syscall(long number, ...);

struct timeval_s {
    long tv_sec;
    long tv_usec;
};

/* Linux fb_var_screeninfo (160 bytes) */
struct fb_var_s {
    uint32_t xres;
    uint32_t yres;
    uint32_t xres_virtual;
    uint32_t yres_virtual;
    uint32_t xoffset;
    uint32_t yoffset;
    uint32_t bits_per_pixel;
    uint32_t grayscale;
    uint32_t rest[32];
};

typedef int (*system_fn)(const char *command);
typedef int (*sdl_init_sub_fn)(uint32_t flags);
typedef void (*sdl_quit_sub_fn)(uint32_t flags);
typedef void *(*sdl_set_video_fn)(int w, int h, int bpp, uint32_t flags);
typedef int (*sdl_show_cursor_fn)(int toggle);
typedef uint32_t (*sdl_get_ticks_fn)(void);

static system_fn real_system = 0;
static sdl_init_sub_fn p_SDL_InitSubSystem = 0;
static sdl_quit_sub_fn p_SDL_QuitSubSystem = 0;
static sdl_set_video_fn p_SDL_SetVideoMode = 0;
static sdl_show_cursor_fn p_SDL_ShowCursor = 0;
static sdl_get_ticks_fn p_SDL_GetTicks = 0;

static void write_log(const char *msg, int truncate) {
    int flags = O_WRONLY | O_CREAT | (truncate ? O_TRUNC : O_APPEND);
    int fd = open("/tmp/dmenu_fast.log", flags, 0644);
    if (fd >= 0) {
        size_t len = 0;
        while (msg[len]) len++;
        write(fd, msg, len);
        close(fd);
    }
}

static long elapsed_ms(struct timeval_s *t0, struct timeval_s *t1) {
    return (t1->tv_sec - t0->tv_sec) * 1000L + (t1->tv_usec - t0->tv_usec) / 1000L;
}

static void write_sysfs_file(const char *dst, const char *src) {
    char buf[128];
    int sfd = open(src, O_RDONLY);
    if (sfd < 0) return;
    int n = read(sfd, buf, sizeof(buf));
    close(sfd);
    if (n > 0) {
        int dfd = open(dst, O_WRONLY);
        if (dfd >= 0) {
            write(dfd, buf, (size_t)n);
            close(dfd);
        }
    }
}

static void unlock_vt_switch(void) {
    int tfd = open("/dev/tty0", O_RDWR | O_NONBLOCK);
    if (tfd >= 0) {
        ioctl(tfd, VT_UNLOCKSWITCH, 0);
        close(tfd);
    }
}

static void restore_factory_fb_cfg(void) {
    int cfd = open("/mnt/mod/ctrl/configs/fb.cfg", O_RDONLY);
    if (cfd < 0) return;
    struct fb_var_s factory_v;
    int n = read(cfd, &factory_v, sizeof(factory_v));
    close(cfd);
    if (n == (int)sizeof(factory_v)) {
        int fbfd = open("/dev/fb0", O_RDWR);
        if (fbfd >= 0) {
            ioctl(fbfd, FBIOPUT_VSCREENINFO, &factory_v);
            close(fbfd);
        }
    }
}

static int file_contains_unsafe_keywords(const char *path) {
    char buf[4096];
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    int n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = 0;
    /* Fall back to normal dmenu exit for standalone ports/tools that kill dmenu or add new ROMs */
    if (strstr(buf, "dmenu.bin") || strstr(buf, "loadapp") ||
        strstr(buf, "RixelHK") || strstr(buf, "OldBits") ||
        strstr(buf, "tiny_scraper") || strstr(buf, "mod_tools") ||
        strstr(buf, "mod_set") || strstr(buf, "setRA.sh")) {
        return 1;
    }
    return 0;
}

static int should_warm_suspend(void) {
    if (*(volatile int *)0x22E7AC != 0) return 0;
    if (access("/tmp/.next", 0) != 0) return 0;
    if (access("/tmp/.dmenu_reload", 0) == 0) {
        unlink("/tmp/.dmenu_reload");
        return 0;
    }
    if (file_contains_unsafe_keywords("/tmp/.next")) return 0;

    char nextbuf[1024];
    int fd = open("/tmp/.next", O_RDONLY);
    if (fd >= 0) {
        int n = read(fd, nextbuf, sizeof(nextbuf) - 1);
        close(fd);
        if (n > 0) {
            nextbuf[n] = 0;
            char *p = strstr(nextbuf, ".sh");
            while (p) {
                char *start = p;
                while (start > nextbuf && start[-1] != '"' && start[-1] != '\'' &&
                       start[-1] != ' ' && start[-1] != '\n' && start[-1] != '\t') {
                    start--;
                }
                char saved = p[3];
                p[3] = 0;
                if (start[0] == '/' && file_contains_unsafe_keywords(start)) {
                    return 0;
                }
                p[3] = saved;
                p = strstr(p + 3, ".sh");
            }
        }
    }
    return 1;
}

int dmenu_on_loop_exit(void) {
    char logbuf[256];
    if (!p_SDL_QuitSubSystem || !p_SDL_InitSubSystem || !p_SDL_SetVideoMode ||
        !p_SDL_ShowCursor || !p_SDL_GetTicks || !should_warm_suspend()) {
        write_log("full_exit: calling original app_deinit\n", 0);
        ((void (*)(void))(0x29040 | 1))();
        return 0;
    }

    struct timeval_s t0, t1, t2, t3;
    gettimeofday(&t0, 0);

    /* 1. Release exclusive hardware while keeping cached UI surfaces, fonts, and ROM lists */
    ((void (*)(void))(0x28F8C | 1))();                         /* sub_28F8C: save attr if changed */
    ((void (*)(int))(0x13F98 | 1))(*(volatile int *)0x22E7F0); /* brightness */
    ((void (*)(int))(0x14028 | 1))(*(volatile int *)0x22E7FC); /* volume */
    if (*(volatile short *)0x22E8B0) {
        ((void (*)(void))(0x359DC | 1))();                     /* sub_359DC: wifi_deinit */
        usleep(20000);
    }
    ((void (*)(void))(0x273A8 | 1))();                         /* sub_273A8: deinit_joystick_key */
    ((void (*)(void))(0x172DC | 1))();                         /* sub_172DC: deinit_audio */

    p_SDL_QuitSubSystem(0x20);                                 /* release /dev/fb0 & /dev/tty */
    *(volatile uint32_t *)0x5A6EC = 0;                         /* clear VideoSurface ptr */
    ((void (*)(void))(0x1396C | 1))();                         /* sub_1396C: close ion/dmabuf/disp */
    restore_factory_fb_cfg();                                  /* restore 720x480x32 ARGB8888 for Mali EGL */

    gettimeofday(&t1, 0);

    /* 2. Run /tmp/.next in a clean child process */
    write_sysfs_file("/sys/class/power_supply/axp2202-battery/work_led", "/mnt/mod/ctrl/configs/led_launch.cfg");
    pid_t pid = fork();
    if (pid == 0) {
        int fd_i;
        for (fd_i = 3; fd_i < 64; fd_i++) close(fd_i);
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, 0);
            dup2(devnull, 1);
            dup2(devnull, 2);
            if (devnull > 2) close(devnull);
        }
        unsetenv("SDL_NOMOUSE");
        execl("/bin/sh", "sh", "/tmp/.next", (char *)0);
        _exit(127);
    }
    int status = 0;
    if (pid > 0) {
        waitpid(pid, &status, 0);
    }
    unlink("/tmp/.next");
    write_sysfs_file("/sys/class/power_supply/axp2202-battery/work_led", "/mnt/mod/ctrl/configs/led_exit.cfg");

    gettimeofday(&t2, 0);

    /* 3. Restore hardware and resume the warm dmenu.bin main loop */
    unlock_vt_switch();
    restore_factory_fb_cfg();
    ((void (*)(int))(0x14060 | 1))(0);                         /* reset nds_esckey = 0 */

    int vol = ((int (*)(void))(0x13FD0 | 1))();
    if (vol >= 0 && vol <= 10) *(volatile int *)0x22E7FC = vol;
    int bri = ((int (*)(void))(0x13F40 | 1))();
    if (bri >= 0 && bri <= 7 && bri != *(volatile int *)0x22E7F0) {
        *(volatile int *)0x22E7F0 = bri;
        ((void (*)(int))(0x13A50 | 1))(bri);
    }

    ((void (*)(int))(0x13830 | 1))(*(volatile int *)0x22E7F0); /* sub_13830 */
    ((int (*)(void))(0x13B8C | 1))();                          /* sub_13B8C: reinit ion/disp/mixer */
    ((void (*)(void))(0x13904 | 1))();                         /* sub_13904: clear fb0 */

    p_SDL_InitSubSystem(0x20);
    p_SDL_ShowCursor(0);
    *(volatile uint32_t *)0x5A6EC = (uint32_t)p_SDL_SetVideoMode(1280, 720, 16, 0);

    /* Re-arm input thread loop flags BEFORE sub_27418 spawns threads */
    *(volatile int *)0x223FE0 = 0;
    *(volatile int *)0x55F14 = 0;
    *(volatile int *)0x55F28 = 0;
    *(volatile int *)0x55F2C = 0;
    *(volatile int *)0x55F30 = 0;
    *(volatile int *)0x55F1C = 0;
    *(volatile int *)0x55F34 = 0;
    *(volatile short *)0x22E8AA = 0;
    *(volatile int *)0x54674 = 1;
    *(volatile int *)0x54D8C = 1;
    ((int (*)(void))(0x27418 | 1))();                          /* sub_27418: init_joystick_key */
    ((int (*)(void))(0x17284 | 1))();                          /* sub_17284: sound_init */
    if (*(volatile short *)0x22E8B0) {
        ((int (*)(void))(0x35980 | 1))();                      /* sub_35980: wifi_init */
    }

    memset((void *)0x22E888, 0, 16);
    *(volatile int *)0x21C708 = 0;
    *(volatile int *)0x5A648 = 0;
    *(volatile int *)0x54D90 = 1;
    *(volatile short *)0x22E898 = 0;
    *(volatile int *)0x5A6FC = 0;

    uint32_t ticks = p_SDL_GetTicks();
    *(volatile uint32_t *)0x5A6F8 = ticks;
    *(volatile uint32_t *)0x22E89C = ticks;

    gettimeofday(&t3, 0);
    sprintf(logbuf, "warm_resume: suspend=%ldms child=%ldms(rc=%d) resume=%ldms\n",
            elapsed_ms(&t0, &t1), elapsed_ms(&t1, &t2), status, elapsed_ms(&t2, &t3));
    write_log(logbuf, 0);
    return 1;
}

__attribute__((naked, target("thumb")))
static void dmenu_hook_trampoline(void) {
    __asm__ volatile(
        "push {r0-r3, r12, lr}\n"
        "bl dmenu_on_loop_exit\n"
        "cmp r0, #0\n"
        "pop {r0-r3, r12, lr}\n"
        "beq 1f\n"
        "ldr r12, 2f\n"
        "bx r12\n"
        "1:\n"
        "mov.w r8, #0\n"
        "ldr r12, 3f\n"
        "bx r12\n"
        ".align 2\n"
        "2: .word 0x00012f3d\n"
        "3: .word 0x00013511\n"
    );
}

static int is_dmenu_process(void) {
    char comm[64];
    int fd = open("/proc/self/comm", O_RDONLY);
    if (fd < 0) return 0;
    int n = read(fd, comm, sizeof(comm) - 1);
    close(fd);
    if (n <= 0) return 0;
    comm[n] = 0;
    return strncmp(comm, "dmenu.bin", 9) == 0;
}

__attribute__((constructor))
static void dmenu_fast_init(void) {
    unsetenv("LD_PRELOAD");
    real_system = (system_fn)dlsym(RTLD_NEXT, "system");

    if (!is_dmenu_process()) return;
    unlock_vt_switch();
    restore_factory_fb_cfg();

    /* Verify exact dmenu.bin code fingerprint at 0x12e04..0x12e0b */
    if (*(volatile uint32_t *)0x12e04 == 0xf91cf016u &&
        *(volatile uint32_t *)0x12e08 == 0x0800f04fu) {
        p_SDL_InitSubSystem = (sdl_init_sub_fn)dlsym(RTLD_DEFAULT, "SDL_InitSubSystem");
        p_SDL_QuitSubSystem = (sdl_quit_sub_fn)dlsym(RTLD_DEFAULT, "SDL_QuitSubSystem");
        p_SDL_SetVideoMode  = (sdl_set_video_fn)dlsym(RTLD_DEFAULT, "SDL_SetVideoMode");
        p_SDL_ShowCursor    = (sdl_show_cursor_fn)dlsym(RTLD_DEFAULT, "SDL_ShowCursor");
        p_SDL_GetTicks      = (sdl_get_ticks_fn)dlsym(RTLD_DEFAULT, "SDL_GetTicks");

        if (mprotect((void *)0x12000, 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC) == 0) {
            *(volatile uint16_t *)0x12e04 = 0xf8df;
            *(volatile uint16_t *)0x12e06 = 0xf000;
            *(volatile uint32_t *)0x12e08 = (uint32_t)&dmenu_hook_trampoline;
            syscall(0x0f0002L, (void *)0x12e04, (void *)0x12e0c, 0);
            mprotect((void *)0x12000, 0x1000, PROT_READ | PROT_EXEC);
            write_log("dmenu_fast: hot-patch installed at 0x12e04\n", 1);
        }
    } else {
        write_log("dmenu_fast: fingerprint mismatch, Plan A active only\n", 1);
    }
}

int system(const char *command) {
    if (!real_system) {
        real_system = (system_fn)dlsym(RTLD_NEXT, "system");
    }
    if (!command) {
        return real_system ? real_system(0) : 0;
    }
    if (strcmp(command, "sync") == 0) {
        return 0;
    }
    if (strcmp(command, "echo 3 > /proc/sys/vm/drop_caches") == 0) {
        return 0;
    }
    if (strcmp(command, "chmod 777 /tmp/.next") == 0) {
        return chmod("/tmp/.next", 0777);
    }
    return real_system ? real_system(command) : -1;
}
