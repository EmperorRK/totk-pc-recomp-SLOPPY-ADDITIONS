// The player's account on the console (nn::account): one local user, the same in every run. Its id is in
// <profile>/account.uid, and the save folder has its name (fs_host.c), so the file must never change once it is there.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

enum { INVALID = 0x7c67 };                       // the result for a user or a handle that is not known
enum { NICKNAME_BYTES = 33, OPEN_MOST = 64 };

typedef struct { uint64_t part[2]; } Uid;
typedef struct { Uid user; uint64_t ticket; } UserHandle;
static int same(const Uid *a, const Uid *b) { return !memcmp(a, b, sizeof *a); }

static void read_or_make(void *user) {
    static const Uid none;
    Uid uid = none;
    const char *folder = rt_config()->profile;
    char path[PLAT_PATH_MAX + 32];
    if (snprintf(path, sizeof path, "%s/account.uid", folder) >= (int)sizeof path) rt_fatal("account: the profile's path is too long");
    plat_file_mkdir_p(folder);
    if (!plat_dir_exists(folder)) rt_fatal("account: cannot create %s", folder);
    if (plat_file_exists(path) && plat_file_size(path)) {   // an unreadable file (-1) must not be replaced by a new account
        uint64_t bytes = 0;
        uint8_t *file = plat_file_read(path, &bytes);
        if (file && bytes == sizeof uid) memcpy(&uid, file, sizeof uid);
        free(file);
        if (same(&uid, &none)) rt_fatal("account: %s is damaged, and your saves belong to the account in it. Put back a copy of the file from a "
                                          "backup. If you delete it, the game starts a new account that does not see those saves.", path);
    } else {
        while (same(&uid, &none))
            if (!plat_random(&uid, sizeof uid)) rt_fatal("account: no random numbers for a new account");
        if (!plat_file_write_atomic(path, &uid, sizeof uid)) rt_fatal("account: cannot write %s", path);
        rt_log("account: new local account in %s", path);
    }
    *(Uid *)user = uid;
}

static const Uid *player(void) {
    static PlatOnce once = PLAT_ONCE_INIT;
    static Uid uid;
    plat_once(&once, read_or_make, &uid);
    return &uid;
}

void account_uid(uint64_t out[2]) { memcpy(out, player(), sizeof(Uid)); }

// ---- opened users. Each has a number of its own; 0 is a free place.
static struct { PlatMutex lock; uint64_t ticket[OPEN_MOST], last; } opened = {.lock = PLAT_MUTEX_INIT};

// The place of a ticket, -1 when there is none.
static int place_of(uint64_t ticket) {
    for (int i = 0; i < OPEN_MOST; i++)
        if (opened.ticket[i] == ticket) return i;
    return -1;
}

static int is_open(const UserHandle *h, int close) {
    if (!h || !h->ticket || !same(&h->user, player())) return 0;
    plat_mutex_lock(&opened.lock);
    const int at = place_of(h->ticket);
    if (at >= 0 && close) opened.ticket[at] = 0;
    plat_mutex_unlock(&opened.lock);
    return at >= 0;
}

// void Initialize()
static void initialize(Cpu *c) { (void)c; player(); }

// bool TryOpenPreselectedUser(UserHandle *out)
static void open_player(Cpu *c) {
    UserHandle *out = arg_p(c, 0);
    if (!out) rt_fatal("nn::account::TryOpenPreselectedUser: no room for the handle");
    plat_mutex_lock(&opened.lock);
    const int at = place_of(0);
    if (at >= 0) *out = (UserHandle){*player(), opened.ticket[at] = ++opened.last};
    plat_mutex_unlock(&opened.lock);
    ret_x(c, at >= 0);
}

// void CloseUser(const UserHandle &)
static void close_user(Cpu *c) {
    if (!is_open(arg_p(c, 0), 1)) rt_fatal("nn::account::CloseUser: not an open user");
}

// Result GetUserId(Uid *out, const UserHandle &)
static void user_id(Cpu *c) {
    Uid *out = arg_p(c, 0);
    const int ok = out && is_open(arg_p(c, 1), 0);
    if (ok) *out = *player();
    ret_x(c, ok ? 0 : INVALID);
}

// Result GetUserExistence(bool *out, const Uid &)
static void user_exists(Cpu *c) {
    uint8_t *out = arg_p(c, 0);
    const Uid *user = arg_p(c, 1);
    if (out && user) *out = (uint8_t)same(user, player());
    ret_x(c, out && user ? 0 : INVALID);
}

// Result GetNickname(Nickname *out, const Uid &)
static void nickname(Cpu *c) {
    static const char name[NICKNAME_BYTES] = "Local";
    char *out = arg_p(c, 0);
    const Uid *user = arg_p(c, 1);
    const int ok = out && user && same(user, player());
    if (ok) memcpy(out, name, sizeof name);
    ret_x(c, ok ? 0 : INVALID);
}

HOST_OVERRIDE("_ZN2nn7account10InitializeEv", initialize);
HOST_OVERRIDE("_ZN2nn7account22TryOpenPreselectedUserEPNS0_10UserHandleE", open_player);
HOST_OVERRIDE("_ZN2nn7account9CloseUserERKNS0_10UserHandleE", close_user);
HOST_OVERRIDE("_ZN2nn7account9GetUserIdEPNS0_3UidERKNS0_10UserHandleE", user_id);
HOST_OVERRIDE("_ZN2nn7account16GetUserExistenceEPbRKNS0_3UidE", user_exists);
HOST_OVERRIDE("_ZN2nn7account11GetNicknameEPNS0_8NicknameERKNS0_3UidE", nickname);
