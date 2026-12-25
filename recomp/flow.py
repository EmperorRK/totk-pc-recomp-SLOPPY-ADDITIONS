"""Dataflow over the instructions of one function, for the passes that keep guest state in C locals (recomp/regs.py,
recomp/flags.py).

A set of facts is an int with one bit per fact: Python joins and compares those in one step whatever their number.
"""


def forward(succ, keeps, adds, start=0):
    """The facts that hold on some path to each instruction, when it begins; None for one that no path from instruction 0
    reaches. succ[i]: the instructions that may follow i. After i, the facts adds[i] hold, and with keeps[i] also those
    from before it. start: the facts at instruction 0 on entry."""
    before = [None] * len(succ)
    if not before:
        return before
    before[0] = start
    todo = [0]
    while todo:
        i = todo.pop()
        after = before[i] | adds[i] if keeps[i] else adds[i]
        for s in succ[i]:
            known = before[s]
            if known is None:
                before[s] = after
            elif after & ~known:
                before[s] = known | after
            else:
                continue
            todo.append(s)
    return before


def members(facts):
    """The numbers of the bits set in facts, in ascending order."""
    out = []
    while facts:
        low = facts & -facts
        out.append(low.bit_length() - 1)
        facts ^= low
    return out
