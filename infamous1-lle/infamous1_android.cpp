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
#include <sys/resource.h>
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
 * Off by default since 2026-12-22 (see the performance set in
 * infamous1_android_setup); INFAMOUS1_ADRENO_TURBO=1 turns it on.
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

/* Opt-in placement of the other frame threads (all unset by default: the
 * placement above is unchanged). In a 15 s simpleperf run while moving
 * (2026-12-22, p62xm) the FIFO thread -- the one that bounds the frame, 77% on
 * CPU plus fence waits -- spent 19% of its time on the two 2.0 GHz cores and
 * changed core ~140 times a second, the prime core was only 52% busy (the
 * main PPU thread, nearly half of it spinning on the SPU jobs), SPU thread 0
 * ran only the audio tasks (66% of a core) and the five job threads spent a
 * third of their time on the 2.0 GHz cores.
 *   INFAMOUS1_RSX_CPUS=<set>        the frame clock (FIFO walk, draws, present)
 *   INFAMOUS1_MAIN_CPUS=<set>       the main PPU thread ("prime" as before)
 *   INFAMOUS1_SPU_CPUS=<set>        the SPU threads
 *   INFAMOUS1_AUDIO_SPU=<n>         SPU thread n of its group is the audio one...
 *   INFAMOUS1_AUDIO_SPU_CPUS=<set>  ...and runs here (default with AUDIO_SPU: slow)
 * <set>: prime | fast (every core but the slow ones) | noslow (neither prime
 * nor slow) | slow | all | a list of core numbers and ranges ("2-6", "0,1,7").
 *   INFAMOUS1_RSX_NICE / INFAMOUS1_MAIN_NICE / INFAMOUS1_SPU_NICE=<-20..19>
 *   INFAMOUS1_ADPF_SPU=1            the SPU threads join the ADPF hint session
 * The threads are also named ("rsx fifo", "spu N") for simpleperf and top. */
enum { I1_MAX_SPU = 16 };
static std::atomic<int> s_rsx_tid{0};
static std::atomic<int> s_spu_tid[I1_MAX_SPU];
static cpu_set_t s_rsx_cpus, s_spu_cpus, s_audio_spu_cpus;
static std::atomic<bool> s_place_ready{false};
static bool s_have_rsx_cpus, s_have_spu_cpus, s_have_audio_spu_cpus;
static int s_audio_spu = -1;
/* INFAMOUS1_AUDIO_HOST_CPUS=<set>: where the host's audio threads run (the
 * cellAudio mixer, the device's callback thread: every thread with "audio" in
 * its name). Unset: with the other threads, on every core but the prime one.
 * "slow" is what they had before: the two 2.0 GHz cores, which the audio SPU
 * thread (85% of one, walking) and rsx-backend now keep busy. The mixer wakes
 * 187 times a second for ~70 us and has to be on time: there, at nice -16, it
 * woke more than 2 ms late up to 95 times in 5 s and up to 10 ms late (run
 * s1), and every late pass is a block the device may not get. It costs 1.4%
 * of a core, so where it runs does not matter to the frame; that an idle
 * core is among its cores does. */
static cpu_set_t s_audio_host_cpus;
static bool s_have_audio_host_cpus;

/* INFAMOUS1_SPU_PLACE_TID=1 (default 0 = as before). inFAMOUS runs two SPU
 * thread groups: 0x1000, the five WWS job workers (the visibility, e8de and
 * Edge jobs the main thread waits on every frame), and 0x1001, one thread
 * (the audio tasks and background jobs). Both have a slot 0, and s_spu_tid[]
 * is indexed by slot, so the second group's slot 0 overwrote the first's:
 * the placer then no longer knew job worker 0 as an SPU thread and gave it
 * the default set, the slow cores included (p991: 58% of its samples on the
 * two 2.0 GHz cores; p9d1: 49%, beside the audio thread -- with
 * INFAMOUS1_AUDIO_SPU=0 both slot-0 threads were "audio"). With this knob
 * every SPU thread is known by its thread id, and INFAMOUS1_AUDIO_SPU=n names
 * slot n of a LATER group only: a thread whose slot an earlier SPU thread
 * already had (group 0x1001's, here); the earlier one is put back on
 * INFAMOUS1_SPU_CPUS at that moment. Scheduling only: what any thread
 * computes is unchanged. */
