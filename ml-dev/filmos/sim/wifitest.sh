#!/usr/bin/env bash
# Prints for Wi-Fi (FS_WIFI, eosr.40): each developed print's JPEG also beside its RAW, by the RAW's
# name, so the camera has a RAW+JPEG picture its Wi-Fi sends. On the problem card (mkcard.sh --problems):
#  - on: every developed RAW frame gets the copy, byte-identical to its print's JPEG; a JPEG the
#    camera made itself beside a RAW (RAW+JPEG) is left as it is; a roll shot as JPEG is untouched;
#  - off (the setting hidden, as on a desktop): no copy anywhere;
#  - a roll developed before with it off gets the copies of its frames when the darkroom visits it again;
#  - Delete roll (prints only) takes our copies, never the camera's own JPEG.
#   ./wifitest.sh [--sanitize]
set -euo pipefail
cd "$(dirname "$0")"
san=; [ "${1:-}" = --sanitize ] && san=-san
make -s "out/sim$san" out/mkcr2
sim=./out/sim$san
fail=0
ok()  { echo "ok    $1"; }
bad() { echo "FAIL  $1"; fail=1; }
twins() { find "$1/DCIM" -regextype posix-extended -regex '.*/[0-9]{3}[A-Z0-9_]{5}/[^/]*\.JPG' | sort; }

# ---- on, from the start
W=out/cardw
CARD=$W ./mkcard.sh --problems >/dev/null
# the camera's own JPEG beside a RAW (shot RAW+JPEG): roll 007 frame 3
printf '\xff\xd8\xff\xe1 Canon EOS R, not ours \xff\xd9' > "$W/DCIM/100CANON/_MG_0507.JPG"
canon_md5=$(md5sum < "$W/DCIM/100CANON/_MG_0507.JPG")
jpegroll_md5=$(cat "$W"/DCIM/100CANON/IMG_050[1-4].JPG | md5sum)
log=out/wifitest-on.log
FOS_WIFI=1 FOS_CARD=$W/ "$sim" scenes/darkroom_problems.txt - > "$log" 2>&1
made=$(grep -c ' beside its RAW (' "$log" || true)
dev=$(grep -cE 'roll [0-9]{3} frame [0-9]+ developed in' "$log" || true)
[ "$made" -gt 0 ] && [ "$made" = $((dev - 1)) ] && ok "on: a copy for each developed frame but the RAW+JPEG one ($made of $dev)" \
    || bad "on: $made copies for $dev developed frames"
n=0
while read -r twin; do
    base=$(basename "$twin")
    print=$(find "$W/DCIM" -mindepth 2 -maxdepth 2 -path '* *' -name "$base" | head -1)
    if [ -z "$print" ] || ! cmp -s "$twin" "$print"; then bad "on: $twin differs from its print ($print)"; else n=$((n + 1)); fi
done < <(grep -o 'wifi: .* beside its RAW' "$log" | sed 's/^wifi: //; s/ beside its RAW$//')
[ "$n" = "$made" ] && ok "on: every copy byte-identical to its print's JPEG ($n)"
grep -qF "wifi: out/cardw/DCIM/100CANON/_MG_0507.JPG is the camera's own JPEG: left as it is" "$log" \
    && [ "$(md5sum < "$W/DCIM/100CANON/_MG_0507.JPG")" = "$canon_md5" ] \
    && ok "on: the camera's own JPEG beside its RAW left as it is" || bad "on: the camera's own JPEG was touched"
[ "$(cat "$W"/DCIM/100CANON/IMG_050[1-4].JPG | md5sum)" = "$jpegroll_md5" ] \
    && ok "on: a roll shot as JPEG untouched" || bad "on: a roll shot as JPEG was changed"
grep -q "wifi: can't" "$log" && bad "on: a copy failed: $(grep -m1 "wifi: can't" "$log")" || ok "on: no copy failed"

# Delete roll, prints only, on 007: our copies go with the prints, the camera's own JPEG stays
FOS_WIFI=1 FOS_CARD=$W/ "$sim" scenes/delete_prints.txt - >> "$log" 2>&1
[ ! -e "$W/DCIM/100CANON/_MG_0505.JPG" ] && [ ! -e "$W/DCIM/100CANON/_MG_0508.JPG" ] \
    && ok "delete prints: our copies gone" || bad "delete prints: our copies of 007 still there"
[ -e "$W/DCIM/100CANON/_MG_0507.JPG" ] && [ "$(md5sum < "$W/DCIM/100CANON/_MG_0507.JPG")" = "$canon_md5" ] \
    && ok "delete prints: the camera's own JPEG stays" || bad "delete prints: the camera's own JPEG went"
grep -qF "lab: roll 007: deleted prints, 0 left" "$log" && ok "delete prints: 0 left" || bad "delete prints: not 0 left"

# ---- off (hidden): nothing beside the RAWs; then on, the next visit adds the copies
O=out/cardw0
CARD=$O ./mkcard.sh --problems >/dev/null
before=$(twins "$O")
FOS_CARD=$O/ "$sim" scenes/darkroom_problems.txt - > out/wifitest-off.log 2>&1
[ "$(twins "$O")" = "$before" ] && ! grep -q 'wifi:' out/wifitest-off.log && ok "off: no copy anywhere" || bad "off: a copy was made"
grep -q 'Prints for Wi-Fi' out/wifitest-off.log && bad "off: the setting shows" || :
FOS_WIFI=1 FOS_CARD=$O/ "$sim" scenes/darkroom_problems.txt - > out/wifitest-later.log 2>&1
later=$(grep -c ' beside its RAW (' out/wifitest-later.log || true)
[ "$later" -gt 0 ] && ok "later: a roll visited again gets its copies ($later)" || bad "later: no copies on the next visit"
while read -r twin; do
    print=$(find "$O/DCIM" -mindepth 2 -maxdepth 2 -path '* *' -name "$(basename "$twin")" | head -1)
    cmp -s "$twin" "$print" || bad "later: $twin differs from its print"
done < <(grep -o 'wifi: .* beside its RAW' out/wifitest-later.log | sed 's/^wifi: //; s/ beside its RAW$//')

[ -n "$san" ] && grep -lE 'runtime error: |(ERROR|SUMMARY): [A-Za-z]+Sanitizer' out/wifitest-*.log && bad "sanitizer reports" || :
[ $fail = 0 ] && echo "wifitest: all passed" || echo "wifitest: FAILED"
exit $fail
