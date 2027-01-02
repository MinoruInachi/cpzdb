# cpzdb — Card Database for M5Stack CardputerZero

A card database app for the M5Stack CardputerZero.
Start it from the CardputerZero launcher (APPLaunch) as "CPZDB".

## Features

| Feature | How |
|---|---|
| Design your own form (add, delete, reorder and rename fields) | Field design screen (`G`) |
| Default values for new records (today's date, etc.) | `Enter` on the field design screen, then "Default" |
| Free placement of fields on the form, fixed text, boxes and lines | Form layout screen (`L` on the design screen, or the menu) |
| Field types | Text / Number / Date / Time / Check / Radio / Category / Note |
| List view and card (form) view | `Enter` in the list; `Esc` / `Tab` on the card |
| Multiple views (columns, 3 sort keys, filter) | Select view `V`, edit `E`, switch with number keys |
| SMART filters | `[Author] = Jack* AND NOT [Read]` etc. (see below) |
| Find (F2 Find) and find next | `S` / `N` |
| Notes (long text per record) | Note field with a multi-line editor |
| Categories (multiple choice from a list) | Pick with `Space`, confirm with `Enter` |
| Smart clips (format a record) | Run with `L`, append to clip.txt with `W`, export the whole view with `A` |
| Totals (count, sum, average, min, max; subtotals by group or month) | `T` (list and card), then `G` to group |
| Add, duplicate and delete records | `A` / `P` / `D` |
| Undo / redo changes to records | `U` / `Shift+U` (list and card) |
| Exchange with other formats | CSV import (new database / append / update by key) and export (view / all fields) |
| Multiple database files | File list (`O`): create, open, delete (to the trash), restore |
| Automatic daily backups | File list (`O`), then `B` |

The interface (menus, help, messages, type names, etc.) is in English. Data (field names and
values) is shown exactly as entered.

On first launch the app creates an English sample database, "Books" (8 public-domain classics).

## Keys

As is customary on the CardputerZero, `F` `X` `Z` `C` act as ↑ ↓ ← →
(they type normal letters while you are entering text). Press `H` at any time for help.
`Fn+J` (or Ctrl+Alt+S) saves a screenshot to `~/Pictures/Screenshots/`, as in the launcher.
While a "Working... N%" box is shown, Esc cancels the operation (see [File formats](#file-formats)).

**List**

| Key | Action |
|---|---|
| ↑↓ | Select record |
| ←→ | Scroll columns left / right |
| Enter / Tab | Card view |
| 1–9 | Switch view |
| A / P / D | Add / duplicate / delete |
| U / Shift+U | Undo / redo (see [Undo and redo](#undo-and-redo)) |
| S / N | Find / find next |
| V / E | Select / edit view |
| G | Field design |
| L | Smart clip |
| T | Totals (see [Totals](#totals)) |
| M | Menu (CSV, rename, etc.) |
| O | File list |
| Esc | Go to the file list (Esc in the file list quits) |
| Q | Quit |

**Card**

| Key | Action |
|---|---|
| ↑↓ | Select field |
| ←→ | Previous / next record |
| Enter | Edit the field (notes open a full-screen editor; Esc to confirm) |
| Space | Toggle a check / cycle a radio |
| Esc / Tab | Back to the list |

**Form layout** (`L` on the field design screen, or "Form layout" in the menu)

Fields can be placed anywhere on the card. Positions use a grid of one half-width character
by one row; the form is 53 characters wide and up to 60 rows tall (whatever does not fit on
screen scrolls vertically on the card).

| Key | Action |
|---|---|
| Arrows | Move the selected item |
| `-` / `=` (Shift+←→) | Change width (value box, box, horizontal line) |
| `[` / `]` | Change the label (field name) width; 0 means no label |
| `,` / `.` (Shift+↑↓) | Change height (note box, box, vertical line) |
| N / Tab, P | Select next / previous item |
| Enter | Set width, height and position numerically; add or delete items, etc. |
| T | Place fixed text (headings, separators) |
| B | Place a box (around the selected item) |
| L | Place a line (horizontal below the selected item, vertical to its right) |
| D | Delete fixed text, a box or a line |
| R | Reset to automatic layout (one column) |
| Esc | Back |

Boxes are drawn on the outer edge of grid cells, horizontal lines through the vertical middle
of a row, and vertical lines through the horizontal middle of a column. Because a box is drawn
over the edges of the fields, to surround an item give the box the same rows as the item and
one extra character on each side (a box placed with `B` gets exactly that size).

Once you move anything, the database uses a free layout, and ↑↓ on the card and the order of
new-record entry follow the form from top to bottom, left to right. The sample Books database
uses a free-layout form.

Adding a record with `A` starts "new entry" mode: Enter moves to the next field (Esc ends it).
On keyboards with function keys you can also use F1 help, F2 find, F3 add, F4 card/list,
F5 clip, F6 view, F7 note, F8 delete, F9 design, F10 menu.

### Undo and redo

`U` in the list or on the card takes back the last change to a record, one step at a time:
adding, duplicating or deleting a record, or editing one field. A deleted record returns to its
original place. The last 100 changes are kept (fewer if they contain very long notes).

- `Shift+U` redoes what you have just undone, also one step at a time. Once you change a record
  again, the undone steps can no longer be redone.
- The history is lost when you quit, open a file, delete a field, change a field's type or
  import a CSV file into the database. None of those, nor other changes to the form, views and
  clips, can be undone.

### Totals

`T` in the list or on a card totals the records shown in the current view; if the view has a
filter, only the matching records are included. Numbers show count, sum, average, minimum and
maximum; dates and times show count, minimum and maximum; checks show how many are checked.

Press `G` (or `Enter`) and choose a field to get subtotals for each of its values. You can group
by text, category, radio and check fields, and by dates (per month, year or day).

| Key | Action |
|---|---|
| ↑↓ | Select a row; the field selected in the overall totals is the one used for subtotals |
| ←→ | Show columns that do not fit on the screen |
| G / Enter | Choose the field to group by |
| N | Total the next field (in subtotals) |
| Esc | Back |
| T | Return to the list (or to the card, if opened from there) |

- Blank values are not included in counts or averages. In subtotals, a "Count" column (records
  that have a value) appears only when some values are blank; the average is the sum divided by
  this count.
- A record with several categories is counted in each of them, so the subtotals can add up to
  more than "(Total)".
- Groups follow the order of the options for category and radio fields, and the order of the
  values otherwise. Records without a value are collected in "(blank)" at the end.

## Input rules

- Date: `2026-12-31` `2026/12/31` `12/31` `20261231` `2026年12月31日` `today` `+7` `-1`
- Time: `13:30` `1330` `1:30pm` `15時20分` `now`
- Number: `1,234.5` (full-width digits are accepted). The number of decimals can be set in the field settings.
- Check: toggle with `Space` (`y` / `n` also work)
- Category: select several candidates with `Space`. "Type in…" accepts free input separated by `;`.

### Default values

Each field can have a value that is filled in when you add a record with `A`. On the field
design screen (`G`), press `Enter` on a field and choose "Default". Leave it blank for no default.

- `today`, `+7` and `-1` for dates and `now` for times are worked out when the record is added.
  A date such as `12/31` is fixed to the year in which you set it.
- Notes can have a default too, which is handy as a template for a diary or a checklist.
- If you go back to the list with `Esc` without confirming any field, the new record is cancelled.
  To keep a record with just its defaults, confirm any one field with `Enter`.
- Defaults are used only when adding with `A`, not for existing records, duplicates or CSV import.
- Changing a field's type converts its default as well, or clears it if it does not fit.

## View filters

```
[Author] = Jack*          wildcards * ? (case-insensitive)
[Price] >= 1000           numbers, dates and times compare by type
[Published] < 1900-01-01  dates can use today ([Due] <= today)
[Genre] = Poetry          a category matches if any of its values matches
[Title] : island          : means "contains"
[Read]                    checked (value is not empty)
dog                       some field contains "dog"
NOT ... / AND / OR / ( )  ! & | also work; words side by side mean AND
```

Japanese input works in the filter box. Full-width symbols and spaces typed with the IME on
(`［都市］＝東京＊　ＯＲ　…`) are treated like their half-width forms, and full-width letters and
digits match half-width ones.

## Smart clips

`[field name]` in the template is replaced with the record's value (`[today]` is today's date).

```
[Author]. [Title] ([Published])
Genre: [Genre]  Price: [Price]
```

## Where data is stored

Data is stored in `~/cpzdb/` (change it with the `CPZDB_DIR` environment variable).

- `*.cdx` / `*.cdb` … the databases (indexed format / JSON format), saved automatically on every change (formats below).
- `*.csv` … CSV import sources / export targets (UTF-8 with BOM, CRLF)
- `clip.txt` … smart clip output

CSV import treats the first line as headers and fills fields with the same names.
For new fields, the type is guessed from the contents: date / number / note (contains line breaks) / text.

### Updating from a CSV file

To bring back a CSV file that you exported and edited in a spreadsheet, use "Import CSV (update by key)"
in the menu (`M`). Choose the file, then the key field that identifies a record (a product number, for
example). Records with the same key are updated and the other rows are added as new records. The key can
be a text, number, date or time field.

Before anything changes, the app shows how many records will be updated and added and how many values
will be erased. Press `Enter` to import or `Esc` to cancel.

- Columns and records that are not in the CSV stay as they are. Deleting a row in the CSV does not delete the record.
- **A blank cell erases the current value.** To leave a field alone, remove its whole column from the CSV.
- A cell that does not fit the field's type (text in a number column, for example) leaves the current value.
- Rows are skipped if the key is blank, if the same key is on two or more rows of the CSV, or if two or
  more records have that key. The numbers of the first 10 skipped rows are shown (the header is row 1).
- Keys match regardless of upper or lower case and full or half width, and the numbers `1` and `1.0` are
  the same key. If a spreadsheet has turned `007` into `7`, a text key no longer matches; suspect this
  when the "Add" count is higher than you expect.
- The import cannot be undone, but the app makes a backup just before it, which you can restore with `B`
  (see "Backups" below).

### Trash

`D` in the file list moves the database file to the trash instead of erasing it. `T` in the file
list shows the trash, newest first; press `Enter` on a file to restore it or delete it permanently,
or choose "Empty trash" at the end of the list.

- If a database with the same name exists when you restore, the restored file gets a new name
  (`Books_2.cdx`); nothing is overwritten.
- Files stay in the trash, and use storage, until you delete them there.
- The trash is the folder `~/cpzdb/.trash/`. Each file name starts with the time it was deleted
  (`20270101-123456_Books.cdx`).

### Backups

Before the first change of each day is saved, the app copies the database file as it was, so that
you can go back after a mistake such as a wrong CSV import. The last 5 copies of each database are kept.
Updating from a CSV file makes another copy just before it starts, even if there is already one from
that day. At most two copies are kept per day: the first and the latest.

`B` in the file list shows the backups of the selected database, newest first. Press `Enter` on one
to restore it or delete it. Restoring makes a new file (`Books_2.cdx`) and leaves both the current
database and the backup as they are. "Show all files" also lists backups of databases that you have deleted.

- No copy is made on days when you only look at data or switch views, for a database created that
  day, for files over 20 MB, or when the storage is almost full (the app shows a message).
- Backups are in `~/cpzdb/.backup/`, on the same storage as the databases. To be safe if the card
  or the device fails, also copy `~/cpzdb/` to another machine.

### File formats

There are two formats, told apart by the file extension. When a file is opened, its contents are also checked to tell which format it is in.

- **Indexed, `.cdx`** (default for new databases): an append-only log of record chunks plus an index from record id to file position.
  - Editing, adding or deleting a record appends only that record, and one record can be read without reading the rest.
  - Opening a file reads only the index. Records are read when they are shown, and only the few hundred most recently used stay in memory, so a database can be larger than the device's memory.
    - Memory use is about 30–60 bytes per record (the index and the current view's order).
    - Filters, sorting and search read every record from start to end. On a Raspberry Pi 500, 200,000 records take about 0.5 seconds to sort or filter and about 1.7 seconds to search; the device is slower.
    - Editing one record re-places only that record in the current view.
    - For large databases (2,000 records or more), the sorted or filtered order of the current view is saved in the file when you quit or switch files. If no record has changed since, the next open uses it without reading the records (200,000 records: 0.5 s → 0.03 s).
    - When something takes longer than 0.3 seconds, a "Working... N%" box shows the progress. Esc cancels it:
      - filter / sort: the view shows all records unsorted, with a message
      - search, CSV export, smart clip "all", format conversion: nothing is written and nothing changes
      - CSV import: records imported so far are kept (cancelling while guessing field types imports nothing); for an update by key, import the file again to do the rest
      - saving (including compaction) and changing a field's type cannot be cancelled, because stopping halfway would leave the data inconsistent
    - CSV import reads the file a row at a time (once to guess the field types, once to import) and writes records out as it goes, so the CSV can be larger than memory.
  - Old chunks pile up, so when they outweigh the live data the file is rewritten (compacted).
  - If power is lost while saving, the half-written tail is discarded when the file is next opened. If the index is damaged, it is rebuilt by reading the log from the start.
  - The layout is described at the top of `main/model/storage.hpp`.
- **JSON, `.cdb`** (earlier versions): the whole database as one UTF-8 JSON document, rewritten on every change.
  - Existing JSON files are read and saved as JSON, so older versions of the app can still open them.
  - The whole file is loaded into memory (about 700 bytes per record), so convert large databases to the indexed format.

**Menu → Convert to indexed format / Convert to JSON format** switches the open database between the two formats. The extension changes with it (`Books.cdb` ↔ `Books.cdx`) and the original file is removed. JSON files are marked "(JSON)" in the file list. Older versions of the app cannot open indexed files, so convert back to JSON before going back to one.

## Building

Uses the [CardputerZero launcher](https://github.com/CardputerZero/launcher) repository
(SDK and cp0_lvgl). By default it looks in `../launcher`; if it is elsewhere, set
`CPZDB_LAUNCHER_ROOT`. See the launcher README for required packages.

```sh
# SDL2 simulator on a PC
CONFIG_DEFAULT_FILE=linux_sdl2_config_defaults.mk scons -j8
cd dist && ./cpzdb

# Cross build for CardputerZero (needs aarch64-linux-gnu-g++)
CONFIG_DEFAULT_FILE=linux_cross_cp0_config_defaults.mk scons -j8
scripts/make_deb.sh                      # => cpzdb_0.1.0-1_arm64.deb
scripts/deploy.sh pi@<device IP>         # copy and dpkg -i

# Building on the CardputerZero itself (untested)
scons -j4                                 # uses config_defaults.mk
```

Switching configuration files rebuilds everything.

## Tests

```sh
tests/run_tests.sh       # data model unit tests (with ASan/UBSan)
```

The SDL build can be driven automatically. `scripts/sim_run.sh script.txt [data dir]`
starts it headless and can send key presses, IME-committed text and take screenshots (BMP)
(format described in `main/ui/test_script.hpp`).

## Layout

```
main/model/   data model (no LVGL dependency): database / filter (filter expressions) / json / storage (file formats) / undo / trash / backup / totals
main/ui/      screens: app (modes and keys) / form (free-layout form) / totals_view / widgets (rows, menus, input fields, etc.)
main/src/     main.cpp
APPLaunch/    launcher .desktop file and icon (generated by scripts/make_icon.py)
tests/        unit tests
scripts/      deb packaging, deployment, simulator runs, icon generation
```
