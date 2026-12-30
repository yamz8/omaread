# Omaread

![The library: classics standing on a two-shelf bookcase, each spine in its cover's colors](docs/library.png)

A book reader for [Omarchy](https://omarchy.org). EPUBs, comics and PDF books, read from the keyboard in your theme's colors, and opened again where you stopped.

Omaread is for reading books from start to finish. It follows the Omarchy theme and language as they change, and never changes the files it reads. Markdown and plain text open too; filling in forms and printing PDFs are left to a document viewer.

```sh
omaread open book.epub
```

There is one Omaread window. Opening another book, from a terminal or a file manager, brings that window forward with the book in it.

If you're writing a note, the new book waits until you keep the note with `Ctrl+Enter` or cancel with `Esc`.

## Reading

![Omaread reading The Brothers Karamazov, with three passages highlighted](docs/screenshot.png)

An EPUB is set the way the book itself sets it, from its own stylesheet: first-line indents, small capitals, centered headings, scene breaks, epigraphs, and the indented lines of poems. Its colors and typeface are left out, so every book follows the theme and your reading settings: `S` chooses serif, sans or any font installed, the text size, line spacing, column width, and ragged or justified lines. Title pages drawn in black ink take the theme's text color.

A book is read in pages, as in Kindle: each holds the whole lines that fit between the same margins, and the next begins with the line that didn't. `Space`, the arrow keys, a notch of the mouse wheel or a swipe on the touchpad turns exactly one page, and back from a chapter's first page is the last page of the one before; `A`, or Page turn in the reading settings, chooses how pages turn; as on a Kindle, they change at once until one is picked. `D`, or Pages in the reading settings, opens the book at two pages side by side, as a printed one lies, where the window is wide enough for both, and each turn then goes on by two. A footnote opens in a card at its number when the number is chosen, or while the pointer rests on it, so reading never leaves the line.

Like a printed book's running head, the footer names the part and chapter, "Part II · V", at the start of the line, and tells the time left in the chapter at the end, at your own reading pace, which it learns as you read. `P` switches it to the time left in the book, the page, or the percent read. Pages are counted as `Space` turns them, at your window's size and settings, and progress counts only the book's own text, by its words, so title pages and endnotes don't move it.

## Listening

`L` reads the book aloud from the page on view, or from the words chosen, in a natural voice that runs on your own computer. The sentence being read is marked on the page and the word in it as it's said, pages turn by themselves, and one chapter leads on to the next. `L` again pauses, and `Esc` stops. Turn a page, or click a sentence, and the voice goes there; `Shift+→` and `Shift+←` go on or back a sentence, and `<` and `>` make it slower or faster. The voice and its speed are in the reading settings (`S`).

The voice is the one [Omarchy](https://omarchy.org) runs for its own voice mode. Without one, Omaread offers to have Omarchy set it up, a download of about 1 GB. The book's words go to that voice on this computer and nowhere else. Omaread wakes it when you listen, and puts it back to sleep a couple of minutes after you stop. A book in another language is read when Omarchy has a voice for it. The voice doesn't say when it speaks each word, so Omaread works that out from the pauses in the sound, and the mark can be a word off at times. PDFs and comics aren't read aloud.

## Finding your way

`T`, or a click on the chapter's name in the footer, opens the contents over the page, set like a printed book's contents page in the book's own type, with leaders to each chapter's page and, for a chapter named only by its number, the words it begins with. It opens on the chapter being read, with the parts you aren't in folded to one line each; `Enter` goes to the chapter chosen, or opens out a folded part, and `→` and `←` open and fold them. `Ctrl+N` opens the notebook in a dialog of the same kind: your bookmarks, highlights and notes together in reading order, filtered by kind with `Tab`; `Enter` goes to the one chosen, and `Delete` removes it. In Notes, `Delete` keeps the highlighted passage. In All or Highlights, deleting a highlight removes its note too. Use `Ctrl+Z` to undo removals while the notebook is open. `G` skims the whole book a page or a chapter at a time, showing each page's first lines, and goes to a page by its number. `/` searches the book for words that begin with what you type, listing each match in the words around it; `Esc` puts the list away and keeps the matches, for `N` and `Shift+N` to go through, until `Esc` again. After any jump, through the contents, a link, a bookmark or a search, `Backspace` goes back to where you were. `Tab` steps through the links and note numbers on the page, for the keyboard.

## Highlights and notes

Choose words with the mouse, or drag across a PDF's page, to highlight them in one of four colors, write a note on them, copy them, or look them up in a dictionary installed on the computer (`sdcv` or `dictd`). To make a highlight longer, highlight on from its end, or across it: the two become one, with its note. Resting the pointer on a highlight with a note shows the note, in the same card as a footnote's. `B` bookmarks the page. The notebook (`Ctrl+N`) lists every bookmark, highlight and note in reading order, and `C` there copies them all as Markdown, or only those chosen: `Space` or `Ctrl`+click chooses one, `Shift` with the arrows or a click a run of them; `omaread highlights book.epub` prints them, bookmarks included.

## The library

Use the arrow keys to choose a book. Its title and author appear briefly at the bottom of the window. Hold the mouse button or `Space` to turn the book toward you. Click or press `Enter` to open it.

The library stands every book you've opened on a shelf, by its spine, the one you read last first, and opens each at the place you stopped. `S` orders it by title, author or progress, `Tab` shows only the books you're reading, haven't started or have finished, `T` shows only its books, its comics or its documents when it holds more than one of those, and the order's menu shows or hides each, `/` searches titles and authors, and `V` goes round the shelf, the books turned with their covers out, a grid of covers with how far you've read, and a list. `L` changes how the spines look. `-` shows a shelf more at once and `+` a shelf fewer, down to one with its books large, `0` as many as usually stand in the window; it's the books' size that is kept, so a larger window shows more shelves of them, `Ctrl` with the wheel or a pinch do the same, and `Z` steps back until every shelf is in view, where a book chosen, or `Z` again, goes back up to it. A right click on the shelf has all of it in a menu. A book is marked finished when you reach its end, and `M` marks one by hand. Books you put in `~/Books` join the library by themselves. Beside its name: the time you've read today and this week, and the books finished this year.

The library lives in `~/.local/state/omaread/library.json`, and covers are kept small in `~/.cache/omaread/covers`. Omaread skips covers for encrypted PDFs. Highlights and notes you choose to keep, including quoted text, are saved in the library.

If Omaread can't read the library file, it warns you and leaves the file alone. The read-only banner stays visible. You can still draft a note and press `Ctrl+Enter` to copy it. Paste it somewhere safe before closing the editor. Restore read access and reopen Omaread to save changes again.

## Comics and PDFs

Pages can be shown two side by side (`D`), fitted to the width (`W`), shown in the theme's colors (`I`, or the disc in the footer; a PDF's photographs keep their own), and trimmed of their white margins (`C`); `Ctrl` with the scroll wheel, or a pinch, zooms around the pointer. `V` reads a comic panel by panel, each one zoomed to fill the window with the rest of the page dimmed. A manga is read right to left when its `ComicInfo.xml` says so, and `R` changes it for any book. A PDF locked with a password asks for it, and never keeps it.

## Commands

The same reading works without a window, for scripts and coding agents. Each command takes `--json`, and `--password` for a locked PDF.

```sh
omaread info book.epub              # title, author, format, sections and contents
omaread text book.epub --section 3  # the words of one section, or of the whole book
omaread search manual.pdf vec3      # where words appear, section by section
omaread highlights book.epub        # your highlights and notes, as Markdown
omaread skill install               # teach coding agents to use these commands
```

## Keys

| Reading | |
| --- | --- |
| `Space` `PgDn` / `Shift+Space` `PgUp` | Next or previous page |
| `→` `←` | Next or previous page; the other way round in a book read right to left |
| `↓` `↑` `J` `K` | Next or previous page; scroll a PDF or comic |
| `]` `[` `Home` `End` | Next, previous, first or last section |
| `S` | Reading settings: typeface, text size, line spacing, column, one page or two, alignment |
| `D` | One page, or two side by side |
| `L` | Read aloud from this page, or pause; `Esc` stops |
| `Shift+→` `Shift+←` | Listening: on or back a sentence |
| `<` `>` | Listening: slower or faster |
| `P` | Time left in the chapter or book, the page, or the percent read |
| `A` | How pages turn |
| `+` `−` `0` | Larger, smaller, or reset text and pages |
| `F` | Full screen |

| Finding your way | |
| --- | --- |
| `T` | Contents |
| `Ctrl+N` | Notebook: bookmarks, highlights and notes (`Tab` filters) |
| `G` | Skim the book, or go to a page |
| `/` `Ctrl+F`, `N` `Shift+N` | Find in the book, and the next or previous match |
| `Backspace` `Shift+Backspace` | Back to where a jump left, and on again |
| `Tab` `Shift+Tab` `Enter` | Choose a link or note on the page, and open it |

| Marking | |
| --- | --- |
| `B` | Bookmark the page, or remove its bookmark |
| `H` | Highlight the words chosen; click a highlight for its color, a note, copying or looking up |
| `Ctrl+C` | Copy the words chosen |

| Comics and PDFs | |
| --- | --- |
| `W` `I` | Fit to the width, tint like the theme |
| `C` | Trim the white margins |
| `V` | Panel by panel, or whole pages |
| `R` | Right to left, as manga, or left to right |
| `Ctrl`+scroll, pinch | Zoom around the pointer |

| Library | |
| --- | --- |
| `O` | Open a book or document, also by dropping it on the window |
| Hold `Space` | Preview the selected book on the shelf, then release to put it back |
| arrows, `Enter`, `Delete` | Choose a book, open it, or forget it |
| `Home` `End` | Go to the first or last book on the shelves |
| `PgUp` `PgDn` | Move one screen of shelves up or down |
| `Ctrl`+`Z` | Put back the book just forgotten |
| `S` `Tab` `/` `V` | Order, which books, search, shelf, covers or a list |
| `T` | Books, comics or documents only |
| `L` | On the shelf: how the spines look |
| `-` `+` `0` `Z` | On the shelf: a shelf more in view, a shelf fewer, the usual, or every shelf |
| `M` | Mark a book finished, or not |
| `Esc` | Back to the library |
| `?` `Q` | Show the keys, quit |

## How it reads

- **EPUB**: each chapter is laid out as text, its stylesheet applied by Omaread itself, since Qt's rich text understands little of the CSS books are set with. The table of contents comes from the EPUB 3 nav document, or the EPUB 2 NCX, and the notes from what EPUB 3 marks as footnotes and endnotes. A copy-protected EPUB says that it is, and stays closed.
- **PDF**: drawn page by page with poppler, as Signed draws them, with its outline, links, and words to search and copy.
- **Comics**: the images in a ZIP, RAR, 7z or tar archive, in page-number order, and their `ComicInfo.xml`. Panels are found by the gutters between them.
- **Markdown**: one section for each first- and second-level heading, which make up the table of contents.
- **Text**: split into sections of about 20,000 characters, always between paragraphs, or between lines where a text has no blank ones.

## Building

You need Qt 6 (base, declarative, multimedia, svg, wayland, imageformats), poppler-qt6, libarchive, and CMake, all of which Omarchy already installs. The tests also use `qpdf`.

```sh
bin/build    # cmake into build/
bin/test     # build, then run the tests offscreen
cmake --install build --prefix ~/.local   # put it in the app launcher
```

## Translations

The interface follows Omarchy's language, with catalogs for its 49 languages in `src/i18n`. Translation is still in progress: the first strings are done in every language, and the rest show in English until they are. `en.json` lists every string, and the tests check each catalog against it. When strings change, `scripts/i18n-sync.py` and its workflow bring the other languages up to date.

## License

MIT. See [LICENSE](LICENSE).
