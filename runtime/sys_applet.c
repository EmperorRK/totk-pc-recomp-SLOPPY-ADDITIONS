// What the game asks the console it runs on: its mode, focus and messages from the system (nn::oe, nn::applet), and the
// calls that have no meaning on a PC (play reports, parental controls, add-on content). Also the lines in the log that
// tell how far the game's start got.
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "ov.h"
#include "platform/platform.h"

static const char *asked_from(const Cpu *c, char *text, int n) { return ldr_describe(c->x[30] - 4, text, n); }

// ---- the console's mode
enum { UNREAD, DOCKED, HANDHELD };
static _Atomic int mode;                         // one answer for the whole run, the game builds its picture on it
int ov_handheld(void) {
    int m = atomic_load(&mode);
    if (m) return m == HANDHELD;
    const char *want = cfg_value("TOTK_OPERATION_MODE");
    if (strcmp(want, "docked") && strcmp(want, "handheld")) rt_fatal("TOTK_OPERATION_MODE must be docked or handheld, not '%s'", want);
    m = !strcmp(want, "handheld") ? HANDHELD : DOCKED;
    int none = UNREAD;
    if (atomic_compare_exchange_strong(&mode, &none, m)) rt_log("oe: operation mode reported to the game: %s", want);
    return m == HANDHELD;
}

// OperationMode GetOperationMode(): 0 handheld, 1 docked. PerformanceMode GetPerformanceMode(): 0 normal, 1 boost.
static void console_mode(Cpu *c) { ret_x(c, !ov_handheld()); }

static int choice(const Cpu *c, int most, const char *call) {   // the first argument, one of 0 to most
    const int32_t v = (int32_t)arg_x(c, 0);
    if (v < 0 || v > most) rt_fatal("nn::oe::%s: %d", call, v);
    return v;
}

// How fast the CPU runs is up to the PC.
static void performance_wanted(Cpu *c) {
    const int wanted = choice(c, 1, "SetPerformanceConfiguration");
    rt_log("oe: the game wants performance configuration %#x in mode %d", (uint32_t)arg_x(c, 1), wanted);
}
static void boost_wanted(Cpu *c) { choice(c, 2, "SetCpuBoostMode"); }

// void SetFocusHandlingMode(FocusHandlingMode): the game's first call of its own in nnMain, so --boot ends its first
// part here.
static void focus_handling(Cpu *c) {
    const int handling = choice(c, 3, "SetFocusHandlingMode");
    char from[96];
    if (rt_config()->boot) rt_boot_event("checkpoint", c, "SetFocusHandlingMode");
    else rt_log("oe: focus handling mode %d from %s", handling, asked_from(c, from, sizeof from));
}

// ---- focus
// FocusState GetCurrentFocusState(): 1 in focus, 2 not. When a console's game loses the focus the system stops the
// whole program. Here only the game's main thread would stop, waiting for the message that it is back, while its other
// threads go on, and a load interrupted like that never ended (Linux, 1.4.3). TOTK_ASSUME_FOCUS, on by default, keeps
// the answer at 1. It is read at every change of the focus, so the setting works without a restart.
enum { IN_FOCUS = 1, OUT_OF_FOCUS };
static _Atomic int focus = IN_FOCUS;
void oe_set_focus(int in_focus) { atomic_store(&focus, in_focus || atoi(cfg_value("TOTK_ASSUME_FOCUS")) ? IN_FOCUS : OUT_OF_FOCUS); }
static void focus_state(Cpu *c) { ret_x(c, (uint64_t)atomic_load(&focus)); }

// ---- messages from the system
static struct {
    PlatMutex lock;
    PlatCond came;
    uint32_t message[32];                        // as many as a console keeps; further ones are lost
    unsigned first, count;
} inbox = {.lock = PLAT_MUTEX_INIT, .came = PLAT_COND_INIT};
enum { INBOX = sizeof inbox.message / sizeof *inbox.message };

void oe_push_message(uint32_t message) {
    plat_mutex_lock(&inbox.lock);
    if (inbox.count < INBOX) {
        inbox.message[(inbox.first + inbox.count++) % INBOX] = message;
        plat_cond_broadcast(&inbox.came);
    }
    plat_mutex_unlock(&inbox.lock);
}

static uint32_t take_message(void) {             // under the lock, with a message there
    const uint32_t m = inbox.message[inbox.first];
    inbox.first = (inbox.first + 1) % INBOX;
    inbox.count--;
    return m;
}

// bool TryPopNotificationMessage(Message *out)
static void try_message(Cpu *c) {
    uint32_t *out = arg_p(c, 0), m = 0;
    plat_mutex_lock(&inbox.lock);
    const int any = inbox.count > 0;
    if (any) m = take_message();
    plat_mutex_unlock(&inbox.lock);
    if (any && out) *out = m;
    ret_x(c, (uint64_t)any);
}