enum { I1_MAX_SPU_TIDS = 32 };
static std::atomic<int> s_spu_place_tid{-1};
static std::atomic<int> s_spu_all_tid[I1_MAX_SPU_TIDS], s_spu_all_slot[I1_MAX_SPU_TIDS];
static std::atomic<int> s_spu_all_n{0}, s_audio_spu_tid{0};
static bool spu_place_tid_on(void)
{
    int v = s_spu_place_tid.load(std::memory_order_relaxed);
    if (v < 0) {
        const char* e = getenv("INFAMOUS1_SPU_PLACE_TID");
        v = (e && *e == '1') ? 1 : 0;
        s_spu_place_tid.store(v, std::memory_order_relaxed);
    }
    return v != 0;
}

static void nice_self(const char* knob)
{
    const char* e = getenv(knob);
    if (!e || !*e) return;
    const int n = atoi(e);
    if (n < -20 || n > 19) return;
    const int tid = (int)syscall(SYS_gettid);
    if (setpriority(PRIO_PROCESS, (id_t)tid, n) != 0)
        fprintf(stderr, "[android] %s=%d refused (errno %d)\n", knob, n, errno);
    else
        fprintf(stderr, "[android] thread %d nice %d (%s)\n", tid, n, knob);
}

/* The set a known thread asked for, or null: the placer's default applies. */
static const cpu_set_t* place_special(int tid, const char** what)
{
    if (!s_place_ready.load(std::memory_order_acquire)) return nullptr;
    if (tid == s_rsx_tid.load(std::memory_order_relaxed)) {
        *what = "rsx fifo";
        return s_have_rsx_cpus ? &s_rsx_cpus : nullptr;
    }
    if (spu_place_tid_on()) {                           /* INFAMOUS1_SPU_PLACE_TID (above) */
        int n = s_spu_all_n.load(std::memory_order_acquire);
        if (n > I1_MAX_SPU_TIDS) n = I1_MAX_SPU_TIDS;
        for (int k = 0; k < n; k++) {
            if (tid != s_spu_all_tid[k].load(std::memory_order_relaxed)) continue;
            if (tid == s_audio_spu_tid.load(std::memory_order_relaxed) && s_have_audio_spu_cpus) {
                *what = "audio spu"; return &s_audio_spu_cpus;
            }
            *what = "spu";
            return s_have_spu_cpus ? &s_spu_cpus : nullptr;
        }
        return nullptr;
    }
    for (int i = 0; i < I1_MAX_SPU; i++) {
        if (tid != s_spu_tid[i].load(std::memory_order_relaxed)) continue;
        if (i == s_audio_spu && s_have_audio_spu_cpus) { *what = "audio spu"; return &s_audio_spu_cpus; }
        *what = "spu";
        return s_have_spu_cpus ? &s_spu_cpus : nullptr;
    }
    return nullptr;
}

static void place_self(void)
{
    const int tid = (int)syscall(SYS_gettid);
    const char* what = "";
    if (const cpu_set_t* set = place_special(tid, &what)) {
        if (sched_setaffinity(tid, sizeof *set, set) == 0)
            fprintf(stderr, "[android] thread placement: %d '%s' -> %d core(s)\n", tid, what, CPU_COUNT(set));
    }
}

extern "C" void infamous1_android_main_ppu_thread(void)
{
    s_main_ppu_tid = (int)syscall(SYS_gettid);
    prctl(PR_SET_NAME, "ppu main", 0, 0, 0);
    nice_self("INFAMOUS1_MAIN_NICE");
}

/* The frame clock (main.cpp): the thread that walks the FIFO and presents. */
extern "C" void infamous1_android_rsx_thread(void)
{
    s_rsx_tid = (int)syscall(SYS_gettid);
    prctl(PR_SET_NAME, "rsx fifo", 0, 0, 0);
    nice_self("INFAMOUS1_RSX_NICE");
    place_self();
}

/* Called by the toolkit at the start of each SPU host thread (a weak symbol
 * in runtime/syscalls/lv2_register.c); `index` is its slot in the group. */
