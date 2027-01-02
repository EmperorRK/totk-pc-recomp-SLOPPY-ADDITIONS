// runtime/sort_cursor.c sort_cursor_after against a menu that is really built, sorted and built again: the entry after the sort
// holds the same item, for every cursor, with and without empty hands and a hidden item.
//     clang -std=gnu11 -Wall -Iruntime tests/sort_cursor_check.c -o <out>
#include <stdio.h>
#include <stdlib.h>

#include "sort_cursor.c"

static int entries(const int *items, int n, int first, int hidden, int *out) {   // an item is a number; -1 is empty hands
    int m = 0;
    for (int i = 0; i < first; i++) out[m++] = -1;
    for (int i = 0; i < n; i++)
        if (items[i] != hidden) out[m++] = items[i];
    return m;
}

int main(void) {
    int bad = 0, seen = 0;
    srand(7);
    for (int round = 0; round < 20000; round++) {
        int n = 1 + rand() % 100, first = rand() % 2, before[101], after[101], was[100], items[100], sorted[100];
        for (int i = 0; i < n; i++) items[i] = i, was[i] = i;
        for (int i = n - 1; i > 0; i--) { int k = rand() % (i + 1), t = was[i]; was[i] = was[k], was[k] = t; }
        for (int i = 0; i < n; i++) sorted[i] = items[was[i]];
        int hidden = n > 1 && rand() % 2 ? rand() % n : -1;
        int m = entries(items, n, first, hidden, before);
        entries(sorted, n, first, hidden, after);
        for (int cursor = 0; cursor < m; cursor++) {
            int to = sort_cursor_after(cursor, first, was, n, hidden);
            seen++, bad += to < 0 || to >= m || after[to] != before[cursor];
        }
    }
    bad += sort_cursor_after(5, 1, (int[]){1, 0}, 2, -1) != 1;   // an item that is gone: the first one
    printf("sort cursor: %d cursors, %d wrong\n", seen, bad);
    return bad != 0;
}
