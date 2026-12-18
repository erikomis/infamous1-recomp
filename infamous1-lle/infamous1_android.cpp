/* Android (EXPERIMENTAL): what run.sh does on the Mac before the game starts,
 * done inside the app. Adapted from the Resistance port's res_android.cpp
 * (itself from the PES 2013 port's pes_android.cpp).
 *
 * Everything lives in the app's internal storage (filesDir), where reads do
 * not go through the shared-storage FUSE layer:
 *
 *   <root>/vfs/PS3_GAME/...        the game folder as the Mac build clones it
 *                                  (RPCS3's dev_hdd0/game/NPUA80480, with the
 *                                  decrypted USRDIR/EBOOT.elf), pushed over adb
 *   <root>/dev_flash/...           the firmware files the game reads (fonts)
 *   <root>/patch.yml               RPCS3's patch file (PS3_PATCHES), optional
 *   <root>/env.txt                 optional: VAR=value per line, wins
 *
 * and the app makes:
 *
 *   <root>/gamedata/dev_hdd0/...   saves (the Mac's gamedata/ layout)
 *   <root>/cache/{spirv,pipeguard} shader caches
 *   <root>/log/game-last.log       stdout/stderr (also logcat, tag inFAMOUS)
 *
 * inFAMOUS is one executable (no exitspawn), so one library and one activity. */
#ifdef __ANDROID__

#include <SDL2/SDL.h>
#include <android/log.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <string>

static std::string s_root;
static FILE* s_logf = nullptr;
static int s_log_pipe[2] = { -1, -1 };

static void* log_pump(void*)
{
    char buf[4096];
    std::string line;
    for (;;) {
        const ssize_t n = read(s_log_pipe[0], buf, sizeof buf);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            break;
        }
        if (s_logf) { fwrite(buf, 1, (size_t)n, s_logf); fflush(s_logf); }
        for (ssize_t i = 0; i < n; i++) {
            if (buf[i] == '\n') {
                __android_log_write(ANDROID_LOG_INFO, "inFAMOUS", line.c_str());
                line.clear();
            } else if (line.size() < 2000) {
                line.push_back(buf[i]);
            }
        }
    }
    return nullptr;
}

/* stdout and stderr go nowhere in an app: send both through a pipe to logcat
 * and to <root>/log/game-last.log (the previous one is kept as -prev). */