extern "C" void ps3_android_spu_thread_started(uint32_t index)
{
    const int tid = (int)syscall(SYS_gettid);
    char name[16];
    snprintf(name, sizeof name, "spu %u", index);
    prctl(PR_SET_NAME, name, 0, 0, 0);
    if (spu_place_tid_on()) {                           /* INFAMOUS1_SPU_PLACE_TID */
        /* a group's threads start at once: the look and the record, as one */
        static std::atomic<int> s_reg_lock{0};
        while (s_reg_lock.exchange(1, std::memory_order_acquire)) sched_yield();
        bool later = false;                             /* an earlier SPU thread had this slot */
        int n = s_spu_all_n.load(std::memory_order_acquire);
        if (n > I1_MAX_SPU_TIDS) n = I1_MAX_SPU_TIDS;
        for (int k = 0; k < n; k++) later |= s_spu_all_slot[k].load(std::memory_order_relaxed) == (int)index;
        if (later && (int)index == s_audio_spu) s_audio_spu_tid.store(tid, std::memory_order_relaxed);
        if (n < I1_MAX_SPU_TIDS) {
            s_spu_all_tid[n].store(tid, std::memory_order_relaxed);
            s_spu_all_slot[n].store((int)index, std::memory_order_relaxed);
            s_spu_all_n.store(n + 1, std::memory_order_release);
        }
        s_reg_lock.store(0, std::memory_order_release);
        if (later && (int)index == s_audio_spu) {
            /* the earlier thread(s) of this slot are job workers: back on the SPU set */
            for (int k = 0; k < n && s_have_spu_cpus; k++) {
                const int et = s_spu_all_tid[k].load(std::memory_order_relaxed);
                if (et > 0 && s_spu_all_slot[k].load(std::memory_order_relaxed) == (int)index &&
                    sched_setaffinity(et, sizeof s_spu_cpus, &s_spu_cpus) == 0)
                    fprintf(stderr, "[android] thread placement: %d 'spu' -> %d core(s) (slot %u of an earlier group, INFAMOUS1_SPU_PLACE_TID)\n",
                            et, CPU_COUNT(&s_spu_cpus), index);
            }
        }
    } else if (index < I1_MAX_SPU) s_spu_tid[index] = tid;
    nice_self("INFAMOUS1_SPU_NICE");
    place_self();
    if (const char* e = getenv("INFAMOUS1_ADPF_SPU"); e && *e == '1')
        ps3_android_adpf_register_thread((int32_t)tid);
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
    /* <set> (see above) into `out`; false, and `out` untouched, when the knob
     * is unset, not understood or names no core of this device. */
    auto parse_set = [&](const char* knob, cpu_set_t* out) -> bool {
        const char* e = getenv(knob);
        if (!e || !*e) return false;
        cpu_set_t set;
        CPU_ZERO(&set);
        const bool all = !strcmp(e, "all"), prime = !strcmp(e, "prime"), fast = !strcmp(e, "fast"),
                   noslow = !strcmp(e, "noslow"), slow = !strcmp(e, "slow");
        if (all || prime || fast || noslow || slow) {
            for (int i = 0; i < n; i++) {
                const bool is_prime = freq[i] == hi, is_slow = freq[i] == lo;
                if (all || (prime && is_prime) || (fast && !is_slow) || (noslow && !is_prime && !is_slow) ||
                    (slow && is_slow))
                    CPU_SET(i, &set);
            }
        } else {
            for (const char* q = e; *q;) {
                char* end;
                const long a = strtol(q, &end, 10);
                if (end == q) { CPU_ZERO(&set); break; }
                long b = a;
                if (*end == '-') { const char* r = end + 1; b = strtol(r, &end, 10); if (end == r) { CPU_ZERO(&set); break; } }
                for (long c = a; c <= b; c++) if (c >= 0 && c < n) CPU_SET((int)c, &set);
                if (*end == ',') end++;
                else if (*end) { CPU_ZERO(&set); break; }
                q = end;
            }
        }
        if (CPU_COUNT(&set) == 0) {
            fprintf(stderr, "[android] thread placement: %s=%s not understood, ignored\n", knob, e);
            return false;
        }
        *out = set;
        fprintf(stderr, "[android] thread placement: %s=%s -> %d core(s)\n", knob, e, CPU_COUNT(&set));
        return true;
    };
    if (!prime_only) parse_set("INFAMOUS1_MAIN_CPUS", &s_main_cpus);
    s_have_rsx_cpus = parse_set("INFAMOUS1_RSX_CPUS", &s_rsx_cpus);
    s_have_spu_cpus = parse_set("INFAMOUS1_SPU_CPUS", &s_spu_cpus);
    if (const char* a = getenv("INFAMOUS1_AUDIO_SPU"); a && *a >= '0' && *a <= '9') {
        s_audio_spu = atoi(a);
        s_audio_spu_cpus = s_slow_cpus;
        parse_set("INFAMOUS1_AUDIO_SPU_CPUS", &s_audio_spu_cpus);
        s_have_audio_spu_cpus = true;
    }
    s_have_audio_host_cpus = parse_set("INFAMOUS1_AUDIO_HOST_CPUS", &s_audio_host_cpus);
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
    s_place_ready.store(true, std::memory_order_release);
    return true;
}

