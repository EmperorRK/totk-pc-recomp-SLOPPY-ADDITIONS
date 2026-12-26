// The Dream Home shop's room limit. The shopkeeper's event flow (Event/EventFlow/Npc_AncientAssistant003*.bfevfl)
// compares the number of rooms outside with a 15 of its own (the ComparisonValue of two queries) before it sells a room
// for the plot, takes one out of storage or offers either; past it the room is refused or kept in storage. The larger
// Dream Home (dream_home.c) serves the file with its own limit there. The numbers change in place, so nothing moves.
// Its limit is HOUSE_BUILD, lower than the room in the save: building turns every room into a piece on Ultrahand's bonds.
// Measured with whole houses: 32 rooms come back from "I'm done" complete on both versions; of 40, 2 to 5 rooms and a part
// of the connections are gone, and with 128 the game runs out of memory and stores an empty house.
// The two queries are used for nothing else, and a value that is not the game's (a mod's own limit) is left alone.
#include "house_flow.h"

#include <string.h>

#include "event_flow.h"
#include "house_schema.h"

#define MAX_CHECKS 64   // the game's file has 6

int house_flow_patch(uint8_t *p, size_t n) {
    const EventFlow f = {p, n};
    size_t slot[MAX_CHECKS];
    int count = 0;
    uint16_t flows;
    uint64_t table;
    if (n < 0x48 || memcmp(p, "BFEVFL\0\0", 8) || !flow_rd16(&f, 0x20, &flows) || !flow_rd64(&f, 0x28, &table)) return -1;
    for (uint32_t i = 0; i < flows; i++) {
        uint64_t fc, actors, events;
        uint8_t magic[4];
        uint16_t nactors, nevents;
        if (!flow_rd64(&f, table + 8 * (uint64_t)i, &fc) || !flow_rd(&f, fc, magic, 4) || memcmp(magic, "EVFL", 4) ||
            !flow_rd16(&f, fc + 0x10, &nactors) || !flow_rd16(&f, fc + 0x16, &nevents) ||
            !flow_rd64(&f, fc + 0x28, &actors) || !flow_rd64(&f, fc + 0x30, &events))
            return -1;
        for (uint32_t k = 0; k < nevents; k++) {
            uint64_t e = events + 0x28 * (uint64_t)k, a, names, name, params, at;
            uint8_t type, kind = 0;
            uint16_t actor, query, nqueries;
            if (!flow_rd(&f, e + 8, &type, 1)) return -1;
            if (type != 1) continue;   // not a switch
            if (!flow_rd16(&f, e + 0xc, &actor) || !flow_rd16(&f, e + 0xe, &query) || !flow_rd64(&f, e + 0x10, &params) ||
                actor >= nactors)
                return -1;
            a = actors + 0x38 * (uint64_t)actor;
            if (!flow_rd64(&f, a + 0x20, &names) || !flow_rd16(&f, a + 0x32, &nqueries) || query >= nqueries ||
                !flow_rd64(&f, names + 8 * (uint64_t)query, &name))
                return -1;
            if (!flow_is_name(&f, name, "EventQueryCustomHouseControlBranchByUsedHouseUnitNumAll") &&
                !flow_is_name(&f, name, "EventQueryCstmHouseCtrlBranchByUsedHouseUnitNumAllAddGdtInt"))
                continue;
            int32_t limit;
            if (!flow_param(&f, params, "ComparisonValue", &at, &kind)) return -1;
            if (!at || kind != 2) continue;   // handed in by the caller of the event: no number here
            memcpy(&limit, p + at, 4);
            int known = limit != HOUSE_BASE;
            for (int s = 0; s < count; s++) known |= slot[s] == at;   // two events may share a parameter set
            if (known) continue;
            if (count == MAX_CHECKS) return -1;
            slot[count++] = (size_t)at;
        }
    }
    const int32_t limit = HOUSE_BUILD;
    for (int s = 0; s < count; s++) memcpy(p + slot[s], &limit, 4);
    return count;
}
