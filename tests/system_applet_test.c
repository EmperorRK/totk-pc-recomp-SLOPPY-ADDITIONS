// runtime/sys_applet.c: the console's mode, focus and messages, and the calls without a meaning on a PC.
#include "system_host.h"
#include MODULE
#define OE "_ZN2nn2oe"

static void both_modes(void) {
    set("TOTK_OPERATION_MODE", "portable");
    CHECK(FATAL(CALL(OE "16GetOperationModeEv", 0)) && strstr(fatal_text, "portable"), "a wrong mode stops the game: %s", fatal_text);
    for (int docked = 0; docked < 2; docked++) {
        mode = 0;
        set("TOTK_OPERATION_MODE", docked ? "docked" : "handheld");
        SAME(ov_handheld(), !docked);
        CHECK(log_has(docked ? "to the game: docked" : "to the game: handheld"), "the mode is in the log");
        SAME(CALL(OE "16GetOperationModeEv", 0), docked);
        SAME(CALL(OE "18GetPerformanceModeEv", 0), docked);
        set("TOTK_OPERATION_MODE", docked ? "handheld" : "docked");
        SAME(CALL(OE "16GetOperationModeEv", 0), docked);   // for the whole run
        CHECK(!*log_text, "told once");
    }
}

static void choices(void) {
    static const struct { const char *symbol; int most; } c[] = {
        {OE "27SetPerformanceConfigurationENS0_15PerformanceModeEi", 1}, {OE "15SetCpuBoostModeENS0_12CpuBoostModeE", 2}, {OE "20SetFocusHandlingModeENS0_17FocusHandlingModeE", 3}};
    for (int i = 0; i < 3; i++)
        for (int v = -2; v < 6; v++) {
            const int stopped = FATAL(CALL(c[i].symbol, 0xff00000000ull | (uint32_t)v, 0));   // the upper half of a register is anything
            CHECK(stopped == (v < 0 || v > c[i].most), "%s(%d) stops: %d", c[i].symbol, v, stopped);
        }
    did("");
    happened[0] = 0;
    config.boot = 1;
    CALL(OE "20SetFocusHandlingModeENS0_17FocusHandlingModeE", 2);
    CHECK(did("checkpoint,SetFocusHandlingMode "), "the first checkpoint of --boot");
    config.boot = 0;
    log_text[0] = 0;
    cpu.x[30] = 0x5004;
    CALL(OE "20SetFocusHandlingModeENS0_17FocusHandlingModeE", 2);
    CHECK(did("") && log_has("mode 2 from main+0x5000"), "without --boot only a line in the log");
}

static void in_focus(void) {
#define FOCUS CALL(OE "20GetCurrentFocusStateEv", 0)
    SAME(FOCUS, 1);
    set("TOTK_ASSUME_FOCUS", "0");
    oe_set_focus(0);
    SAME(FOCUS, 2);
    oe_set_focus(1);
    SAME(FOCUS, 1);
    set("TOTK_ASSUME_FOCUS", "1");
    oe_set_focus(0);
    SAME(FOCUS, 1);
}

static void message_comes(void) { oe_push_message(77); }
static void messages(void) {
#define TRY(out) CALL(OE "25TryPopNotificationMessageEPj", AT(out))
#define WAIT CALL(OE "22PopNotificationMessageEv", 0)
    uint32_t m = 5;
    SAME(TRY(&m), 0);
    SAME(m, 5);
    for (int round = 0; round < 3; round++) {    // in order, and at most 32 are kept
        for (uint32_t i = 0; i < 40; i++) oe_push_message(100 + i);
        SAME(TRY(NULL), 1);                      // taken without a place for it
        for (uint32_t i = 1; i < 20; i++) SAME((TRY(&m), m), 100 + i);
        oe_push_message(9);
        for (uint32_t i = 20; i < 32; i++) SAME(WAIT, 100 + i);
        SAME(WAIT, 9);
        SAME(TRY(&m), 0);
    }
    happened[0] = 0;
    on_wait = message_comes;
    SAME(WAIT, 77);
    CHECK(did("away back7 "), "the core is free while the thread waits");
    on_wait = NULL;
    SAME(locked, 0);
}

static void balance_of(float a, float b, int allowed) {
    uint32_t ab[2];
    memcpy(ab, (float[]){a, b}, 8);
    cpu.v[0] = ab[0];
    cpu.v[1] = ab[1];
    const int stopped = FATAL(CALL(OE "24SetExpectedVolumeBalanceEff", 0));
    CHECK(stopped == !allowed, "balance %g, %g stops: %d", (double)a, (double)b, stopped);
    if (!allowed) return;
    float x = -1, y = -1;
    CALL(OE "24GetExpectedVolumeBalanceEPfS1_", AT(&x), 0);
    CALL(OE "24GetExpectedVolumeBalanceEPfS1_", 0, AT(&y));
    NEAR(x, a, 0);
    NEAR(y, b, 0);
}