/* INFAMOUS1_SCHEDSTAT=1: every 10 s, for each thread that ran more than 2% of
 * the period, how the scheduler treated it (/proc/self/task/<tid>/schedstat
 * and status): the share of the period it ran, the share it sat RUNNABLE on a
 * run queue waiting for a core, how many times it gave the core up by itself
 * (voluntary: a futex, a sleep) and how many times it was taken off it
 * (involuntary: preempted), the core it ran on last and the cores it may use.
 * Then which cores are online / isolated and each cpufreq policy's current
 * frequency and ceiling (thermal throttling lowers the ceiling). A sampling
 * profile cannot tell a thread that is blocked from one that is runnable and
 * not getting a core; this can. Read-only. */
static bool read_small(const char* path, char* buf, size_t cap)
{
    buf[0] = 0;
    FILE* f = fopen(path, "r");
    if (!f) return false;
    const size_t n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = 0;
    return n > 0;
}
static void schedstat_report(double period_s)
{
    struct Prev { int tid; unsigned long long run, wait, slices, vol, invol; };
    enum { MAXP = 512 };
    static Prev prev[MAXP];
    static int nprev = 0;
    static bool first = true;
    DIR* d = opendir("/proc/self/task");
    if (!d) return;
    if (!first) fprintf(stderr, "[sched] ---- last %.1f s ----\n", period_s);
    while (dirent* e = readdir(d)) {
        const int tid = atoi(e->d_name);
        if (tid <= 0) continue;
        char path[80], buf[2048];
        unsigned long long run = 0, wait = 0, slices = 0, vol = 0, invol = 0;
        snprintf(path, sizeof path, "/proc/self/task/%d/schedstat", tid);
        const bool have_ss = read_small(path, buf, sizeof buf) && sscanf(buf, "%llu %llu %llu", &run, &wait, &slices) == 3;
        snprintf(path, sizeof path, "/proc/self/task/%d/status", tid);
        if (read_small(path, buf, sizeof buf)) {
            static const char kv[] = "\nvoluntary_ctxt_switches:", kn[] = "\nnonvoluntary_ctxt_switches:";
            if (const char* q = strstr(buf, kv)) vol = strtoull(q + sizeof kv - 1, nullptr, 10);
            if (const char* q = strstr(buf, kn)) invol = strtoull(q + sizeof kn - 1, nullptr, 10);
        }
        Prev* pv = nullptr;
        for (int i = 0; i < nprev && !pv; i++) if (prev[i].tid == tid) pv = &prev[i];
        if (!pv && nprev < MAXP) { pv = &prev[nprev++]; *pv = Prev{ tid, run, wait, slices, vol, invol }; continue; }
        if (!pv) continue;
        const double run_pct = (double)(run - pv->run) / 1e7 / period_s, wait_pct = (double)(wait - pv->wait) / 1e7 / period_s;
        if (!first && (run_pct >= 2.0 || wait_pct >= 2.0)) {
            char comm[32] = "", st[1024]; int cpu = -1;
            snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
            read_small(path, comm, sizeof comm); comm[strcspn(comm, "\n")] = 0;
            snprintf(path, sizeof path, "/proc/self/task/%d/stat", tid);
            if (read_small(path, st, sizeof st)) {
                /* field 39 (processor), counted after the ")" that ends comm */
                const char* q = strrchr(st, ')');
                for (int f = 2; q && f < 39; f++) q = strchr(q + 1, ' ');
                if (q) cpu = atoi(q + 1);
            }
            cpu_set_t set; CPU_ZERO(&set);
            unsigned mask = 0;
            if (sched_getaffinity(tid, sizeof set, &set) == 0)
                for (int c = 0; c < 32; c++) if (CPU_ISSET(c, &set)) mask |= 1u << c;
            fprintf(stderr, "[sched] %5d %-15s run=%5.1f%% runnable-waiting=%5.1f%%%s slices/s=%-6.0f voluntary/s=%-6.0f involuntary/s=%-6.0f last-cpu=%d allowed=0x%X%s\n",
                    tid, comm, run_pct, wait_pct, have_ss ? "" : " (no schedstat)",
                    (double)(slices - pv->slices) / period_s, (double)(vol - pv->vol) / period_s,
                    (double)(invol - pv->invol) / period_s, cpu, mask, tid == s_main_ppu_tid.load() ? " <- main PPU" : "");
        }
        *pv = Prev{ tid, run, wait, slices, vol, invol };
    }
    closedir(d);
    if (!first) {
        char a[256], b[256], line[512]; int p = 0;
        read_small("/sys/devices/system/cpu/online", a, sizeof a);   a[strcspn(a, "\n")] = 0;
        if (!read_small("/sys/devices/system/cpu/isolated", b, sizeof b)) snprintf(b, sizeof b, "?");
        b[strcspn(b, "\n")] = 0;
        line[0] = 0;
        for (int c = 0; c < 16; c++) {
            char cur[64], max[64], path[96];
            snprintf(path, sizeof path, "/sys/devices/system/cpu/cpufreq/policy%d/scaling_cur_freq", c);
            if (!read_small(path, cur, sizeof cur)) continue;
            snprintf(path, sizeof path, "/sys/devices/system/cpu/cpufreq/policy%d/scaling_max_freq", c);
            if (!read_small(path, max, sizeof max)) snprintf(max, sizeof max, "0");
            p += snprintf(line + p, sizeof line - (size_t)p, " %d:%ld/%ld", c, atol(cur) / 1000, atol(max) / 1000);
            if (p >= (int)sizeof line - 32) break;
        }
        fprintf(stderr, "[sched] cpus online=%s isolated=%s | policy:cur/max MHz%s\n", a, b, line);
        fflush(stderr);
    }
    first = false;
}

