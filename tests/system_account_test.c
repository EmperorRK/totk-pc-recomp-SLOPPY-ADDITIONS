// runtime/sys_account.c: the one local account, its file, and the handles of an opened user.
#include "system_host.h"
#include MODULE
enum { NOT_KNOWN = 0x7c67 };
#define AC "_ZN2nn7account"
#define FILE_NAME "C:/game/profile/account.uid"
#define OPEN(h) CALL(AC "22TryOpenPreselectedUserEPNS0_10UserHandleE", AT(h))
#define CLOSE(h) CALL(AC "9CloseUserERKNS0_10UserHandleE", AT(h))
#define ID(out, h) CALL(AC "9GetUserIdEPNS0_3UidERKNS0_10UserHandleE", AT(out), AT(h))

static int refused(const char *why) {            // the game stops at its first question about the account
    uint64_t uid[2];
    const int stopped = FATAL(account_uid(uid)) && strstr(fatal_text, why);
    if (!stopped) printf("  %s\n", fatal_text);
    return stopped;
}

int main(void) {
    uint64_t uid[2];
    folders_fail = 1;
    CHECK(refused("cannot create C:/game/profile"), "no folder");
    folders_fail = 0;
    static char long_path[PLAT_PATH_MAX + 40];
    memset(long_path, 'a', sizeof long_path - 1);
    config.profile = long_path;
    CHECK(refused("too long"), "a path that does not fit");
    config.profile = "C:/game/profile";
    put_file(FILE_NAME, "0123456789abcde", 15);
    CHECK(refused(FILE_NAME " is damaged"), "a file cut short");
    put_file(FILE_NAME, "0123456789abcdefg", 17);
    CHECK(refused("is damaged"), "a longer file");
    put_file(FILE_NAME, (char[16]){0}, 16);
    CHECK(refused("is damaged"), "a file of zeros");
    put_file(FILE_NAME, "", -1);
    CHECK(refused("is damaged") && files[0].size == -1, "a file that cannot be read stays as it is");
    files[0].path[0] = 0;
    random_fails = 1;
    CHECK(refused("random"), "no random numbers");
    random_fails = 0;
    disk_full = 1;
    CHECK(refused("cannot write " FILE_NAME), "no room for the file");
    disk_full = 0;

    put_file(FILE_NAME, "0123456789abcdef", 16);
    CALL(AC "10InitializeEv", 0);
    files[0].data[0] = 'x';                      // read once
    account_uid(uid);
    CHECK(!memcmp(uid, "0123456789abcdef", 16) && !log_has("new local"), "the account of the file");
    last_once->state = 0;
    put_file(FILE_NAME, "", 0);                  // the file of a PC that lost its power
    random_zeros = 2;
    account_uid(uid);
    CHECK(log_has("new local account in " FILE_NAME) && files[0].size == 16 && !memcmp(files[0].data, uid, 16) && uid[0], "a new account, and its file");
    files[0].path[0] = 0;
    last_once->state = 0;
    account_uid(uid);
    CHECK(file_at(FILE_NAME) == 0 && !memcmp(files[0].data, uid, 16), "the first start");

    UserHandle h[65], other;
    uint64_t got[3] = {1, 2, 3};
    CHECK(FATAL(OPEN(NULL)), "no place for the handle");
    for (int i = 0; i < 64; i++) SAME(OPEN(&h[i]), 1);
    h[64] = (UserHandle){{{1, 2}}, 3};
    SAME(OPEN(&h[64]), 0);
    SAME(h[64].ticket, 3);
    for (int i = 0; i < 64; i++) {
        SAME(ID(got, &h[i]), 0);
        CHECK(!memcmp(got, uid, 16) && got[2] == 3, "the id behind a handle");
        for (int k = 0; k < i; k++) CHECK(h[i].ticket != h[k].ticket, "handles %d and %d are the same", i, k);
    }
    got[0] = 1;
    SAME(ID(got, &h[64]), NOT_KNOWN);
    SAME(ID(got, NULL), NOT_KNOWN);
    SAME(ID(NULL, &h[0]), NOT_KNOWN);
    other = h[0];
    other.user.part[1]++;
    SAME(ID(got, &other), NOT_KNOWN);
    CHECK(FATAL(CLOSE(&other)), "another user's handle");
    other = h[0];
    other.ticket = 0;
    CLOSE(&h[7]);
    SAME(ID(got, &h[7]), NOT_KNOWN);
    SAME(ID(got, &other), NOT_KNOWN);              // also while a place is free
    SAME(got[0], 1);
    CHECK(FATAL(CLOSE(&h[7])) && FATAL(CLOSE(NULL)) && FATAL(CLOSE(&other)), "closed twice, or never opened");
    SAME(ID(got, &h[8]), 0);
    SAME(OPEN(&h[64]), 1);
    SAME(ID(got, &h[7]), NOT_KNOWN);
    SAME(ID(got, &h[64]), 0);
    SAME(OPEN(&other), 0);
    SAME(locked, 0);

#define EXISTS(out, user) CALL(AC "16GetUserExistenceEPbRKNS0_3UidE", AT(out), AT(user))
#define NICKNAME(out, user) CALL(AC "11GetNicknameEPNS0_8NicknameERKNS0_3UidE", AT(out), AT(user))
    uint8_t there[2] = {9, 9};
    char name[34];
    const uint64_t stranger[2] = {uid[0], uid[1] + 1};
    SAME(EXISTS(there, uid), 0);
    CHECK(there[0] == 1 && there[1] == 9, "the account exists");
    SAME(EXISTS(there, stranger), 0);
    SAME(there[0], 0);
    SAME(EXISTS(NULL, uid), NOT_KNOWN);
    SAME(EXISTS(there, NULL), NOT_KNOWN);
    memset(name, 'z', sizeof name);
    SAME(NICKNAME(name, stranger), NOT_KNOWN);
    SAME(NICKNAME(NULL, uid), NOT_KNOWN);
    SAME(NICKNAME(name, NULL), NOT_KNOWN);
    SAME(name[0], 'z');
    SAME(NICKNAME(name, uid), 0);
    CHECK(!memcmp(name, "Local\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0z", 34), "the name '%.33s' and nothing after its 33 bytes", name);
    DONE("system_account");
}
