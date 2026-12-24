# Translating Taskbar Folders

Each language is one file here, and the file holds everything about it: its name, whether it is written from
right to left, how it counts, and what the app says. Adding one takes no programming and no change to the
code. English and Arabic are in; anything else is welcome, and so are corrections to what is there.

A translation does not have to be complete. What is missing is said in English.

## Adding a language

1. Copy [`en.json`](en.json) and name the copy for the language: `de.json`, `ja.json`, `fa.json`. Add how it is
   written or the country only where that makes it another translation: `zh-Hans.json` and `zh-Hant.json`,
   `pt-BR.json`.
2. Fill in the top of the file:

   ```json
   "name": "Deutsch",
   "rightToLeft": false,
   "plurals": "nplurals=2; plural=(n != 1);",
   ```

   | | |
   | --- | --- |
   | `name` | the language's own name for itself, as it will be in **Settings › Language** |
   | `rightToLeft` | `true` turns the panel and the settings window round, for a language written from right to left; `false` leaves them as in English |
   | `plurals` | which form of a word goes with which number: see [below](#things-that-are-counted) |
   | `dates` | only if needed: whose way of writing dates to use, such as `"ar-EG"`, when Windows itself is set to another language. Without it, the country Windows thinks of first |

3. Translate what is **to the right of each colon**. The left side is how the app finds the text, so it stays as
   it is:

   ```json
   "Open file location": "Dateipfad öffnen",
   ```

4. Open a pull request with the file. The checks say which line is wrong, if one is, and what is still to do.

GitHub's website is enough for all of this: open `en.json`, copy it, then **Add file › Create new file** in this
folder.

### In the texts

- `{0}` and `{1}` are filled in by the app, with a name or a number. Each has to be in the translation too, in
  whatever order the language wants.
- `_File`: in a menu, the letter after `_` is the one that Alt opens it with. Put the `_` before any letter of the
  translation, or leave it out. A text that has none in English gets none.
- `\n` is a new line, and `\"` a quotation mark.
- `“Downloads”`: use the language's own quotation marks.
- `""` is a text that is not translated yet.
- What Windows has a word for should be called the same: the taskbar, File Explorer, Run as administrator, Pin.
- The buttons and titles in the panel have little room. A text that is too long for its place loses its middle.

`panel` is what is said on the taskbar, and `settings` what the settings window says. The installer is in English
only.

### Things that are counted

English has two forms, for one and for the rest, with a `|` between them:

```json
"{0} item|{0} items": "{0} item|{0} items"
```

A translation has as many as its language, in the order its `plurals` gives them. That line is the same as
`Plural-Forms` in the translations of other programs (gettext), so it can be copied from one. Some of them:

| Languages | `plurals` |
| --- | --- |
| Chinese, Indonesian, Japanese, Korean, Malay, Thai, Vietnamese | `nplurals=1; plural=0;` |
| Bulgarian, Catalan, Danish, Dutch, Estonian, Finnish, German, Greek, Hebrew, Hungarian, Italian, Norwegian, Portuguese, Spanish, Swedish, Turkish, Urdu | `nplurals=2; plural=(n != 1);` |
| Brazilian Portuguese, French, Persian | `nplurals=2; plural=(n > 1);` |
| Belarusian, Bosnian, Croatian, Russian, Serbian, Ukrainian | `nplurals=3; plural=(n%10==1 && n%100!=11 ? 0 : n%10>=2 && n%10<=4 && (n%100<10 \|\| n%100>=20) ? 1 : 2);` |
| Czech, Slovak | `nplurals=3; plural=(n==1 ? 0 : n>=2 && n<=4 ? 1 : 2);` |
| Lithuanian | `nplurals=3; plural=(n%10==1 && n%100!=11 ? 0 : n%10>=2 && (n%100<10 \|\| n%100>=20) ? 1 : 2);` |
| Polish | `nplurals=3; plural=(n==1 ? 0 : n%10>=2 && n%10<=4 && (n%100<10 \|\| n%100>=20) ? 1 : 2);` |
| Romanian | `nplurals=3; plural=(n==1 ? 0 : n==0 \|\| (n%100>0 && n%100<20) ? 1 : 2);` |
| Slovenian | `nplurals=4; plural=(n%100==1 ? 0 : n%100==2 ? 1 : n%100==3 \|\| n%100==4 ? 2 : 3);` |
| Arabic | `nplurals=6; plural=(n==0 ? 0 : n==1 ? 1 : n==2 ? 2 : n%100>=3 && n%100<=10 ? 3 : n%100>=11 ? 4 : 5);` |

So Russian has `"{0} элемент|{0} элемента|{0} элементов"`: for 1, for 2 and for 5. A form can leave out the number
only if it is for that one number, as in "one item".

## Looking at it

With [PowerShell 7](https://aka.ms/powershell), what the checks will say:

```powershell
.\tools\Test-Languages.ps1 de
```

With the [.NET 10 SDK](https://dotnet.microsoft.com/download), the settings window in the language, with no folders
and apart from an installed copy:

```powershell
dotnet run --project editor -- --language de --data "$env:TEMP\TaskbarFolders-de"
```

The panel is C++ and is seen once the app is built, for which the
[README](../README.md#building-from-source) says what is needed.

## When the app says something new

After changing or adding a text in the source, `.\tools\Test-Languages.ps1 -Update` puts it into `en.json`, and into
every other language as `""`. English and Arabic are kept complete; the others catch up when somebody gets to them.