static void log_start(void)
{
    const std::string dir = s_root + "/log";
    mkdir(dir.c_str(), 0755);
    const std::string last = dir + "/game-last.log";
    rename(last.c_str(), (dir + "/game-prev.log").c_str());
    s_logf = fopen(last.c_str(), "w");
    if (pipe(s_log_pipe) != 0) return;
    setvbuf(stdout, nullptr, _IOLBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    dup2(s_log_pipe[1], STDOUT_FILENO);
    dup2(s_log_pipe[1], STDERR_FILENO);
    pthread_t th;
    pthread_create(&th, nullptr, log_pump, nullptr);
    pthread_detach(th);
}

static void mkdirs(const std::string& path)
{
    size_t i = 0;
    while (i <= path.size()) {
        const size_t j = path.find('/', i);
        const std::string cur = path.substr(0, j == std::string::npos ? path.size() : j);
        if (!cur.empty()) mkdir(cur.c_str(), 0755);
        if (j == std::string::npos) break;
        i = j + 1;
    }
}

static bool exists(const std::string& p)
{
    struct stat st;
    return stat(p.c_str(), &st) == 0;
}


/* ---------------------------------------------------------------------------
 * 30 fps help from the Resistance port (res_android.cpp):
 *
 * Adreno turbo: KGSL_PROP_PWRCTRL on /dev/kgsl-3d0 holds the GPU clocks up
 * while the game is in front, so the governor does not drop them between
 * submits; normal power control comes back in the background and at exit.
 * After libadrenotools (BSD-2-Clause) and soyjxck/dod3-recomp (MIT).
 * INFAMOUS1_ADRENO_TURBO=0 turns it off.
 *
 * ADPF (APerformanceHint, Android 13+): the threads that make a frame (the
 * guest's main thread, the frame clock that walks the FIFO, the present
 * thread) form one hint session with a 33.3 ms target, and every present
 * reports how long the frame took, so the scheduler keeps them on big cores
 * at the clocks a 30 fps frame needs. Symbols resolved at run time from
 * libandroid.so, as in soyjxck/dod3-recomp (src/os/android/adpf.cpp, MIT,
 * Copyright (c) 2026 soyjxck and the dod3-recomp contributors).
 * INFAMOUS1_ADPF=0 turns it off.
 * -----------------------------------------------------------------------*/
#define I1_KGSL_IOC_TYPE     0x09
#define I1_KGSL_PROP_PWRCTRL 0xE
struct i1_kgsl_prop { unsigned int type; void* value; size_t sizebytes; };
#define I1_IOCTL_KGSL_SETPROPERTY _IOW(I1_KGSL_IOC_TYPE, 0x32, struct i1_kgsl_prop)

static int s_turbo_active = 0;

static bool env_off(const char* name)
{
    const char* e = getenv(name);
    return e && (strcmp(e, "0") == 0 || strcasecmp(e, "off") == 0);
}

extern "C" void infamous1_android_set_turbo(int enable)
{
    if (enable && env_off("INFAMOUS1_ADRENO_TURBO")) return;
    const int fd = open("/dev/kgsl-3d0", O_RDWR | O_CLOEXEC);
    if (fd < 0) return;
    uint32_t pwrctrl = enable ? 0u : 1u;   /* 0: no idle power control (clocks held up) */
    struct i1_kgsl_prop prop = { I1_KGSL_PROP_PWRCTRL, &pwrctrl, sizeof pwrctrl };
    const int rc = ioctl(fd, I1_IOCTL_KGSL_SETPROPERTY, &prop);
    close(fd);
    const int want = enable ? 1 : 0;
    if (rc == 0 && __atomic_exchange_n(&s_turbo_active, want, __ATOMIC_ACQ_REL) != want)
        printf("[android] Adreno turbo %s\n", enable ? "on" : "off");
    else if (rc != 0 && enable) {
        static int said;
        if (!said) { said = 1; printf("[android] Adreno turbo not available (errno %d)\n", errno); }
    }
}

struct APerformanceHintManager;
struct APerformanceHintSession;

namespace {

constexpr int kAdpfMaxTids = 32;

struct AdpfApi {
    APerformanceHintManager* (*getManager)(void) = nullptr;
    APerformanceHintSession* (*createSession)(APerformanceHintManager*, const int32_t*, size_t, int64_t) = nullptr;
    int64_t (*getPreferredUpdateRateNanos)(APerformanceHintManager*) = nullptr;
    int (*updateTargetWorkDuration)(APerformanceHintSession*, int64_t) = nullptr;
    int (*reportActualWorkDuration)(APerformanceHintSession*, int64_t) = nullptr;
    void (*closeSession)(APerformanceHintSession*) = nullptr;
    int (*setThreads)(APerformanceHintSession*, const pid_t*, size_t) = nullptr;
};

std::mutex s_adpf_mu;
void* s_adpf_lib = nullptr;
AdpfApi s_adpf;
APerformanceHintManager* s_adpf_mgr = nullptr;
APerformanceHintSession* s_adpf_sess = nullptr;
bool s_adpf_tried = false, s_adpf_down = false;
int32_t s_adpf_tids[kAdpfMaxTids];
int s_adpf_ntids = 0;
int64_t s_adpf_rate_ns = 0, s_adpf_target_ns = 0, s_adpf_last_ns = 0, s_adpf_pending_ns = 0;

int64_t mono_ns()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

void adpf_prune_locked()
{
    const pid_t pid = getpid();
    int keep = 0;
    for (int i = 0; i < s_adpf_ntids; i++)
        if (syscall(SYS_tgkill, pid, (pid_t)s_adpf_tids[i], 0) == 0) s_adpf_tids[keep++] = s_adpf_tids[i];
    s_adpf_ntids = keep;
}

void adpf_init_locked()
{
    s_adpf_tried = true;
    if (env_off("INFAMOUS1_ADPF")) { fprintf(stderr, "[adpf] off (INFAMOUS1_ADPF)\n"); return; }
    s_adpf_lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    if (!s_adpf_lib) return;
#define I1_SYM(field, name) s_adpf.field = reinterpret_cast<decltype(s_adpf.field)>(dlsym(s_adpf_lib, name))
    I1_SYM(getManager, "APerformanceHint_getManager");
    I1_SYM(createSession, "APerformanceHint_createSession");
    I1_SYM(getPreferredUpdateRateNanos, "APerformanceHint_getPreferredUpdateRateNanos");
    I1_SYM(updateTargetWorkDuration, "APerformanceHint_updateTargetWorkDuration");
    I1_SYM(reportActualWorkDuration, "APerformanceHint_reportActualWorkDuration");
    I1_SYM(closeSession, "APerformanceHint_closeSession");
    I1_SYM(setThreads, "APerformanceHint_setThreads");
#undef I1_SYM
    if (!s_adpf.getManager || !s_adpf.createSession || !s_adpf.getPreferredUpdateRateNanos ||
        !s_adpf.updateTargetWorkDuration || !s_adpf.reportActualWorkDuration || !s_adpf.closeSession ||
        !(s_adpf_mgr = s_adpf.getManager())) {
        dlclose(s_adpf_lib); s_adpf_lib = nullptr; s_adpf = {};
        fprintf(stderr, "[adpf] not available on this device\n");
        return;
    }
    s_adpf_rate_ns = s_adpf.getPreferredUpdateRateNanos(s_adpf_mgr);
}

void adpf_drop_session_locked(const char* op, int rc)
{
    fprintf(stderr, "[adpf] %s failed (%d); new session next frame\n", op, rc);
    if (s_adpf_sess) s_adpf.closeSession(s_adpf_sess);
    s_adpf_sess = nullptr;
    s_adpf_target_ns = s_adpf_last_ns = s_adpf_pending_ns = 0;
}

}  // namespace

/* Also called by the toolkit's present thread (a weak symbol there). */
extern "C" void ps3_android_adpf_register_thread(int32_t tid)
{
    if (tid <= 0) return;
    std::lock_guard<std::mutex> lk(s_adpf_mu);
    if (s_adpf_down) return;
    for (int i = 0; i < s_adpf_ntids; i++) if (s_adpf_tids[i] == tid) return;
    if (s_adpf_ntids >= kAdpfMaxTids) adpf_prune_locked();
    if (s_adpf_ntids >= kAdpfMaxTids) return;
    s_adpf_tids[s_adpf_ntids++] = tid;
    if (s_adpf_sess && s_adpf.setThreads) {
        adpf_prune_locked();
        pid_t pids[kAdpfMaxTids];
        for (int i = 0; i < s_adpf_ntids; i++) pids[i] = (pid_t)s_adpf_tids[i];
        s_adpf.setThreads(s_adpf_sess, pids, (size_t)s_adpf_ntids);
    }
}

extern "C" void infamous1_android_register_thread(void)
{
    ps3_android_adpf_register_thread((int32_t)syscall(SYS_gettid));
}

/* ---------------------------------------------------------------------------
 * Thread placement.
 *
 * The frame is bound by one thread: the guest's main PPU thread (simpleperf,
 * off-CPU included -- every other thread waits on it at some point). Left to
 * the scheduler it ran only 43% of the time on the prime core and ~22% on the
 * two 2.0 GHz in-order cores, shuffled between them by the ten-odd SPU, RSX
 * and audio threads that are busy at the same time. So:
 *   - the main PPU thread gets the fastest core(s) (the highest max frequency),
 *   - every other thread of ours is kept OFF those cores, so nothing queues
 *     behind the main thread there,
 *   - the audio threads go to the slowest cores, where they cost nothing.
 * The same idea as Heavenly Sword's port (hs_android.cpp). A placer thread
 * rescans /proc/self/task every 2 s, since guest threads come and go.
 * INFAMOUS1_THREAD_PLACE=0 turns it off. The main thread may use every core but
 * the slow ones (5.4 fps in the world, against 4.9 on the prime core alone and
 * 4.4 with no placement); INFAMOUS1_MAIN_CPUS=prime keeps it on the prime core.
 * -----------------------------------------------------------------------*/
static std::atomic<int> s_main_ppu_tid{0};
static cpu_set_t s_prime_cpus, s_other_cpus, s_slow_cpus, s_main_cpus;

extern "C" void infamous1_android_main_ppu_thread(void)
{
    s_main_ppu_tid = (int)syscall(SYS_gettid);
    prctl(PR_SET_NAME, "ppu main", 0, 0, 0);
}

static bool place_init(void)
{
    if (const char* e = getenv("INFAMOUS1_THREAD_PLACE"); e && *e == '0') return false;
    long freq[64];
    int n = 0;
    long lo = 0, hi = 0;
    for (; n < 64; n++) {
        char path[96];
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", n);
        FILE* f = fopen(path, "r");
        if (!f) break;
        if (fscanf(f, "%ld", &freq[n]) != 1) freq[n] = 0;
        fclose(f);
        if (!lo || freq[n] < lo) lo = freq[n];
        if (freq[n] > hi) hi = freq[n];
    }
    if (n < 3 || lo == hi) return false;
    CPU_ZERO(&s_prime_cpus); CPU_ZERO(&s_other_cpus); CPU_ZERO(&s_slow_cpus); CPU_ZERO(&s_main_cpus);
    for (int i = 0; i < n; i++) {
        if (freq[i] == hi) CPU_SET(i, &s_prime_cpus); else CPU_SET(i, &s_other_cpus);
        if (freq[i] == lo) CPU_SET(i, &s_slow_cpus); else CPU_SET(i, &s_main_cpus);
    }
    if (CPU_COUNT(&s_other_cpus) < 2) return false;   /* nothing left for the rest */
    const char* m = getenv("INFAMOUS1_MAIN_CPUS");
    const bool prime_only = m && !strcmp(m, "prime");
    if (prime_only) s_main_cpus = s_prime_cpus;
    /* Where the other threads (the SPUs) run, INFAMOUS1_REST_CPUS: unset, every
     * core but the prime one(s); "all", every core; "fast", every core but the
     * slow ones, prime included; "noslow", neither prime nor slow. Once the
     * main thread spends half its frame waiting on the SPU jobs, the busiest
     * SPU thread may be the one the prime core is for, and an SPU thread on a
     * 2 GHz little core holds the frame back (Lost Odyssey's Android port
     * moved its game threads off those cores: fewer stutters once hot). */
    if (const char* r = getenv("INFAMOUS1_REST_CPUS"); r && *r) {
        const bool all = !strcmp(r, "all"), fast = !strcmp(r, "fast"), noslow = !strcmp(r, "noslow");
        if (all || fast || noslow) {
            CPU_ZERO(&s_other_cpus);
            for (int i = 0; i < n; i++) {
                const bool is_prime = freq[i] == hi, is_slow = freq[i] == lo;
                if (all || (fast && !is_slow) || (noslow && !is_prime && !is_slow)) CPU_SET(i, &s_other_cpus);
            }
        }
    }
    fprintf(stderr, "[android] thread placement: main PPU thread on %d core(s) (%s, %ld MHz), "
                    "the rest on %d, audio on %d slow core(s) at %ld MHz\n",
            CPU_COUNT(&s_main_cpus), prime_only ? "prime" : "all fast", hi / 1000,
            CPU_COUNT(&s_other_cpus), CPU_COUNT(&s_slow_cpus), lo / 1000);
    return true;
}

static void* place_loop(void*)
{
    prctl(PR_SET_NAME, "placer", 0, 0, 0);
    enum { MAXT = 1024 };
    static int done[MAXT];
    int ndone = 0, main_done = 0;
    for (;;) {
        DIR* d = opendir("/proc/self/task");
        if (d) {
            while (dirent* e = readdir(d)) {
                const int tid = atoi(e->d_name);
                if (tid <= 0) continue;
                const int main_tid = s_main_ppu_tid.load();
                if (tid == main_tid) {
                    if (main_done != tid && sched_setaffinity(tid, sizeof s_main_cpus, &s_main_cpus) == 0) {
                        main_done = tid;
                        fprintf(stderr, "[android] thread placement: %d 'ppu main' -> main cores\n", tid);
                    }
                    continue;
                }
                bool seen = false;
                for (int i = 0; i < ndone && !seen; i++) seen = done[i] == tid;
                if (seen) continue;
                char path[64], comm[32] = "";
                snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
                if (FILE* f = fopen(path, "r")) {
                    if (!fgets(comm, sizeof comm, f)) comm[0] = 0;
                    fclose(f);
                }
                comm[strcspn(comm, "\n")] = 0;
                const bool audio = strstr(comm, "Audio") || strstr(comm, "audio");
                const cpu_set_t* set = audio ? &s_slow_cpus : &s_other_cpus;
                if (ndone < MAXT) done[ndone++] = tid;
                sched_setaffinity(tid, sizeof *set, set);
            }
            closedir(d);
        }
        sleep(2);
    }
    return nullptr;
}

/* -------------------------------------------------------------------------
 * Profile-guided optimisation (android/build.sh INFAMOUS1_PGO=gen): Android
 * ends an app by killing it, so the profile runtime's exit hook never runs.
 * This thread writes the counters itself, to <root>/pgo/infamous1.profraw,
 * every INFAMOUS1_PGO_DUMP_SEC (default 60) seconds -- each write has
 * everything since start, so pulling the file at any point gets the latest.
 * -----------------------------------------------------------------------*/
#if defined(INFAMOUS1_PGO_GEN)
extern "C" int __llvm_profile_write_file(void);
extern "C" void __llvm_profile_set_filename(const char*);
static void* pgo_loop(void*)
{
    prctl(PR_SET_NAME, "pgo dump", 0, 0, 0);
    const char* e = getenv("INFAMOUS1_PGO_DUMP_SEC");
    const int sec = e && atoi(e) > 0 ? atoi(e) : 60;
    static std::string path = s_root + "/pgo/infamous1.profraw";
    mkdirs(s_root + "/pgo");
    __llvm_profile_set_filename(path.c_str());
    for (int n = 1;; n++) {
        sleep(sec);
        const int rc = __llvm_profile_write_file();
        fprintf(stderr, "[android] pgo: profile #%d written to %s (rc=%d)\n", n, path.c_str(), rc);
    }
    return nullptr;
}
static void pgo_start(void)
{
    pthread_t t;
    if (pthread_create(&t, nullptr, pgo_loop, nullptr) == 0) pthread_detach(t);
}
#else
static void pgo_start(void) {}
#endif

static void place_start(void)
{
    if (!place_init()) return;
    pthread_t t;
    if (pthread_create(&t, nullptr, place_loop, nullptr) == 0) pthread_detach(t);
}

/* One frame of `actual_ns` against a `target_ns` budget. */
extern "C" void infamous1_android_adpf_frame(int64_t target_ns, int64_t actual_ns)
{
    std::lock_guard<std::mutex> lk(s_adpf_mu);
    if (s_adpf_down) return;
    if (!s_adpf_tried) adpf_init_locked();
    if (!s_adpf_mgr) return;
    if (!s_adpf_sess) {
        adpf_prune_locked();
        if (s_adpf_ntids <= 0) return;
        s_adpf_sess = s_adpf.createSession(s_adpf_mgr, s_adpf_tids, (size_t)s_adpf_ntids, target_ns);
        if (!s_adpf_sess) {
            fprintf(stderr, "[adpf] createSession failed for %d threads\n", s_adpf_ntids);
            s_adpf_mgr = nullptr;
            return;
        }
        s_adpf_target_ns = target_ns;
        s_adpf_last_ns = s_adpf_pending_ns = 0;
        fprintf(stderr, "[adpf] session started (%d threads, target %.1f ms)\n",
                s_adpf_ntids, (double)target_ns / 1e6);
    }
    if (target_ns != s_adpf_target_ns) {
        const int rc = s_adpf.updateTargetWorkDuration(s_adpf_sess, target_ns);
        if (rc) { adpf_drop_session_locked("updateTargetWorkDuration", rc); return; }
        s_adpf_target_ns = target_ns;
    }
    if (actual_ns < 100000LL) actual_ns = 100000LL;
    if (actual_ns > 250000000LL) actual_ns = 250000000LL;
    const int64_t now = mono_ns();
    /* No faster than the rate the framework asks for; the worst frame between. */
    if (s_adpf_rate_ns > 0 && s_adpf_last_ns > 0 && now - s_adpf_last_ns < s_adpf_rate_ns * 3 / 4) {
        if (actual_ns > s_adpf_pending_ns) s_adpf_pending_ns = actual_ns;
        return;
    }
    if (s_adpf_pending_ns > actual_ns) actual_ns = s_adpf_pending_ns;
    s_adpf_pending_ns = 0;
    const int rc = s_adpf.reportActualWorkDuration(s_adpf_sess, actual_ns);
    if (rc) { adpf_drop_session_locked("reportActualWorkDuration", rc); return; }
    s_adpf_last_ns = now;
}

/* Every present: the time since the previous one is the frame. */
extern "C" void infamous1_android_frame_presented(void)
{
    static int64_t prev;
    const int64_t now = mono_ns();
    if (prev && now - prev < 250000000LL) infamous1_android_adpf_frame(33333333LL, now - prev);
    prev = now;
}

static void adpf_reset_clock(void)
{
    std::lock_guard<std::mutex> lk(s_adpf_mu);
    s_adpf_target_ns = s_adpf_last_ns = s_adpf_pending_ns = 0;
}

static void perf_shutdown(void)
{
    infamous1_android_set_turbo(0);
    std::lock_guard<std::mutex> lk(s_adpf_mu);
    if (s_adpf_down) return;
    s_adpf_down = true;
    if (s_adpf_sess) s_adpf.closeSession(s_adpf_sess);
    s_adpf_sess = nullptr;
    s_adpf_mgr = nullptr;
}

static int lifecycle_watch(void*, SDL_Event* ev)
{
    if (!ev) return 1;
    switch (ev->type) {
    case SDL_APP_WILLENTERBACKGROUND:
    case SDL_APP_TERMINATING:
        infamous1_android_set_turbo(0);
        adpf_reset_clock();
        break;
    case SDL_APP_DIDENTERFOREGROUND:
        infamous1_android_set_turbo(1);
        adpf_reset_clock();
        break;
    default:
        break;
    }
    return 1;
}

static void set_default(const char* name, const std::string& value)
{
    setenv(name, value.c_str(), 0);
}

/* <root>/env.txt: VAR=value per line, # comments; these override the defaults. */
static void read_env_file(void)
{
    FILE* f = fopen((s_root + "/env.txt").c_str(), "r");
    if (!f) return;
    char line[2048];
    while (fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || !*p) continue;
        char* eq = strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char* v = eq + 1;
        size_t len = strlen(v);
        while (len && (v[len - 1] == '\n' || v[len - 1] == '\r')) v[--len] = 0;
        setenv(p, v, 1);
        printf("[android] env.txt: %s=%s\n", p, v);
    }
    fclose(f);
}