// Message PopNotificationMessage(): waits for one. Meanwhile another thread of the game may run on this one's core.
static void wait_message(Cpu *c) {
    int away = kern_core_away();
    plat_mutex_lock(&inbox.lock);
    while (!inbox.count) plat_cond_wait(&inbox.came, &inbox.lock);
    const uint32_t m = take_message();
    plat_mutex_unlock(&inbox.lock);
    kern_core_back(&away);
    ret_x(c, m);
}

// ---- other questions
// void GetExpectedVolumeBalance(float *, float *) gives back what SetExpectedVolumeBalance(float, float) set: how loud
// the game is and how loud a system applet over it, of which there is none.
typedef union { float share[2]; uint64_t both; } Balance;
static _Atomic uint64_t balance = 0x3f8000003f800000;   // 1 and 1
static void set_balance(Cpu *c) {
    const Balance b = {{arg_s(c, 0), arg_s(c, 1)}};
    for (int i = 0; i < 2; i++)
        if (!(b.share[i] >= 0 && b.share[i] <= 1)) rt_fatal("nn::oe::SetExpectedVolumeBalance: %g, %g", (double)b.share[0], (double)b.share[1]);
    atomic_store(&balance, b.both);
}
static void get_balance(Cpu *c) {
    const Balance b = {.both = atomic_load(&balance)};
    for (int i = 0; i < 2; i++) {
        float *out = arg_p(c, i);
        if (out) *out = b.share[i];
    }
}

// TimeSpan GetProgramTotalActiveTime(): in ns; the console's clock ticks 19.2 million times a second.
// The product has room for 48 years.
static uint64_t start_ticks;
__attribute__((constructor)) static void note_start(void) { start_ticks = rt_ticks(); }
static void active_time(Cpu *c) { ret_x(c, (rt_ticks() - start_ticks) * 625 / 12); }

// bool TryPopLaunchParameter(size_t *size, void *, size_t): the game was not started by another program.
static void no_launch_parameter(Cpu *c) {
    uint64_t *size = arg_p(c, 0);
    if (size) *size = 0;
    ret_x(c, 0);
}
static void no_previous_program(Cpu *c) { ret_x(c, UINT64_MAX); }   // int GetPreviousProgramIndex(): -1
static void resource_user(Cpu *c) { ret_x(c, 1); }                  // AppletResourceUserId: any one that is not 0

// Result PlayReport::Save(): what the game would tell Nintendo goes nowhere.
static void keep_report(Cpu *c) {
    static _Atomic uint64_t kept;
    const uint64_t before = atomic_fetch_add(&kept, 1);
    if (before % 100 == 0) rt_log("prepo: play reports are not sent, %llu so far", (unsigned long long)before + 1);
    ret_x(c, 0);
}

// int ListAddOnContent(int *out, int first, int count): none.
static void no_add_ons(Cpu *c) {
    const int first = (int)arg_x(c, 1), count = (int)arg_x(c, 2);
    if (first < 0 || count < 0) rt_fatal("nn::aoc::ListAddOnContent: %d from %d on", count, first);
    ret_x(c, 0);
}

// void ShowError(Result): the console's dialog shows these two numbers.
static void show_error(Cpu *c) {
    const uint32_t r = (uint32_t)arg_x(c, 0);
    char from[96];
    rt_log("err: game error dialog %04u-%04u (result %#x) from %s", 2000 + r % 0x200, r >> 9 & 0x1fff, r, asked_from(c, from, sizeof from));
}

static void nothing(Cpu *c) { (void)c; }         // a call without an answer that changes nothing here
static void succeed(Cpu *c) { ret_x(c, 0); }
#define ONLY_TOLD(name, text) static void name(Cpu *c) { (void)c; rt_log(text); }
ONLY_TOLD(oe_started, "oe: started")
ONLY_TOLD(logo_finished, "oe: the game finished its startup logo")
ONLY_TOLD(diag_started, "diag: started")
ONLY_TOLD(aoc_started, "aoc: no add-on content")
ONLY_TOLD(err_started, "err: error reports stay here")
ONLY_TOLD(pctl_started, "pctl: no parental controls")
ONLY_TOLD(aborts_watched, "diag: aborts go to the port's crash report")