static void* place_loop(void*)
{
    prctl(PR_SET_NAME, "placer", 0, 0, 0);
    bool schedstat = false;
    if (const char* e = getenv("INFAMOUS1_SCHEDSTAT"); e && *e == '1') schedstat = true;
    int ss_tick = 0;
    struct timespec ss_t0;
    clock_gettime(CLOCK_MONOTONIC, &ss_t0);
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
                const cpu_set_t* set = audio ? (s_have_audio_host_cpus ? &s_audio_host_cpus : &s_other_cpus)
                                     : &s_other_cpus;
                /* A thread with a set of its own (INFAMOUS1_RSX_CPUS and the
                 * like; none by default). */
                const char* what = "";
                if (const cpu_set_t* own = place_special(tid, &what)) set = own;
                if (ndone < MAXT) done[ndone++] = tid;
                sched_setaffinity(tid, sizeof *set, set);
                if (audio)
                    fprintf(stderr, "[android] thread placement: %d '%s' (host audio) -> %d core(s)\n", tid, comm, CPU_COUNT(set));
            }
            closedir(d);
        }
        sleep(2);
        if (schedstat && ++ss_tick >= 5) {
            struct timespec t1;
            clock_gettime(CLOCK_MONOTONIC, &t1);
            schedstat_report((double)(t1.tv_sec - ss_t0.tv_sec) + (double)(t1.tv_nsec - ss_t0.tv_nsec) / 1e9);
            ss_t0 = t1;
            ss_tick = 0;
        }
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

/* INFAMOUS1_ADPF_ACTUAL=cpu: the work reported is the CPU time the busiest
 * thread of the session used since the previous present (CLOCK_THREAD_CPUTIME
 * of each tid, read through its per-thread clock id), not the wall time
 * between presents. Wall time counts every wait on the SPUs and the GPU as
 * work, so below 30 fps it is always over the 33.3 ms target and the session
 * asks for the highest clocks on every thread, forever; the CPU time is what
 * the frame really costs. Default: wall time (as before). */
