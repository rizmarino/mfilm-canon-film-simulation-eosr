# M-Film on the Canon EOS R: what works and what doesn't

An experimental port of M-Film to the EOS R (Canon firmware 1.8.0). It runs on this fork's `eosr` branch, on
top of an EOS R build of Magic Lantern, which isn't upstream's: the
[`mfilm` branch of rizmarino/magiclantern-eosr](https://github.com/rizmarino/magiclantern-eosr/tree/mfilm).
Magic Lantern itself is still experimental on the R, so treat all of this as a test build.

Status as of **0.3.0-eosr.40** (22 December 2026), with M-Film 0.3.0's films. Every result is from one camera, one
card and one tester.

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
| Hide Canon's graphics | ✅ | Since eosr.39 (*Settings → Advanced*): Canon's exposure readout and icons stay off the HUD on a half-press or AF-ON; Canon's AF frame stays. Before eosr.39 the setting did nothing on the R |
| Light meter needle | ⚠️ | The R gives Magic Lantern no meter reading, so M-Film meters LiveView itself (centre-weighted). Needs Canon's **Exposure simulation** on, or there is no needle. Since eosr.31 the reading is mapped through a calibration made from test pictures (an even wall at −2 to +2 stops); not checked on the camera again since |
| PLAY | ✅ | Opens M-Film's prints. *Settings → Advanced → PLAY shows prints only* off gives Canon's own playback |
| Movie mode | ❌ | M-Film stays out of movie mode by design. Shoot in photo mode with the mode dial on M or Av |
| Top plate | ❌ | DSLR-only: the R is mirrorless, so it always has LiveView |

## Shooting

| | Status | Notes |
|---|---|---|
| Frame counting, the roll's log | ✅ | One line per frame in `DCIM/100EOS_R/ROLL_nnn.TXT`, with the `.CR3` name |
| RAW check | ✅ | Done from the card: a few seconds after each frame M-Film looks for its `.CR3` (the R's image-quality setting reads wrong) |
| Shots on another card | ✅ | Since eosr.38. Canon's file counter also moves for pictures taken on another card; frames from before power-on are only booked to the roll if their file is on this card |
| Loading a roll sets the film's look | ✅ | ISO, white balance in kelvin, picture style and its contrast, saturation, colour tone and sharpness |
| Film white balance shift | ❌ | Magic Lantern can't set the R's WB shift yet: skipped, harmless |
| Image quality | ⚠️ | Shoot **RAW**. C-RAW can't be developed in the camera yet (the darkroom says *C-RAW: set Image quality RAW*); JPEG can't be developed at all |

## The darkroom in the camera

| | Status | Notes |
|---|---|---|
| Developing plain RAW `.CR3` | ✅ | Since eosr.33/35 the CR3 is decoded by **Canon's own hardware decoder** (the one Canon's in-camera RAW processing uses), in milliseconds. M-Film's own decoder (bit for bit the same as LibRaw's) stays as the fallback. Prints are byte-identical to the same version's mfdark on a PC |
| Small prints (720 × 480) | ✅ | About 3–4 s a frame (from the CR3's small 1624 × 1080 raw; eosr.32 took 33–36 s) |
| Medium prints (2240 × 1493) | ✅ | About 27 s a frame, 36 s portrait, with a zoom file (3.3 MB a frame); no seams |
| Large prints (3360 × 2240) | ✅ | About 42–45 s a frame, 49–51 s portrait (eosr.36), with a zoom file (7.5 MB a frame); no seams |
| Portrait frames | ✅ | Upright at every size: Small 320 × 480 (the height of the screen's print), Medium 1493 × 2240, Large 2240 × 3360 |
| Big RAW files (over 32 MB of picture data) | ✅ | Since eosr.36 decoded by Canon's decoder too (through Canon's own decoder memory); before, they fell back to M-Film's decoder (~74 s Large) |
| Shooting and developing in one session | ✅ | Since eosr.22. Before that the camera had to be switched off and on between shooting and developing (Canon's folder-listing table filled up) |
| Several darkroom runs without switching off | ✅ | |
| INFO while developing dims the screen | ✅ | Since eosr.39: the rear screen or the EVF, whichever is in use, goes to its lowest; any button puts back the brightness it had |
| Viewing the prints in the camera | ✅ | The roll's prints on the camera's screen, and zooming into a Large print (wheel to zoom, arrows to move) |
| Prints for Wi-Fi | ⚠️ | Since eosr.40 (*Settings → Advanced → Prints for Wi-Fi*, on by default): each print is also copied next to its RAW (`DCIM/100EOS_R/1X5A1246.JPG` beside `1X5A1246.CR3`), so the camera has a RAW+JPEG picture and Camera Connect / image.canon send the print. **Switch the camera off and on after developing** before sending: until then only the RAW goes. The RAW is always sent with it, and Canon's playback shows the RAW, not the print. A JPEG the camera made itself (shot RAW+JPEG) is never replaced |
| Developing on a computer with mfdark | ✅ | This fork's `ml-dev/filmos/desk/mfdark` runs the camera's darkroom code on a PC (tried on Linux): read-only on the card, CR3 and CR2, up to a Full-size print (6720 × 4480). Its prints are byte-identical to the camera's for the same version |
| Developing with Darkrooms on a computer | 🧪 | The RAWs and roll logs are the same as on other cameras; not tried with R files yet |

## Known limits

- **Speed.** Decoding is done by Canon's hardware now (about 25 ms a frame for the full raw). What is left of a
  Medium or Large frame is copying the decoded picture out (about 3 s) and M-Film's own enlarging and grain, on a
  processor about 20 times slower than a PC's at this work. The darkroom develops at priority 0x14. Don't try
  lower numbers in `PRIO.TXT`: 0x12 froze the camera twice, and 0x0a froze it in a test.
- **Canon's RAW image processing** (Playback → RAW image processing) hangs and ends in Err 70 while Magic
  Lantern is running, even straight after start-up with nothing developed. Use M-Film's darkroom, or a card
  without Magic Lantern, for that.
- **Canon keeps the film's look.** The ISO, white balance and picture style a roll sets stay in the camera after
  M-Film closes, and after the card is swapped. Put them back by hand before shooting anything else: they
  change LiveView and Canon's own movies and JPEGs.
- **Rolls loaded and rewound without shooting** stay on the card as empty rolls.
- **A frame with no file.** After the card has been in a computer, Canon's file number can jump by one (739 →
  741). Builds before eosr.38 counted that as an exposure (the darkroom skipped it, but it used up a frame); since
  eosr.38 a number from before power-on with no file on the card isn't booked. Tried with shots on another card;
  a jump after a computer goes through the same check.
- **Stopping the darkroom part-way through a frame** is safe since eosr.27: the frame's half-written JPEG and zoom file
  are taken off the card, and the next run develops it again. Builds before that left a JPEG with its bottom black:
  delete it, then develop the roll again.
- **exFAT cards.** Builds before eosr.22 could duplicate the `ML` folder on an exFAT card (a broken folder
  listing). If the card's root shows `ML` more than once, stop using it and run `fsck.exfat` on a computer:
  it puts the original back.

## Switches on the card

Files in `ML/DARKROOM/` that change a setting without a rebuild (any content unless said):

| File | What it does |
|---|---|
| `PRIO.TXT` | `<priority> [<CR3 read size in KB>]`, e.g. `0x14 64`, the default. Priority 0 = develop in the UI task; read size 32–256 |
| `NOHWDEC.TXT` | Decode with M-Film's own decoder instead of Canon's, for comparison |
| `NOSMALL.TXT` | Small prints from the full raw instead of the CR3's small raw (slower, as before eosr.33) |
| `NODECMEM.TXT` | Big RAW files don't use Canon's decoder memory (eosr.36): they fall back to M-Film's decoder |
| `METER.TXT` | A correction for the meter needle in 1/8 stops, −40 to 40 |
| `NOSWEEP.TXT` | Turns off the fix for Canon's folder-listing table (eosr.22), for comparison |
| `NOPACE.TXT` | Turns off whole-frame screen updates (eosr.23), for comparison |

Everything M-Film does is written to `ML/FILMROLL.LOG`: the darkroom's times per frame (`dev:`), folder
listings (`fio:`, `list:`), the screen (`screen:`), the HUD (`hud:`) and the copies for Wi-Fi (`wifi:`).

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