HOST_OVERRIDE("_ZN2nn2oe10InitializeEv", oe_started);
HOST_OVERRIDE("_ZN2nn2oe16GetOperationModeEv", console_mode);
HOST_OVERRIDE("_ZN2nn2oe18GetPerformanceModeEv", console_mode);
HOST_OVERRIDE("_ZN2nn2oe27SetPerformanceConfigurationENS0_15PerformanceModeEi", performance_wanted);
HOST_OVERRIDE("_ZN2nn2oe15SetCpuBoostModeENS0_12CpuBoostModeE", boost_wanted);
HOST_OVERRIDE("_ZN2nn2oe20SetFocusHandlingModeENS0_17FocusHandlingModeE", focus_handling);
HOST_OVERRIDE("_ZN2nn2oe20GetCurrentFocusStateEv", focus_state);
HOST_OVERRIDE("_ZN2nn2oe28SetResumeNotificationEnabledEb", nothing);
HOST_OVERRIDE("_ZN2nn2oe42SetOperationModeChangedNotificationEnabledEb", nothing);
HOST_OVERRIDE("_ZN2nn2oe44SetPerformanceModeChangedNotificationEnabledEb", nothing);
HOST_OVERRIDE("_ZN2nn2oe25TryPopNotificationMessageEPj", try_message);
HOST_OVERRIDE("_ZN2nn2oe22PopNotificationMessageEv", wait_message);
HOST_OVERRIDE("_ZN2nn2oe24GetExpectedVolumeBalanceEPfS1_", get_balance);
HOST_OVERRIDE("_ZN2nn2oe24SetExpectedVolumeBalanceEff", set_balance);
HOST_OVERRIDE("_ZN2nn2oe25GetProgramTotalActiveTimeEv", active_time);
HOST_OVERRIDE("_ZN2nn2oe38SetUserInactivityDetectionTimeExtendedEb", nothing);
HOST_OVERRIDE("_ZN2nn2oe44SetUserInactivityDetectionTimeExtendedUnsafeEb", nothing);
HOST_OVERRIDE("_ZN2nn2oe17FinishStartupLogoEv", logo_finished);
HOST_OVERRIDE("_ZN2nn2oe21TryPopLaunchParameterEPmPvm", no_launch_parameter);
HOST_OVERRIDE("_ZN2nn6applet23GetPreviousProgramIndexEv", no_previous_program);
HOST_OVERRIDE("_ZN2nn6applet23GetAppletResourceUserIdEv", resource_user);
HOST_OVERRIDE("_ZN2nn2am23GetAppletResourceUserIdEv", resource_user);

HOST_OVERRIDE("_ZN2nn5prepo10PlayReport4SaveEv", keep_report);
HOST_OVERRIDE("_ZN2nn5prepo10PlayReport4SaveERKNS_7account3UidE", keep_report);
HOST_OVERRIDE("_ZN2nn5prepo28RequestImmediateTransmissionEv", succeed);
HOST_OVERRIDE("_ZN2nn5prepo27AddInternetConnectionStatusEPNS0_10PlayReportEPKcS4_S4_", succeed);
HOST_OVERRIDE("_ZN2nn3aoc10InitializeEv", aoc_started);
HOST_OVERRIDE("_ZN2nn3aoc16ListAddOnContentEPiii", no_add_ons);
HOST_OVERRIDE("_ZN2nn4pctl10InitializeEv", pctl_started);
HOST_OVERRIDE("_ZN2nn3err9ShowErrorENS_6ResultE", show_error);
HOST_OVERRIDE("_ZN2nn3err26InitializeContextWriterApiEv", err_started);
HOST_OVERRIDE("nndiagStartup", diag_started);
HOST_OVERRIDE("_ZN2nn4diag34InitializeApplicationAbortObserverEv", aborts_watched);

// ---- the game's own start, only watched
#define WATCHED(function) \
    static void watch_##function(Cpu *c) { rt_log("ENTER " #function); rt_original(c); rt_log("RETURN " #function); } \
    HOST_OBSERVER(#function, watch_##function)
WATCHED(nnosInitialize);
WATCHED(nninitInitializeSdkModule);
WATCHED(nninitStartup);
WATCHED(nnMain);

// Result AllocateAddressRegion(uintptr_t *out, size_t) and AllocateMemoryPages(uintptr_t, size_t): some 20000 a session.
static void watch_region(Cpu *c) {
    const uint64_t *out = arg_p(c, 0), bytes = arg_x(c, 1);
    const uint32_t result = (uint32_t)rt_original(c);
    if (rt_trace & RT_TRACE_HOSTCALL)
        rt_log("AllocateAddressRegion size %#llx result %#x address %#llx", (unsigned long long)bytes, result, (unsigned long long)(result || !out ? 0 : *out));
}
static void watch_pages(Cpu *c) {
    const uint64_t address = arg_x(c, 0), bytes = arg_x(c, 1);
    const uint32_t result = (uint32_t)rt_original(c);
    if (rt_trace & RT_TRACE_HOSTCALL) rt_log("AllocateMemoryPages address %#llx size %#llx result %#x", (unsigned long long)address, (unsigned long long)bytes, result);
}
HOST_OBSERVER("_ZN2nn2os21AllocateAddressRegionEPmm", watch_region);
HOST_OBSERVER("_ZN2nn2os19AllocateMemoryPagesEmm", watch_pages);
