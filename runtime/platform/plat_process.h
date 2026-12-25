// The name under which plat_restart tells the new process whom to wait for: "<process id>.<when it started>", since the
// system may have given the id to another process meanwhile.
#pragma once
#define RESTARTED_BY "TOTK_RESTART_WAIT"
enum { EXIT_NOT_RUN_AGAIN = 70 };   // plat_reexec could not

// An instrumented build (tools/build_game.py --pgo gen) counts what runs. The compiler's runtime writes the counts when
// the program returns from main, which plat_exit never lets it do.
#ifdef TOTK_PGO_GEN
int __llvm_profile_dump(void);
#define WRITE_COUNTS() __llvm_profile_dump()
#else
#define WRITE_COUNTS() ((void)0)
#endif
