# Built-in Descend

The patch files of [Ultimate Ascend](https://gamebanana.com/mods/734679) 0.16.0 by Clay Mullis (emulator release,
standard variant), which includes Ascend Through Depth Ceiling by LordCameron, for game versions 1.2.1 (`121.pchtxt`)
and 1.4.3 (`143.pchtxt`). Both are MIT: `LICENSE.txt` and `NOTICE.txt` are Ultimate Ascend's,
`ASCEND-LICENSE.txt` and `ASCEND-NOTICE.txt` the ones it carries for Ascend Through Depth Ceiling.

Every build turns the file for its game version into the patch set `descend` (`tools/exefs_patches.py`
Output.descend), switched by the `descend` setting on the QOL tab (`docs/settings.md`, `descend`).

## The one change

Each file differs from the release in one word. The release's `PATCH_SHA256SUMS.txt` gives the originals:

| File | Release SHA-256 | Line | Release | Here |
|---|---|---|---|---|
| `121.pchtxt` | `514db74af95cbb75f2b14b9e780103cc8f3f42927d9ac63bfc8f262cc5425eb4` | `00135AD8` | `E10321AA` (`mvn x1, x1`) | `210C00D1` (`sub x1, x1, #3`) |
| `143.pchtxt` | `3cba80d50d95b0f5eb53920c40164a06de9c458e459cfac3ea3bcf50575d8ef3` | `00E3B258` | `E10321AA` (`mvn x1, x1`) | `210C00D1` (`sub x1, x1, #3`) |

The word is the last step of the mod's prompt hook (`onPromptMessage` in its source), which replaces the A prompt's
message with its own text and gives it a message id. The game draws a prompt's text only when that id differs from
the id it drew last: the action prompt's setupCommandArg (main+0x1AEEE28 on 1.2.1) compares it with the id the
prompt object keeps at +0x1F8 and skips the redraw when they match, and updateImpl_ (main+0x1AEF1C8) calls
setupCommandArg again only on a new id. The release gives the Descend text -1 and the Depths text -2
(`kRawStringId - (mode == 2)`, the instruction before this one sets x1 to 1 in mode 2). The prompt object can hold -1
already, so the Descend text is never drawn and the pane keeps its layout default, the Japanese "[長押し]": seen on a
save loaded with Link on a roof, aiming down before any other A prompt showed. Here the Descend text takes -3 and the
Depths text keeps -2 (x1 - 3), ids no game message has.
