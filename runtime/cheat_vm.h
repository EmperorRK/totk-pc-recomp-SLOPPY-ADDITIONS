// The machine that runs data cheats (cheat_vm.c): programs of 32-bit words in the format of Atmosphere's cheat files.
#pragma once
#include <stdint.h>

// Where the game's main module lies, for addresses relative to it
void cheat_vm_main(uint64_t base, uint64_t size);
// The words of the instruction at w, of which `left` are there; 0 when it is cut short
int cheat_vm_length(const uint32_t *w, int left);
// Why the machine cannot run the instruction at w, into why (n bytes); 0 when it can
int cheat_vm_refuses(const uint32_t *w, char *why, int n);
// Runs a program of n words once. buttons: the pad's, as HidNpadButton bits
void cheat_vm_run(const uint32_t *w, int n, uint64_t buttons);
