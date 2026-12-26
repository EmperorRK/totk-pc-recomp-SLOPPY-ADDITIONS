// CHECK for the small tests of the menu's parts (tests/menu_parts_test.py): counts, names what failed, and says so at the end.
#pragma once
#include <stdio.h>
#include <string>
static int g_checks, g_failed;
#define CHECK(...) do { g_checks++; if (!(__VA_ARGS__)) { g_failed++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); } } while (0)
static inline void same_text(const std::string &got, const std::string &want, int line) {
    g_checks++;
    if (got != want) g_failed++, printf("FAIL line %d: got \"%s\", want \"%s\"\n", line, got.c_str(), want.c_str());
}
#define SAME(got, want) same_text(got, want, __LINE__)
static inline int checked(void) { return printf("%d checks, %d failures\n", g_checks, g_failed), g_failed != 0; }
