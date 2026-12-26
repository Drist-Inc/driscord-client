# Russian UI translation

The source catalog is `driscord_ru.ts`; the compiled `driscord_ru.qm` is kept
in the repository so builds whose Qt kit does not include LinguistTools can
still load the Russian translation.

From the repository root, update the catalog and compile it with the Qt 6.11.3
host tools:

```sh
.cache/qt-host/6.11.3/gcc_64/bin/lupdate -no-obsolete client/qml client/app client/api -ts client/translations/driscord_ru.ts
.cache/qt-host/6.11.3/gcc_64/bin/lrelease client/translations/driscord_ru.ts -qm client/translations/driscord_ru.qm
```

Settings search metadata keeps source strings so both languages can be indexed
at once. Mark `titleSource`, `hintSource`, and `aliasesSource` in QML with the
existing caption's context, for example:

```qml
titleSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Input device")
```

Use `qsTranslate(entry.translationContext, entry.titleSource)` for the form's
caption. Search resolves the Russian text directly from the bundled catalog;
it does not install another application translator. `aliasesSource` contains
search words, not a visible caption: translate them freely, adding useful
Russian terms without preserving the English word count or separators.

To check extraction without changing the production catalog, put a small
`QtObject` with a `QT_TRANSLATE_NOOP("SettingsSearchTest", "Input device")`
property in a temporary QML file and run the same Qt 6.11.3 `lupdate` against
that file with `-ts /tmp/settings-search-extraction.ts`. The temporary catalog
must contain context `SettingsSearchTest` and source `Input device`; keep this
test fixture out of `client/qml` and the production TS/QM.
