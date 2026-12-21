# mfdark --worker: JSON lines for a program driving mfdark

`mfdark --worker` takes the same options as `mfdark` and develops the same prints, byte for byte.
Only what it says changes: stdout becomes **one JSON object a line** (UTF-8, `\n` ended), each with
an `"ev"` naming the event. Nothing else is written to stdout. stderr stays for usage errors.
The GUI (`~/ml/mfdark-gui`) runs it as a subprocess and reads the lines as they come.

```
mfdark --worker -l [-o DIR] [-f FILM] CARD                 # the films and the rolls, then "end"
mfdark --list-json [-o DIR] [-f FILM] CARD                 # the same, as one JSON document
mfdark --worker [-r N]... [-n N]... [-s SIZE] [...] CARD   # develop; events while it works
```

`--list-json` writes one document (one line): `{"mfdark": version, "proto", "card", "tables",
"films_file", "films_file_ok", "films": [film...], "rolls": [roll...]}` with the same film and roll objects as the events below; warnings and errors go
to stderr as plain text (exit 1 on a fatal one, nothing on stdout). It is what the GUI's roll list
(`mfdark-gui/src/rolls.rs`, `LIST_ARGS`) runs.

`-n N` (also without `--worker`) develops only frame N of the picked rolls (repeat for more).
Frames left alone keep their place on the contact sheet when their print is already there, so
`-r 7 -n 12 -F` redoes one frame and SHEET.JPG still shows the whole roll.

Paths are as mfdark builds them (relative when `-o` / CARD are). A byte in a path that isn't UTF-8
is sent as U+FFFD, so every line parses as UTF-8 (such a path can't be opened from the event).
Fields marked `?` are left out or `null` when they don't apply. Unknown events and fields are to
be ignored: `proto` goes up only when a field changes meaning.

## Every run

| ev | fields | when |
|---|---|---|
| `hello` | `proto` (1), `version` ("0.3.0-eosr.32"), `pid`, `card` | first line |
| `warning` | `msg`, `roll?`, `frame?` | not fatal (no FOSFILMS.BIN, a size not made for want of memory, ...) |
| `error` | `fatal: true`, `msg` | the run stops (exit 1): no DCIM, no roll logs, prints on the card, can't make the folder |
| `log` | `msg`, `roll?`, `frame?` | with `-v`: the darkroom's own log lines (also in the roll's `darkroom.log`) |

## -l: the rolls

| ev | fields |
|---|---|
| `film` | `index`, `key`, `brand`, `name`, `process`, `shortname`, `iso`, `table`: every film of this build and the card's FOSFILMS.BIN, for "develop as" |
| `roll` | below, one per roll, oldest first (sort as you like) |
| `end` | `rolls` (how many), `tables`, `films_file`, `films_file_ok` |

