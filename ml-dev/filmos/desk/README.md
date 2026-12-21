# mfdark: M-Film's darkroom on a computer

Develops the rolls on an M-Film card with the camera's own darkroom code (`../fos_dev.c`), so the
prints have the in-camera look: the film's colour tables from the card, its glow and its grain.
Reads CR2 and CR3 (the EOS R's RAW; not C-RAW). Linux, or any POSIX system with a C compiler; and
Windows 10 (1903) or later, cross-built from Linux with llvm-mingw: `make windows` gives a static
`out/win/mfdark.exe` (prints byte-identical to Linux's at Small, Large and Full).

It only reads the card. Prints go to a folder of their own: one per roll (`R007 Nov28 Portra400/`),
holding a JPEG per frame (named after its RAW), `SHEET.JPG` (the contact sheet), a copy of the roll's
log, and `darkroom.log` (the darkroom's own log lines, for when a frame fails).

```
make                    # out/mfdark
make install            # ~/.local/bin/mfdark
mfdark -l /media/$USER/EOS_DIGITAL                       # the rolls on the card
mfdark /media/$USER/EOS_DIGITAL                          # every roll, Full size, into "M-Film prints"
mfdark -r 7 -s large -f velvia50 -o ~/Pictures/rolls /media/$USER/EOS_DIGITAL
```

| Option | |
|---|---|
| `-l` | list the rolls and stop |
| `-r N` | only roll N (repeat for more) |
| `-n N` | only frame N of those rolls (repeat for more); the contact sheet keeps the others' prints |
| `-s small\|medium\|large\|full` | print size, default `full` |
| `-f FILM` | develop as another film (its key: `portra400`, `velvia50`, `hp5` ...) |
| `-o DIR` | where the prints go (default `M-Film prints`); never the card |
| `-t DIR` | colour tables (default `CARD/ML/DARKROOM`) |
| `-m FILE` | extra films (default `CARD/ML/data/FOSFILMS.BIN`) |
| `-j N` | frames at once (default: cores and free memory) |
| `-d` | date stamp on the prints |
| `-F` | develop frames again whose JPEG is already there |
| `-v` | the darkroom's log on the terminal too |
| `--worker` | for a program driving mfdark (the GUI): JSON lines on stdout (rolls, progress, stage, latent image, errors), same prints byte for byte: [WORKER.md](WORKER.md) |
| `--list-json` | the rolls (and films) as one JSON document, for the GUI's roll list: [WORKER.md](WORKER.md) |

## Sizes

| Size | EOS R print | How |
|---|---|---|
| small | 720 × 480 | the camera's screen print |
| medium | 2240 × 1493 | 3 × 3 sensor pixels to a print pixel |
| large | 3360 × 2240 | 2 × 2 (one red, two green, one blue: nothing interpolated) |
| full | 6720 × 4480 | every sensor pixel, Malvar-He-Cutler demosaic. Computer only (`FOS_FULL`), not in the camera build |

Full takes about 4 s and 190 MB a frame on an i5 NUC, four frames at once.

## Known limits

- At Full, a stock whose clump is wider than the camera's tap table reaches (1.5 px: CineStill 800T,
  HP5, Gold 200 ...) gets its grain from a kernel designed for that clump, to the shape the table was
  fitted to (`wide_grain` in fos_dev.c, `FOS_FULL` only). It measures as Large's grain at twice the
  width, and takes about twice as long to develop (8 s a frame against 4).
- The tables have to match this build's films: a card from an older M-Film build may say
  "no colour table" (`darkroom.log` names the file). Use `-t` and `-m` with a kit's `ML/DARKROOM` and
  `ML/data/FOSFILMS.BIN` from the same version as this source.
- Paths to the RAW and the prints must stay under 128 characters (the darkroom's buffers).