static void answers(void) {
    float x = 0, y = 0;
    CALL(OE "24GetExpectedVolumeBalanceEPfS1_", AT(&x), AT(&y));
    NEAR(x + 10 * y, 11, 0);
    balance_of(0.25f, 0.75f, 1);
    balance_of(0, 1, 1);
    balance_of(-0.01f, 1, 0);
    balance_of(1.01f, 1, 0);
    balance_of(1, -0.01f, 0);
    balance_of(1, 1.01f, 0);
    balance_of(NAN, 1, 0);
    balance_of(1, NAN, 0);

    const uint64_t t = CALL(OE "25GetProgramTotalActiveTimeEv", 0);
    ticks += 19200000ull * 3600 * 24 * 365;
    SAME(CALL(OE "25GetProgramTotalActiveTimeEv", 0) - t, 1000000000ull * 3600 * 24 * 365);

    uint64_t size = 9;
    SAME(CALL(OE "21TryPopLaunchParameterEPmPvm", AT(&size), 0, 0), 0);
    SAME(size, 0);
    SAME(CALL(OE "21TryPopLaunchParameterEPmPvm", 0, 0, 0), 0);
    SAME(CALL("_ZN2nn6applet23GetPreviousProgramIndexEv", 0), -1);
    SAME(CALL("_ZN2nn6applet23GetAppletResourceUserIdEv", 0), 1);
    SAME(CALL("_ZN2nn2am23GetAppletResourceUserIdEv", 0), 1);

    log_text[0] = 0;
    for (int i = 0; i < 102; i++) SAME(CALL(i % 2 ? "_ZN2nn5prepo10PlayReport4SaveEv" : "_ZN2nn5prepo10PlayReport4SaveERKNS_7account3UidE", 5), 0);
    CHECK(!strstr(log_text, " 100 so far") && strstr(log_text, " 1 so far"), "the first report is told");
    CHECK(log_has(" 101 so far"), "and every hundredth after it");
    SAME(CALL("_ZN2nn5prepo28RequestImmediateTransmissionEv", 5), 0);
    SAME(CALL("_ZN2nn5prepo27AddInternetConnectionStatusEPNS0_10PlayReportEPKcS4_S4_", 5), 0);
#define ADD_ONS(first, count) CALL("_ZN2nn3aoc16ListAddOnContentEPiii", 0, (uint32_t)(first), (uint32_t)(count))
    SAME(ADD_ONS(0, 10), 0);
    CHECK(FATAL(ADD_ONS(-1, 10)) && FATAL(ADD_ONS(0, -1)), "add-ons from or of less than none");
    CALL("_ZN2nn3err9ShowErrorENS_6ResultE", 5 << 9 | 0x102);
    CHECK(log_has("2258-0005 (result 0xb02)"), "the number the console shows");

    static const char *const silent[] = {OE "28SetResumeNotificationEnabledEb", OE "42SetOperationModeChangedNotificationEnabledEb", OE "44SetPerformanceModeChangedNotificationEnabledEb",
        OE "38SetUserInactivityDetectionTimeExtendedEb", OE "44SetUserInactivityDetectionTimeExtendedUnsafeEb"};
    static const char *const told[] = {OE "10InitializeEv", OE "17FinishStartupLogoEv", "nndiagStartup", "_ZN2nn3aoc10InitializeEv", "_ZN2nn3err26InitializeContextWriterApiEv",
        "_ZN2nn4pctl10InitializeEv", "_ZN2nn4diag34InitializeApplicationAbortObserverEv"};
    for (int i = 0; i < 5; i++) CALL(silent[i], 1);
    CHECK(!*log_text, "calls without effect");
    for (int i = 0; i < 7; i++) {
        CALL(told[i], 1);
        CHECK(log_has(":"), "%s tells", told[i]);
    }
}

static void watched(void) {
    static const char *const start[] = {"nnosInitialize", "nninitInitializeSdkModule", "nninitStartup", "nnMain"};
    happened[0] = 0;
    for (int i = 0; i < 4; i++) {
        char both[80];
        original_result = 40 + i;
        snprintf(both, sizeof both, "ENTER %s\nRETURN %s\n", start[i], start[i]);
        SAME(CALL(start[i], 1, 2), 40 + i);
        CHECK(did("original2 ") && log_has(both), "%s", start[i]);
    }
    uint64_t address = 0;
    for (int tracing = 0; tracing < 2; tracing++) {
        rt_trace = tracing ? RT_TRACE_HOSTCALL : 0;
        original_result = 0;
        original_out = 0x8000000;
        SAME(CALL("_ZN2nn2os21AllocateAddressRegionEPmm", AT(&address), 0x2000), 0);
        CHECK(did("original8192 ") && address == 0x8000000 && log_has("size 0x2000 result 0 address 0x8000000") == tracing, "a region, traced %d", tracing);
        original_out = 0;
        original_result = 0x1234;
        SAME(CALL("_ZN2nn2os19AllocateMemoryPagesEmm", 0x9000, 0x1000), 0x1234);
        CHECK(did("original4096 ") && log_has("address 0x9000 size 0x1000 result 0x1234") == tracing, "pages, traced %d", tracing);
    }
    CALL("_ZN2nn2os21AllocateAddressRegionEPmm", AT(&address), 0x2000);
    CHECK(log_has("result 0x1234 address 0\n"), "no address after a failure");
}

int main(void) {
    both_modes();
    choices();
    in_focus();
    messages();
    answers();
    watched();
    DONE("system_applet");
}
