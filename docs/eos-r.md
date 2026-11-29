# M-Film on the Canon EOS R: what works and what doesn't

An experimental port of M-Film to the EOS R (Canon firmware 1.8.0). It runs on this fork's `eosr` branch, on
top of an EOS R build of Magic Lantern, which isn't upstream's: the
[`mfilm` branch of rizmarino/magiclantern-eosr](https://github.com/rizmarino/magiclantern-eosr/tree/mfilm).
Magic Lantern itself is still experimental on the R, so treat all of this as a test build.

Status as of **0.2.4-eosr.29** (29 November 2026). Every result is from one camera, one card and one tester.

✅ tried on the camera and works · ⚠️ works, with a limit · ❌ doesn't work on the R · 🧪 in the build, not
tried on the camera yet

## The film OS

| | Status | Notes |
|---|---|---|
| Starts with the camera, opens on the film shelf | ✅ | |
| Home with the Trash button | ✅ | Trash opens Home (the R has no Q button of its own) |
| Screen colours and pages | ✅ | Pages are drawn solid: no LiveView or Canon dialog showing through |
| Fades between screens, the shutter opening and closing | ✅ | Whole frames since eosr.23, about 14–17 frames a second. *Settings → Page fade* turns the fades off |
| Film shelf, loading a roll | ✅ | One dial on the R: the top dial moves along the films like the wheel |
| Winding on with SET (Realistic mode) | ✅ | |
| Rewinding (Realistic mode) | ✅ | |
| Touch bar | ✅ | In M-Film's screens swipes work as the wheel: through the menus, and zoom in a print, whatever Canon's touch bar (M-Fn bar) is set to. While shooting, the bar does what Canon's setting says: set to ISO speed, a swipe changes the ISO, and the roll then shoots at that ISO instead of the film's. Set it to Off to keep the film's ISO |
| Viewfinder HUD over LiveView | ✅ | Shows with a roll loaded, with the lens's aperture (since eosr.29: before, every f/1.8 lens showed f/1.6) |
| Light meter needle | ⚠️ | Since eosr.29. The R gives Magic Lantern no meter reading, so M-Film meters LiveView itself (centre-weighted). Needs Canon's **Exposure simulation** on, or there is no needle. Follows the light and the aperture; against the pictures taken it reads within about 1 stop, not calibrated finer yet |
| Movie mode | ❌ | M-Film stays out of movie mode by design. Shoot in photo mode with the mode dial on M or Av |
| Top plate | ❌ | DSLR-only: the R is mirrorless, so it always has LiveView |

## Shooting

| | Status | Notes |
|---|---|---|
| Frame counting, the roll's log | ✅ | One line per frame in `DCIM/100EOS_R/ROLL_nnn.TXT`, with the `.CR3` name |
| RAW check | ✅ | Done from the card: a few seconds after each frame M-Film looks for its `.CR3` (the R's image-quality setting reads wrong) |
| Loading a roll sets the film's look | ✅ | ISO, white balance in kelvin, picture style and its contrast, saturation, colour tone and sharpness |
| Film white balance shift | ❌ | Magic Lantern can't set the R's WB shift yet: skipped, harmless |
| Image quality | ⚠️ | Shoot **RAW**. C-RAW can't be developed in the camera yet (the darkroom says *C-RAW: set Image quality RAW*); JPEG can't be developed at all |

## The darkroom in the camera

| | Status | Notes |
|---|---|---|
| Developing plain RAW `.CR3` | ✅ | New decoder for the R's CR3, bit for bit the same as LibRaw's on 100 test images on a PC |
| Small prints (720 × 480) | ✅ | About 33–36 s a frame |
| Large prints (3360 × 2240) | ✅ | About 72–88 s a frame, with a zoom file (7.5 MB a frame); no seams |
| Portrait frames | ✅ | Upright at every size: Small 320 × 480 (the height of the screen's print), Large 2240 × 3360 in about 97 s. Before eosr.26 a Large portrait froze or restarted the camera |
| Medium prints (2240 × 1493) | ✅ | About 57 s a frame, with a zoom file (3.3 MB a frame); no seams |
| Shooting and developing in one session | ✅ | Since eosr.22. Before that the camera had to be switched off and on between shooting and developing (Canon's folder-listing table filled up) |
| Several darkroom runs without switching off | ✅ | |
| Viewing the prints in the camera | ✅ | The roll's prints on the camera's screen, and zooming into a Large print (wheel to zoom, arrows to move) |
| Developing with Darkrooms on a computer | 🧪 | The RAWs and roll logs are the same as on other cameras; not tried with R files yet |

## Known limits

- **Speed.** The R's processor is about 20 times slower than a PC at this work, and Canon's own tasks take
  about 40% of it while the darkroom runs. Most of a frame is decoding the CR3 (about 20 s); a Large print adds
  about 35 s of finishing. The darkroom develops at priority 0x14. Don't try lower numbers in `PRIO.TXT`:
  0x12 froze the camera twice, and 0x0a froze it in a test.
- **Canon keeps the film's look.** The ISO, white balance and picture style a roll sets stay in the camera after
  M-Film closes, and after the card is swapped. Put them back by hand before shooting anything else: they
  change LiveView and Canon's own movies and JPEGs.
- **A frame with no file.** After the card has been in a computer, Canon's file number can jump by one (739 →
  741). M-Film counts that as an exposure: the darkroom skips it, but it uses up a frame of the roll.
- **Rolls loaded and rewound without shooting** stay on the card as empty rolls.
- **Medium portrait prints** haven't been tried (Medium landscape and Large portrait work).
- **Stopping the darkroom part-way through a frame** is safe since eosr.27: the frame's half-written JPEG and zoom file
  are taken off the card, and the next run develops it again. Builds before that left a JPEG with its bottom black:
  delete it, then develop the roll again.
- **exFAT cards.** Builds before eosr.22 could duplicate the `ML` folder on an exFAT card (a broken folder
  listing). If the card's root shows `ML` more than once, stop using it and run `fsck.exfat` on a computer:
  it puts the original back.

## Switches on the card

Files in `ML/DARKROOM/` that change a setting without a rebuild:

| File | What it does |
|---|---|
| `PRIO.TXT` | `<priority> [<CR3 read size in KB>]`, e.g. `0x14 64`, the default. Priority 0 = develop in the UI task; read size 32–256 |
| `NOSWEEP.TXT` | Turns off the fix for Canon's folder-listing table (eosr.22), for comparison |
| `NOPACE.TXT` | Turns off whole-frame screen updates (eosr.23), for comparison |

Everything M-Film does is written to `ML/FILMROLL.LOG`: the darkroom's times per frame (`dev:`), folder
listings (`fio:`, `list:`) and the screen (`screen:`).

## Putting it on the camera

There's no release zip for the R yet: build the card files yourself.

1. Set up the camera and card for Magic Lantern on the R first:
   [install.md in magiclantern-eosr](https://github.com/rizmarino/magiclantern-eosr/blob/main/docs/eos-r/install.md).
   An exFAT card (64 GB or more) needs its boot flag set with `tools/eosr/make_bootable_exfat.py` from that repo.
2. Build: check out the `mfilm` branch of magiclantern-eosr, put the ARM toolchain on `PATH`
   ([building.md](https://github.com/rizmarino/magiclantern-eosr/blob/main/docs/eos-r/building.md)), then from this
   repo run `ML_SRC=<that checkout> bash ml-dev/build_fork.sh R.180`. The card files are in `ml-dev/out/fork-R.180/`.
3. Copy `autoexec.bin` and the whole `ML` folder to the card.
4. In Canon's menu: **Image quality RAW** (not C-RAW), photo mode, mode dial on **M** or **Av**.

To go back to Canon's menus, use a card that isn't set up for Magic Lantern; removing Magic Lantern for good is in
the same install.md. Don't rename or delete `autoexec.bin` on the card instead: the R then won't start from that card.
