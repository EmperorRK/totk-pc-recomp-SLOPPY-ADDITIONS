# Built-in Descend

The patch files of [Ultimate Ascend](https://gamebanana.com/mods/734679) 0.16.0 by Clay Mullis (emulator release,
standard variant), which includes Ascend Through Depth Ceiling by LordCameron, for game versions 1.2.1 (`121.pchtxt`)
and 1.4.3 (`143.pchtxt`). Both are MIT: `LICENSE.txt` and `NOTICE.txt` are Ultimate Ascend's,
`ASCEND-LICENSE.txt` and `ASCEND-NOTICE.txt` the ones it carries for Ascend Through Depth Ceiling.

Every build turns the file for its game version into the patch set `descend` (`tools/exefs_patches.py`
descend_lines), switched by the `descend` setting on the QOL tab (`docs/settings.md`, `descend`).

## The one change

Each file differs from the release in one word. The release's `PATCH_SHA256SUMS.txt` gives the originals:

| File | Release SHA-256 | Line | Release | Here |
|---|---|---|---|---|
| `121.pchtxt` | `514db74af95cbb75f2b14b9e780103cc8f3f42927d9ac63bfc8f262cc5425eb4` | `00135AD8` | `E10321AA` (`mvn x1, x1`) | `01008092` (`mov x1, #-1`) |
| `143.pchtxt` | `3cba80d50d95b0f5eb53920c40164a06de9c458e459cfac3ea3bcf50575d8ef3` | `00E3B258` | `E10321AA` (`mvn x1, x1`) | `01008092` (`mov x1, #-1`) |

The word is the last step of the mod's prompt hook (`onPromptMessage` in its source), which sets the message id of
the A prompt's text. The release gives the Descend text the id -1, the one the game's own `setMessage` leaves for raw
text, and the Depths text -2 (`kRawStringId - (mode == 2)`), so that the prompt redraws when the aim moves from one
to the other. The game takes -2 for a message number and draws some other message in place of "Depths": on 1.2.1 the
Japanese "[長押し]". Here both take -1. The cost: an aim that moves straight from a Descend target to a Depths target,
without Ascend in between, keeps the "Descend" text until the prompt redraws.
