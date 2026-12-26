# Localization

genie translates game text with wish's `.lang` format and lookup code, baked
into binary string tables. Text switches language live. Design:
[spec/44_game_ui/DESIGN.md](../spec/44_game_ui/DESIGN.md) section 7.

## Source files

```
assets/i18n/
  strings.meta   {"toolchain": "strings", "default_language": "en",
                  "languages": [{"code": "en", "name": "English"},
                                {"code": "es", "name": "Español"}],
                  "sources": [{"role": "en", "path": "en.lang"},
                              {"role": "es", "path": "es.lang"}]}
  en.lang
  es.lang
```

One `KEY = value` per line (UTF-8); `#` and `;` start comments; values
unescape `\n`, `\t` and `\\`. Name keys `<AREA>_<NAME>` and keep one key
per full sentence. Several files per language use roles like `es/menu`; a
`.fonts` role (`ja.fonts`) maps fonts per language. The `strings` toolchain
bakes `resources/i18n/<lang>.strings` and `strings.languages`, and warns
about keys missing from a language or placeholders that differ from the
default language (errors with `"strict": true`).

## Using keys

Write `$$KEY` wherever text is shown: `TextComponent::"text"`, option
labels, placeholders, tooltips. The key stays in the scene; the displayed
string is resolved at run time and again whenever the language changes, so
layouts re-flow in the same frame. A missing key shows as its bare name.

- **Arguments**: `{0}`, `{1}` from `"text_args"`; `{0:n}` formats a
  number for the language, `{0:p}` a percent.
- **Plurals**: `ITEMS.one = {0} item`, `ITEMS.other = {0} items`, chosen by
  `"plural_count"` with CLDR rules for the common languages.
- **Fonts**: a font's `"fallback_fonts"` supplies missing glyphs (for
  example a CJK font); `<lang>.fonts` swaps fonts while a language is
  active (the key is the font name a `TextComponent` uses, e.g. the demo's
  `fonts/GenieSpritePx.ttf = fonts/NotoSansJP-Demo.ttf`). Fallback fonts
  are not kept in baked data yet, so prefer `.fonts`. Lines break between
  CJK characters.
- **Assets**: `@textures/ui.atlas#logo = textures/ui_ja.atlas#logo` in a
  `.lang` file replaces an image, sound or video for that language.

## Choosing the language

At startup the player uses `--lang`, else the saved `locale.language`
setting, else the operating system's preferred languages, else the project
default. Change it from a menu with a `SetLanguage` action, a selector bound
to `settings:locale.language` with the `Languages` option source, or from a
script:

```python
genie.i18n.set_language("es")
label = genie.i18n.tr("$$UI_SCORE", score)
lives = genie.i18n.trn("UI_LIVES", n)
```

Scripts also get `genie.i18n.language`, `genie.i18n.languages()` and the
`on_language_changed(code)` callback.

## Pseudo-localization

The built-in code `qps` shows every string from the default language with
accents, about 40 % padding and brackets (`[Ƥŀȧȧẏ !!!]`). Hard-coded text
(no brackets), truncation and layouts that do not grow stand out before any
translation exists. Use `--lang=qps` or the editor's preview menu.

## Editor and agents

- **Edit strings in the Inspector**: click a `.strings` file in the Assets
  panel (or `strings.languages`, to switch between languages there). Its
  **Preview** lists every key with the default language's text beside it.
  Type in a row to change or translate it (`\n` is a new line), use the trash
  button to remove a string from this language or from all, and the last line to add one.
  **Untranslated** shows only what is missing. Each edit writes the `.lang` file
  and is one undo step. Scripts the editor's own font lacks (Japanese) are drawn
  in the font of the language's `.fonts` map.
- **Scene bar > Language** previews the game's text in a shipped language
  or `qps`.
- MCP tools ([mcp.md](mcp.md)): `list_strings` (keys of a language, with
  missing ones and the default text), `get_string` (one key in every
  language), `set_string` (edits the `.lang` source, rebakes and updates the
  shown text; one undo step; `null` removes the key) and `preview_language`.

## Not localized

Log output, editor-only text, object names and ids. Right-to-left and
complex scripts need text shaping and are future work.
