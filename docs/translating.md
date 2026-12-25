# Translating the menu

Anyone can translate the settings menu (F1) into their own language, or correct a built-in translation, without
building anything. A translation is one text file. Post it in the `#translations` forum of the Discord. A bot checks it.
Once a maintainer accepts it, the file ships with the next version and the menu credits you.

## Write a translation in the game

![System → Language → Community translations with a Polish file: Polski under Menu language with its translator's credit, the
file's row with its coverage, and its credits in the description pane](images/community-translations.png)

1. Open **System → Language → Community translations** in the F1 menu.
2. Set **Menu language** to the language you start from. Use English for a new language. To correct a translation,
   choose that language.
3. Press **Export translation template**. The menu writes `lang/template-<language>.txt` next to `totk.exe`.
   **Open translation folder** opens that folder.
4. Rename the file to your language code, such as `pl.txt`, `uk.txt` or `pt-PT.txt`. Fill in the header:

   ```
   @language = pl
   @name = Polski
   @translators = Jan Kowalski
   @discord = jank
   ```

   `@name` is the language in its own words, as the Menu language list shows it. `@translators` is how the credits
   name you; list several people with commas. `@discord` is optional.
5. Write each translation after the `=`. Each text has its English as a `# English:` line above it:

   ```
   # English: Settings
   UI_MENU_TITLE = Ustawienia
   ```

6. Press **Reload translation files** and choose your language under **Menu language**. The menu shows your text
   immediately. Each file gets a row under Community translations with the number of texts it covers. The row shows
   a note when the game left lines out; the log (`logs\totk.log` next to `totk.exe`) says which lines and why.

## Rules the game checks

- **Placeholders stay.** `%s`, `%d`, `%.1f`, `%llu` and similar placeholders are filled with numbers and names. Keep
  each one, in the same order as the English. A line with different placeholders is left out, and the English is
  shown instead. `%%` shows a percent sign.
- `\n` is a line break, `\\` a backslash. Spaces at the start or end of a value are removed, so write `\s` for one
  that must stay (the template already does).
- An empty value, or a line you delete, shows the English text. A partial translation still works.
- A value may be up to 1,791 bytes, as long as the longest built-in description.
- The ids (`UI_MENU_TITLE`) are the names in `runtime/ui_text.h`. An id the game does not know is left out. This
  happens to a text that was renamed or removed.
- A file whose `@language` is a built-in language (`de`, `ja`, ...) corrects that language: its texts replace the
  built-in ones, and the rest stays. English cannot be replaced.
- A player's own file in `lang/` replaces a shipped file for the same language.

The menu font covers Latin (with Vietnamese), Cyrillic, Japanese, Korean and Chinese. Other scripts (Greek, Arabic,
Hebrew, Thai, Hindi) still show as boxes; ask in `#translations` before starting one.

## Without the game

`tools/lang_file.py` does the same from a checkout of this repository (Python 3.10 or later, no game files):

```
python tools/lang_file.py new pl -o lang/pl.txt          # an empty template for a new language
python tools/lang_file.py new de --from de -o de.txt      # start a correction from the built-in German
python tools/lang_file.py check lang/pl.txt               # what the game will take and leave out
python tools/lang_file.py update lang/pl.txt              # add new texts after an update
```

`update` keeps your values, adds texts that are new since your file was written and drops removed ones. It marks a
text with `# CHANGED` when its English changed, with the old English beside the new.

## Getting it shipped and credited

1. Post the file in the Discord's `#translations` forum: one post per language, with the `.txt` attached. The bot
   replies with the `check` report.
2. A maintainer tests it and tags the post **Accepted**. The file goes into this repository's [`lang/`](../lang)
   folder.
3. The next version carries it: `tools/build_game.py` builds every `lang/*.txt` into the game. Your name appears
   under **Community translations** and next to **Menu language** whenever someone uses your translation. The
   release notes thank you, and the bot gives you the **Translator** role.

To update a shipped translation, post the new file in the same thread.