`table` is the film's colour table (`LOOKnn.LUT`, nn = `index`) in the tables folder: `ok` (there and
made for this film's look), `stale` (made for another version of the film: its frames would fail
"no colour table"), `missing`, or `bad` (not a table, or cut short). Nothing is developed to find
out. `tables` is the folder looked in (`-t`, else CARD/ML/DARKROOM); `films_file?` the
FOSFILMS.BIN read (`-m`, else the card's; null: none, the built-in films only) and `films_file_ok`
whether it read (false: not a film file this mfdark knows, e.g. another version's; the built-in
films only). A card from an older M-Film shows as some `stale` tables: `-t` / `-m` at a newer
kit's `ML/DARKROOM` and `ML/data/FOSFILMS.BIN` develop it without touching the card.

`roll`: `number`, `film` (the log's key), `gone` (that film isn't in this build), `film_brand?`,
`film_name?`, `exposures`, `shot` (highest frame number logged), `logged`, `raws` (RAW files found),
`jpeg_only`, `missing` (a RAW logged but not on the card), `loaded` ("2026-12-01 10:00"), `last`
(its last frame's time), `rewound` (a log says `# rewound`), `folder` ("DCIM/100EOS_R"), `logs`
(paths of its ROLL_nnn.TXT), `develop_as?` (the film key `-f` or the log picks; null if unknown),
`prints_dir?` (where its prints go under `-o`), `prints_sheet?` (its SHEET.JPG there), `prints`
(frames with a print there), and `frames`. These are the prints on THIS computer: the names
`developed` / `sheet` are left to the camera darkroom's own prints (ML/DARKROOM), which mfdark
doesn't report (nor whether the roll is still in the camera).

| field | |
|---|---|
| `no`, `name` | frame number, the file name the log gives |
| `path?` | the RAW (or JPEG) on the card; null = not on the card |
| `raw` | a CR2 / CR3 (false: shot as JPEG, nothing to develop) |
| `when`, `fstop` | "2026-12-01 10:01", "2.8" (may be "") |
| `jpeg?` | where its print is / will be |
| `printed`, `thumb?` | print and thumbnail there (`thumb`: see below) |

## Developing

Order for each roll: `roll_start`, then per frame `frame_skip`, or `frame_start` ... `frame_end`
(frames run `-j` at once, so their events interleave: key them by `roll` + `frame`), then
`roll_end`; `done` last.

| ev | fields |
|---|---|
| `roll_skip` | `roll`, `film`, `msg`: the film isn't in this build |
| `roll_start` | `roll`, `film`, `film_brand`, `film_name`, `dir`, `size`, `jobs`, `shot`, `develop` (the frame numbers it will develop, in order) |
| `frame_skip` | `roll`, `frame`, `name`, `reason` (`jpeg_only`, `no_raw`, `developed_before`), `msg`; `jpeg` + `thumb` for `developed_before` |
| `frame_start` | `roll`, `frame`, `name`, `pid` (the frame's process), `jpeg` |
| `progress` | `roll`, `frame`, `p` (0..1000, as the camera's darkroom), `stage`, `stage_no`, `ms` since the frame started |
| `latent` | `roll`, `frame`, `path`, `w` 360, `h` 240, `final` |
| `frame_error` | `roll`, `frame`, `error`: why the darkroom gave the frame up ("no colour table for this film on the card", "CRX: bad mdat header", ...) |
| `frame_made` | `roll`, `frame`, `jpeg`, `w`, `h` (the JPEG's), `size` (made), `wanted` |
| `frame_end` | `roll`, `frame`, `name`, `ok`, `secs`; ok: `jpeg`, `thumb`; else `error` (killed by a signal, path too long, fork / CreateProcess), or `exit` (after a `frame_error`), or `cancelled: true` |
| `roll_end` | `roll`, `developed`, `failed`, `skipped`, `sheet?` (SHEET.JPG written) |
| `done` | `developed`, `failed`, `skipped`, `secs`, `exit` (the process's exit code: 1 if any frame failed) |

`frame_end` is each started frame's last word: a frame whose process dies without a `frame_error`
still gets one (`error: "killed by signal 9"`).

**Stages** (`stage` / `stage_no`, `fos_dev_doing`), with the camera's names for them:

| stage | no | camera says |
|---|---|---|
| `mixing` | 0 | Mixing the chemistry (opening the RAW, the film's table) |
| `developing` | 1 | Exposing the paper (reading the RAW: most of the time; the latent image comes up) |
| `fixing` | 2 | Developer |
| `drying` | 3 | Fixer · wash (the JPEG) |
| `done` | 4 | |
| `failed` | 5 | (not sent: see `frame_error`) |
| `enlarging` | 6 | Enlarging (Medium / Large / Full: the big print) |

A stage can pass within one step and not be seen (`drying` often is at Full).

**Latent image**: `ROLLDIR/.work/NN.latent.pgm`, binary PGM (`P5`, 360 x 240, 8-bit grey), the
print as the RAW is read: rough luminance, 255 (paper) where nothing has been read yet. Rewritten
every 250 ms while reading, replaced by rename (never half written); `final: true` once, the whole
picture, as reading ends. Read it when the event comes; the next one replaces it.

**Thumbnail** (`thumb`): `ROLLDIR/.work/NN.thumb`, raw RGB, 120 x 80, 3 bytes a pixel, top row
first, no header (what the contact sheet is made from).

## Stopping

SIGTERM or SIGINT to mfdark's pid: the frames under way are stopped, their part-made JPEG, work and
latent files taken off, each gets `frame_end` with `cancelled: true` (a frame that was just through
keeps its print and gets `ok: true`), then `cancelled` (`signal`, `developed`, `failed`) and mfdark
exits 128 + the signal. Prints already made stay. SIGTERM to the whole process group works the same
(mfdark still takes the files off); SIGKILL to mfdark leaves part-made files behind.

**Windows** (`mfdark.exe`, `make windows`) has no signals: write a line `cancel` to mfdark's stdin
(keep stdin a pipe for that; anything else on it is ignored, and stdin closing does nothing). It is
SIGTERM there: the same events, `signal: 15`, exit code 143. Ctrl+C / Ctrl+Break in a console is
SIGINT (`signal: 2`, exit 130). Killing mfdark.exe (TerminateProcess) takes its frames' processes
with it (a job object) but leaves part-made files behind, as SIGKILL does. Its paths use `/`
between folders (`C:/Users/...`) and are UTF-8. A frame's process is mfdark.exe again, so the
`pid` of `frame_start` is that process's.

## Example

```
{"ev":"hello","proto":1,"version":"0.3.0-eosr.32","pid":468320,"card":"card/"}
{"ev":"roll_start","roll":901,"film":"portra400","film_brand":"KODAK","film_name":"Portra 400","dir":"out/R901 Dec01 Portra400","size":"full","jobs":4,"shot":5,"develop":[1,2,3]}
{"ev":"frame_start","roll":901,"frame":1,"name":"1X5A0226.CR3","pid":468321,"jpeg":"out/R901 Dec01 Portra400/1X5A0226.JPG"}
{"ev":"frame_skip","roll":901,"frame":4,"name":"1X5A0999.CR3","reason":"no_raw","msg":"no RAW file on the card"}
{"ev":"progress","roll":901,"frame":1,"p":212,"stage":"developing","stage_no":1,"ms":1210}
{"ev":"latent","roll":901,"frame":1,"path":"out/R901 Dec01 Portra400/.work/01.latent.pgm","w":360,"h":240,"final":false}
{"ev":"frame_made","roll":901,"frame":1,"jpeg":"out/R901 Dec01 Portra400/1X5A0226.JPG","w":6720,"h":4480,"size":"full","wanted":"full"}
{"ev":"frame_end","roll":901,"frame":1,"name":"1X5A0226.CR3","ok":true,"secs":8.1,"jpeg":"out/R901 Dec01 Portra400/1X5A0226.JPG","thumb":"out/R901 Dec01 Portra400/.work/01.thumb"}
{"ev":"roll_end","roll":901,"developed":3,"failed":0,"skipped":2,"sheet":"out/R901 Dec01 Portra400/SHEET.JPG"}
{"ev":"done","developed":3,"failed":0,"skipped":2,"secs":18.0,"exit":0}
```
