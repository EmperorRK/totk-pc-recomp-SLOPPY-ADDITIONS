// Where the quick menu's cursor goes after a sort (sort_cursor.c).
#pragma once

// cursor: the entry it was on; first: the entry of the first item; was[i]: the place the item now at i had, of n; hidden: the
// old place of an item that has no entry, or -1. Gives the entry of the same item, or first when it is gone.
int sort_cursor_after(int cursor, int first, const int *was, int n, int hidden);