static int64_t thread_cpu_ns(int32_t tid)
{
    /* MAKE_THREAD_CPUCLOCK(tid, CPUCLOCK_SCHED) from the kernel's posix-timers.h */
    const clockid_t cid = (clockid_t)((~(unsigned)tid << 3) | 6u);
    struct timespec ts;
    if (clock_gettime(cid, &ts) != 0) return -1;
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static int64_t busiest_thread_cpu_delta(void)
{
    enum { N = kAdpfMaxTids };
    static int32_t tids[N];
    static int64_t last[N];
    int32_t cur[N];
    int n;
    {
        std::lock_guard<std::mutex> lk(s_adpf_mu);
        n = s_adpf_ntids;
        for (int i = 0; i < n; i++) cur[i] = s_adpf_tids[i];
    }
    int64_t best = -1;
    for (int i = 0; i < n; i++) {
        const int64_t c = thread_cpu_ns(cur[i]);
        if (c < 0) continue;
        int slot = -1, free_slot = -1;
        for (int j = 0; j < N; j++) {
            if (tids[j] == cur[i]) { slot = j; break; }
            if (!tids[j] && free_slot < 0) free_slot = j;
        }
        if (slot < 0) {
            if (free_slot < 0) continue;
            tids[free_slot] = cur[i];
            last[free_slot] = c;
            continue;
        }
        const int64_t d = c - last[slot];
        last[slot] = c;
        if (d > best) best = d;
    }
    return best;
}

/* Every present: the time since the previous one is the frame. */
extern "C" void infamous1_android_frame_presented(void)
{
    static int64_t prev;
    static int cpu_mode = -1;
    if (cpu_mode < 0) {
        const char* e = getenv("INFAMOUS1_ADPF_ACTUAL");
        cpu_mode = (e && strcasecmp(e, "cpu") == 0) ? 1 : 0;
        if (cpu_mode) fprintf(stderr, "[adpf] actual = CPU time of the busiest session thread\n");
    }
    const int64_t now = mono_ns();
    int64_t actual = now - prev;
    if (cpu_mode) {
        const int64_t c = busiest_thread_cpu_delta();
        if (c > 0) actual = c;
    }
    if (prev && now - prev < 250000000LL) infamous1_android_adpf_frame(33333333LL, actual);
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

/* cellAudio.c: with the direct AAudio stream, stop and restart the device
 * (SDL used to pause its own device here). */
extern "C" void cellAudio_host_pause(int paused);

static int lifecycle_watch(void*, SDL_Event* ev)
{
    if (!ev) return 1;
    switch (ev->type) {
    case SDL_APP_WILLENTERBACKGROUND:
    case SDL_APP_TERMINATING:
        infamous1_android_set_turbo(0);
        adpf_reset_clock();
        cellAudio_host_pause(1);
        break;
    case SDL_APP_DIDENTERFOREGROUND:
        infamous1_android_set_turbo(1);
        adpf_reset_clock();
        cellAudio_host_pause(0);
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

    /* Performance set measured on the SM8735 tablet (720p, draw distance 0.9),
     * same image: ~9.5 fps before these, ~21 fps with them.
     *  - decals that read their own render target use input attachments
     *    instead of copies (259 copies/frame -> 0, GPU 27 -> 7 ms); */
    set_default("PS3RECOMP_ENG_FBFETCH_TC", "1");
    set_default("PS3RECOMP_ENG_FBFETCH_PROJ", "1");
    /*  - submits without a fence wait every 2048 draws, and a packed uniform
     *    ring (a draw owns only the constant bytes it writes) so a frame no
     *    longer fills it: GPU fence waits 8.5-9.8 -> 2.4-3.2 ms a frame,
     *    +2-6% fps at the same clocks (u831/u832 vs o831/o832), clean video
     *    (c85v); */
    set_default("VK_SUB_BATCH_MAX", "2048");
    set_default("VK_UB_PACK", "1");
    set_default("VK_SUB_CMDS", "64");
    set_default("VK_DRAW_BATCH_MAX", "16384");
    /*  - Asynchronous ring batching (VK_BATCH_RING=1, now compatible with
     *    VK_VS_WINDOW / VK_FS_WINDOW / VK_TEX_TABLE / VK_UB_PACK / VK_VB_BASE):
     *    VK_BATCH_RING_DIV=4 + 96 MB UBO ring gives 4 independent 24 MB slices
     *    (instead of 2 halves, which still hit 0.42 blocking ring waits / 4.28 ms
     *    per frame at line 4916 in live tablet logs). VK_BATCH_RING=0 in env.txt
     *    turns it off. */
    set_default("VK_BATCH_RING", "1");
    set_default("VK_BATCH_RING_DIV", "4");
    set_default("VK_EB_UB_MB", "96");
    /*  - the visibility job's two hot leaves in host code (bit-exact,
     *    29M calls checked in game); */
    set_default("INFAMOUS1_CULL_HLE", "1");
    /*  - SPU workers off the prime and 2.0 GHz cores, the RSX thread on any
     *    core but the 2.0 GHz ones (PPU main stays on the prime core). RSX on
     *    "noslow" too measured ~17.6 fps (k70m/t70m/w71m), on "fast" 18.6-21.4
     *    (o70m/s70m), on "prime" alone 20.8 but at 5.45 cores (r70m); */
    set_default("INFAMOUS1_SPU_CPUS", "noslow");
    set_default("INFAMOUS1_RSX_CPUS", "fast");
    /*  - SPU worker 0 runs audio only (~66% of a core in p62xm): move it to
     *    the two otherwise-idle 2.0 GHz slow cores so the four critical-path
     *    SPU workers (cull/Edge/anim) and RSX thread do not contend with it
     *    on the fast mid cores (INFAMOUS1_AUDIO_SPU=-1 in env.txt = off).
     *  - INFAMOUS1_SPU_PLACE_TID=1 tracks every SPU thread by tid instead of
     *    slot so group 0x1001's audio slot 0 no longer overwrites group 0x1000
     *    job worker 0 (which otherwise spent 49-58% of time on 2.0 GHz cores). */
    set_default("INFAMOUS1_AUDIO_SPU", "0");
    set_default("INFAMOUS1_SPU_PLACE_TID", "1");
    /*  - nap in the PPU spin waits instead of burning the core: same or more
     *    fps with less CPU, so less heat and less throttling. */
    set_default("PPU_SPIN_NAP_US", "50");
    /*  - the GPU governor free to scale: the GPU is busy 7-9 ms of a frame,
     *    and pinned clocks only spend the thermal budget the CPU needs
     *    (inF1 t70m: same fps as turbo on; Heavenly Sword: 20.7 -> 26 fps).
     *    INFAMOUS1_ADRENO_TURBO=1 in env.txt brings it back. */
    set_default("INFAMOUS1_ADRENO_TURBO", "0");
    /*  - ADPF told the CPU time the frame really cost (not the wall time,
     *    which counts every wait as work and pins every clock at max), and
     *    50 us of timer slack so the kernel can merge wakeups: j72m 21.8 fps,
     *    worst window 21.1, against 21.4 / 20.2 without (d72m), with the
     *    prime core settling lower. */
    set_default("INFAMOUS1_ADPF_ACTUAL", "cpu");
    set_default("INFAMOUS1_TIMERSLACK_NS", "50000");
    /*  - the main PPU thread's poll of the animation job manager
     *    (func_00287B60, found with Ghidra) naps instead of spinning:
     *    z72m 23.2 fps, worst window 22.4, against 21.4 / 20.2 (d72m). */
    set_default("INFAMOUS1_ANIM_WAIT", "1");
    /*  - FIFO present (wait for the display) instead of MAILBOX, which
     *    Qualcomm's Adreno guide says costs battery and heat. Walking on the
     *    circle route, 2+2 interleaved runs: 22.2 fps and the tablet's skin
     *    +0.65 C per run, against 21.7 fps and +0.9 C (v76c / n76c). The
     *    picture is the same. PS3_VSYNC=0 in env.txt brings MAILBOX back. */
    set_default("PS3_VSYNC", "1");
    /*  - index buffers bound once per command buffer, each draw naming its
     *    range with firstIndex (VK_IB_FIRSTINDEX): with the resident index
     *    lists every draw used to rebind the pool. Same index words read.
     *    Walking route, interleaved pairs: 20.3 / 20.5 fps against 18.1 /
     *    19.8 (i771/i772 vs b771/b772). VK_IB_FIRSTINDEX=0 in env.txt = off. */
    set_default("VK_IB_FIRSTINDEX", "1");
    /*  - RSX thread, from the inFAMOUS 2 port, both exact: an index-cache hit
     *    writes one vertex reference instead of all of them, and a draw
     *    decodes only the texture units whose registers changed (0.28 of 16
     *    a draw). In game: 14.7M draws verified with 0 mismatches, 12M lazy
     *    hits with 0 late writes (v85); RSX CPU per draw about -2% (r851).
     *    PS3RECOMP_ENG_VC_SPARSE stays off: its verify mode caught index
     *    changes the sampled hash missed. */
    set_default("PS3RECOMP_ENG_LAZY_REFS", "1");
    set_default("PS3RECOMP_ENG_TEX_WGEN", "1");
    /*  - FIFO direct register stores, constant-packet fast path (e2c02a9:
     *    36M words verified, 0 mismatches, -48% dispatch cycles/draw) and NEON
     *    8-word SPU-park scan (68fbb39: 1.08M cases, 2.8-3x faster). */
    set_default("GCM_FAST_WALK", "1");
    set_default("GCM_DIRECT_STORE", "1");
    set_default("GCM_SPU_PUT_SCAN", "1");
    set_default("RSX_DSP_CONST_PACKET", "1");
    /*  - Seven exact RSX-thread engine savers (ed04d7a: 312 runs, 0
     *    mismatches) + cross-frame draw state memo (01b4abc: 1260/1260
     *    identical) + consecutive same-draw reuse. */
    set_default("PS3RECOMP_ENG_FP_FAST", "1");
    set_default("PS3RECOMP_ENG_GEOM_MEMO", "1");
    set_default("PS3RECOMP_ENG_VTEX_FAST", "1");
    set_default("PS3RECOMP_ENG_TEX_NOCOPY", "1");
    set_default("PS3RECOMP_ENG_BIND_LEAN", "1");
    set_default("PS3RECOMP_ENG_LAYOUT_MEMO", "1");
    set_default("PS3RECOMP_ENG_SURF_MRU", "1");
    set_default("PS3RECOMP_ENG_STATE_MEMO", "1");
    set_default("PS3RECOMP_ENG_SAME_DRAW", "1");
    /*  - Next-draw software prefetch chain for sink_end (#7) & eng_vc_probe (#8):
     *    pure PRFM hint, warms index/vertex lines ~3 us ahead of the next draw. */
    set_default("PS3RECOMP_ENG_PF_CHAIN", "1");
    /*  - Vulkan backend per-draw memos (864cd45: 36/36 configs, -12..15%
     *    ns/draw), vertex-buffer base offset, framebuffer cache, image pool,
     *    and GPU-driven VS/FS constant windows + multi-draw indirect
     *    (0aa261f: 24.6M draws verified, 8000 random FPs byte-exact). */
    set_default("VK_DC_GEN", "1");
    set_default("VK_DRAW_MEMO", "1");
    set_default("VK_DS_MERGE", "1");
    set_default("VK_VB_BASE", "1");
    set_default("VK_VB_BASE_ALIGN", "960");
    set_default("VK_FB_LAST", "1");
    set_default("VK_IMG_POOL", "1");
    set_default("VK_AB_FRAME", "1");
    set_default("VK_VS_WINDOW", "1");
    set_default("VK_FS_WINDOW", "1");
    set_default("VK_MDI", "1");
    /*  - Bindless texture table (8a4c7b3): one update-after-bind set, the
     *    per-draw texture indices ride with the pixel-constant block, so a
     *    texture change rebinds nothing. tv981: 2.98M draws checked against
     *    the classic set, 0 bad; ABBA t981/t982 21.8/23.3 vs n981/n982
     *    21.7/21.6 fps, fewer cores; mean multi-draw run 7.0 -> 8.9. */
    set_default("VK_TEX_TABLE", "1");
    /*  - SPU native Edge kernels (skinning + vertex-attribute codecs:
     *    1.5-5.1x/call, 320k fuzz 0 mismatches) and spurt v2 / DMA / OVL
     *    runtime fast paths (2112/0 tests, -25% GET+PUT). */
    set_default("INFAMOUS1_EDGE_NATIVE", "all");
    set_default("INFAMOUS1_NATIVE_EDGE", "1");
    set_default("PS3_SPURT", "39");
    set_default("PS3_SPU_DMA_FAST", "1");
    set_default("PS3_SPU_OVL_LEAN", "1");
    /*  - Per-16-byte-line overlay filter (4.2% of job-SPU time; rv9b1: 8.7M
     *    walks/10 s, 91% dropped, 0 verify misses), lean MFC submit (1.8%)
     *    and single-wake futex (7af2e66). The bounded WFE hand-offs
     *    (SPU_CH_WFE_US, PPU_WAIT_WFE_US) stay OFF: ABBA nw9c1/nw9c2 without
     *    them 23.6/23.3 fps, 5.14/5.32 cores, skin 40.7 C vs a9c1/a9c2 with
     *    them 23.0/23.0 fps, 5.67/5.62 cores, skin ~42 C -- more heat, no fps. */
    set_default("PS3_SPU_OVL_LINE", "1");
    set_default("PS3_SPU_MFC_LEAN", "1");
    set_default("PS3_SPU_GET_FENCE_LD", "1");
    set_default("SPU_FLOAT_RZ", "1");
    /*  - PPU main-thread fast paths (8658eb5: ICALL_FAST + 32 KB front cache,
     *    PRX_MEMO, PROF_LAZY, GCM_PUMP_PEEK; ~1.0-1.4 ms/frame) + event-based
     *    futex wait on SPU completion counters. */
    set_default("PS3_PPU_LEAN", "1");
    set_default("PPU_WAIT_FUTEX", "1");
    set_default("PPU_WAIT_FUTEX_WAKE1", "1");
    /*  - Under PPU_WAIT_FUTEX=1 (event-based SPU wake), spinning 50 us before
     *    sleeping burned ~20% of the 3.2 GHz prime core (~39.5k sleeps/10s);
     *    10 us still catches instant completions with ~5x less prime heat. */
    set_default("PPU_SPIN_US", "10");
    /*  - 30 Hz surface frame-rate hint (lets the panel leave 120 Hz for
     *    thermal/power headroom) + 30 fps real-frame cap. */
    set_default("PS3_SURFACE_FPS", "30");
    set_default("PS3_FPS_CAP", "30");

    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    /* The tablet's accelerometer is not a pad: SDL would list it as joystick 0. */
    SDL_SetHint(SDL_HINT_ACCELEROMETER_AS_JOYSTICK, "0");

    /* INFAMOUS1_TIMERSLACK_NS: the timer slack every thread inherits (50000
     * from the performance set above; 1000 is the old 1 us; 0 leaves the
     * kernel's own). A larger slack lets the kernel merge wakeups, which
     * means deeper idle and less heat. */
    {
        long slack = 1000;
        if (const char* e = getenv("INFAMOUS1_TIMERSLACK_NS"); e && *e) slack = atol(e);
        if (slack > 0) prctl(PR_SET_TIMERSLACK, (unsigned long)slack, 0, 0, 0);
        if (slack != 1000) fprintf(stderr, "[android] timer slack %ld ns\n", slack);
    }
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