void infamous1_android_setup(int* argc, char*** argv)
{
    (void)argc; (void)argv;
    const char* internal = SDL_AndroidGetInternalStoragePath();
    s_root = internal ? internal : "/data/local/tmp/infamous1";
    if (const char* r = getenv("INFAMOUS1_ROOT"); r && *r) s_root = r;
    mkdirs(s_root);
    log_start();
    printf("[android] root %s\n", s_root.c_str());

    read_env_file();

    const std::string r = s_root;
    const std::string vfs = r + "/vfs";
    mkdirs(vfs);
    mkdirs(r + "/dev_flash");
    mkdirs(r + "/gamedata/dev_hdd0/home/00000001/savedata");
    mkdirs(r + "/cache/spirv");
    mkdirs(r + "/cache/pipeguard");
    mkdirs(r + "/mods");

    /* run.sh's environment, with the app's folders for the Mac's. */
    set_default("PS3_VFS_ROOT", vfs);
    set_default("PS3_HDD0_ROOT", vfs + "/dev_hdd0");
    set_default("PS3_DEV_FLASH", r + "/dev_flash");
    set_default("PS3_TITLE", "inFAMOUS");
    set_default("PS3_BOOT_PATH", "/dev_hdd0/game/NPUA80480/USRDIR/EBOOT.BIN");
    set_default("PS3_GAMEDATA_ROOT", r + "/gamedata");
    set_default("PS3_LANG", "pt");
    set_default("PS3_MODS_DIR", r + "/mods");
    /* RPCS3's patch file (Skip Intro and the others), pushed by push_data.sh. */
    set_default("PS3_PATCH_YML", r + "/patch.yml");
    set_default("PS3_MEM_ALLOC_SIZE", "0x30000000");
    set_default("GCM_SEMA_ACQUIRE", "1");
    set_default("GCM_SEMA_ACQUIRE_MS", "200");
    set_default("GCM_PARK_GRACE_MS", "1000");
    set_default("PS3_VERBOSE", "0");
    if (chdir(r.c_str()) != 0) perror("[android] chdir");

    /* The Vulkan backend with a window and the guest's own programs, as the
     * Resistance and PES ports run it on the same Adreno tablet. */
    set_default("PS3RECOMP_SPIRV_CACHE", r + "/cache/spirv");
    /* Adreno's shader compiler can crash in vkCreateGraphicsPipelines: the
     * pair that killed a run is skipped on the next one. */
    set_default("PS3RECOMP_VK_PIPE_GUARD", r + "/cache/pipeguard");
    set_default("PS3RECOMP_VK_PIPELINE_CACHE", r + "/cache/vk_pipelines.bin");
    set_default("PS3RECOMP_VK_WINDOW", "1");
    set_default("PS3RECOMP_FULLSCREEN", "1");
    set_default("PS3RECOMP_VK_GUEST_PROGRAMS", "1");
    set_default("VK_DRAW_BATCH", "1");
    set_default("PS3RECOMP_RSX_PRESENT_THREAD", "1");
    set_default("PS3RECOMP_ENG_TEXHASH_BACKOFF", "3");
    /* The swapchain at the tablet's own 3504x2190 with 7-8 images is ~245 MB
     * of GPU memory that cannot be swapped, for a 720p game: 1080 lines are
     * plenty (the compositor scales the rest for free) and ~4x less. */
    set_default("PS3RECOMP_VK_SWAPCHAIN_MAX_H", "1080");
    /* No keyboard on a tablet: SDL controllers only. */
    set_default("PAD_NO_KEYBOARD", "1");

    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    /* The tablet's accelerometer is not a pad: SDL would list it as joystick 0. */
    SDL_SetHint(SDL_HINT_ACCELEROMETER_AS_JOYSTICK, "0");

    prctl(PR_SET_TIMERSLACK, 1000UL, 0, 0, 0);
    SDL_AddEventWatch(lifecycle_watch, nullptr);
    atexit(perf_shutdown);
    infamous1_android_set_turbo(1);
    place_start();
    pgo_start();

    static std::string elf = vfs + "/PS3_GAME/USRDIR/EBOOT.elf";
    if (const char* e = getenv("INFAMOUS1_ELF"); e && *e) elf = e;
    if (!exists(elf))
        fprintf(stderr, "[android] %s is missing: push the game with android/push_data.sh\n", elf.c_str());
    static char arg0[] = "Infamous1Recomp";
    static char* av[3] = { arg0, (char*)elf.c_str(), nullptr };
    *argc = 2;
    *argv = av;
}

#endif /* __ANDROID__ */
