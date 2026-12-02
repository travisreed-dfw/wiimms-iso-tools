#!/usr/bin/env bash
#
# Test suite for Wiimms ISO Tools. Run it with 'make check' or directly:
#
#   tests/run-tests.sh                  # synthetic disc only (used by CI)
#   WIT_TEST_IMAGES=DIR tests/run-tests.sh
#                                       # also test every *.wbfs/*.iso in DIR
#
# WIT_BIN selects the directory with the built tools (default: project/).
# Disc images in WIT_TEST_IMAGES are only read, never modified or copied
# outside the temporary work directory.

set -u

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN="$(cd "${WIT_BIN:-$HERE/..}" && pwd)"
export PATH="$BIN:$PATH"

WORK="$(mktemp -d)"
# WIT_TEST_KEEP=DIR: keep the small files of failed runs (not the sparse ISOs)
keep_files()
{
    [[ -n ${WIT_TEST_KEEP:-} ]] && ((fail)) || return 0
    mkdir -p "$WIT_TEST_KEEP"
    (cd "$WORK" && find . -maxdepth 1 -type f ! -name '*.iso' -size -50M \
	-exec cp -p {} "$WIT_TEST_KEEP" \;)
}
trap 'keep_files; rm -rf "$WORK"' EXIT
cd "$WORK" || exit 1

pass=0
fail=0
failed=()

#------------------------------------------------------------------------------
# helpers

ok()	# NAME COMMAND...  -> passes if COMMAND exits with 0
{
    local name="$1"; shift
    if "$@" >"$WORK/out.log" 2>&1
    then
	((pass++)); printf '  ok    %s\n' "$name"
    else
	((fail++)); failed+=("$name"); printf '  FAIL  %s\n' "$name"
	sed 's/^/        | /' "$WORK/out.log" | tail -15
	if [[ $1 == wit && $2 == CMP ]]	# show where the images differ
	then
	    local args=("${@:3}")
	    command wit --no-color CMP -vv "${args[@]/#-q/-v}" 2>&1 | tail -25 | sed 's/^/        > /'
	fi
    fi
}

eq()	# NAME EXPECTED ACTUAL
{
    if [[ $2 == "$3" ]]
    then
	((pass++)); printf '  ok    %s\n' "$1"
    else
	((fail++)); failed+=("$1"); printf '  FAIL  %s\n        | expected: %s\n        | actual:   %s\n' "$1" "$2" "$3"
    fi
}

section() { printf '\n== %s\n' "$*"; }

# The script must run with bash 3.2 and BSD tools (macOS): no ${var^^},
# no globstar, no GNU-only options like 'cp --sparse' or 'touch -d'.
upper() { printf '%s' "$1" | tr '[:lower:]' '[:upper:]'; }

wit() { command wit --no-color "$@"; }
wwt() { command wwt --no-color "$@"; }

#------------------------------------------------------------------------------
section "tools"

for tool in wit wwt wdf wfuse
do
    [[ $tool = wfuse && ! -x $BIN/wfuse ]] && continue	# needs libfuse
    ok "$tool --version" command $tool --version
done
ok "wit HELP" command wit HELP

#------------------------------------------------------------------------------
section "partition scanner (#32)"

eq "sda"	"sda"		"$(wtest PARTLINE '   8        0  976762584 sda' 2>/dev/null | tail -1)"
eq "nvme"	"nvme1n1p2"	"$(wtest PARTLINE ' 259        2  499039232 nvme1n1p2' 2>/dev/null | tail -1)"
eq "dm-0"	"dm-0"		"$(wtest PARTLINE ' 253        0  487373824 dm-0' 2>/dev/null | tail -1)"
eq "header"	"-"		"$(wtest PARTLINE 'major minor  #blocks  name' 2>/dev/null | tail -1)"

#------------------------------------------------------------------------------
section "compose a synthetic disc"

python3 "$HERE/make-test-disc.py" fst
ok "compose ISO from directory"	wit COPY -q fst t.iso
ok "verify ISO"			wit VERIFY -q t.iso
eq "disc ID"	"WTST01"	"$(wit ID6 t.iso)"
eq "file list" "./files/hello.txt" "$(wit FILES t.iso | grep hello)"

#------------------------------------------------------------------------------
section "conversions round-trip"

for fmt in wbfs wdf wia rvz ciso gcz
do
    FMT="$(upper "$fmt")"
    ok "ISO -> $FMT"		wit COPY -q t.iso "t.$fmt" "--$fmt"
    ok "$FMT equals ISO"	wit CMP -q t.iso "t.$fmt"
    ok "$FMT -> ISO"		wit COPY -q "t.$fmt" "back-$fmt.iso"
    ok "back-$fmt.iso equals ISO"	wit CMP -q t.iso "back-$fmt.iso"
done
for c in none purge bzip2 lzma lzma2
do
    ok "WIA compression $c"	wit COPY -q t.iso "c-$c.wia" "--wia=$c"
    ok "WIA $c equals ISO"	wit CMP -q t.iso "c-$c.wia"
done

#------------------------------------------------------------------------------
section "WIA keeps zeros at sector edges"

# Sparse writing skips zeros at both ends of a buffer, and WIA prefilled its
# partition buffer with a non-zero empty sector. Encrypted sectors that begin
# or end with zeros came back with other bytes there. A freshly composed disc
# hits that only by chance (the title key is random), so force it.
wit COPY -q t.iso edge.iso		# a sparse copy
eq "sectors patched" "ok" "$(python3 - edge.iso <<'PYTHON'
import sys
SECTOR = 0x8000
DATA = 0xF800000 + 0x20000	# data of the first partition
n = 0
with open(sys.argv[1], "r+b") as f:
    for off in range(DATA, DATA + 0x400000, SECTOR):
        f.seek(off)
        if any(f.read(SECTOR)):
            for pos in (off, off + SECTOR - 4):
                f.seek(pos)
                f.write(bytes(4))
            n += 1
print("ok" if n else "no used sector found")
PYTHON
)"
for c in none purge lzma
do
    ok "edge ISO -> WIA $c"		wit COPY -q edge.iso "edge-$c.wia" "--wia=$c"
    ok "edge WIA $c equals ISO"	wit CMP -q edge.iso "edge-$c.wia"
done

#------------------------------------------------------------------------------
section "WIA and RVZ keep unused sectors"

# A WIA or RVZ must decode to the same bytes as a plain ISO copy, so that
# 'wit COPY a.wbfs b.rvz' gives the image that Dolphin makes of the ISO.
# Unused sectors of a partition are zeros in the ISO, which isn't a valid
# encrypted sector: They came back as an encrypted empty sector, and with
# --raw as garbage, because the padding of the hash block got lost.
#
# zero.iso has 14 MiB of zeroed sectors in its partition. That covers
# sectors in a written group, groups that are never written, and with a
# chunk size of 2 MiB several of them, which then share their data.
#
# WIA with the methods 'none' and 'purge' is left out: It still stores the
# unused sectors as empty sectors, because the zeros would enlarge it a lot.
cp -R fst fst-zero
python3 -c 'open("fst-zero/files/fill.bin","wb").write(bytes(range(256))*0x10000)'
ok "compose ISO with a 16 MiB file"	wit COPY -q fst-zero zero.iso
eq "sectors zeroed" "ok" "$(python3 - zero.iso <<'PYTHON'
import sys
DATA = 0xF800000 + 0x20000	# data of the first partition
MiB = 0x100000
with open(sys.argv[1], "r+b") as f:
    f.seek(0, 2)
    if f.tell() < DATA + 16 * MiB:
        print("partition too small")
    else:
        f.seek(DATA + 2 * MiB)
        f.write(bytes(14 * MiB))
        print("ok")
PYTHON
)"
for c in wia wia=bzip2 wia=lzma@1 rvz rvz=none rvz=lzma
do
    ok "zero ISO -> $c"		wit COPY -q zero.iso zero.img "--$c"
    ok "$c equals ISO"		wit CMP -q zero.iso zero.img
    ok "$c equals ISO, raw"	wit CMP -q --raw zero.iso zero.img
    rm -f zero.img
done
for size in 32K 2M
do
    ok "zero ISO -> RVZ $size"		wit COPY -q zero.iso "zero-$size.rvz" --rvz=none --chunk-size "$size"
    ok "RVZ $size equals ISO, raw"	wit CMP -q --raw zero.iso "zero-$size.rvz"
done
# 14 MiB of zeros are at least 6 groups of 2 MiB: stored once, not 6 times
eq "unused groups share their data" "shared" \
	"$( (( $(wc -c < zero-2M.rvz) < 10 * 1048576 )) && echo shared || echo "not shared" )"

# the conversion this is for: WBFS -> RVZ gives the same as WBFS -> ISO
ok "WBFS -> ISO"			wit COPY -q t.wbfs plain.iso
ok "WBFS -> RVZ"			wit COPY -q t.wbfs direct.rvz
ok "WBFS -> RVZ equals ISO, raw"	wit CMP -q --raw plain.iso direct.rvz
ok "ISO -> WIA equals ISO, raw"	wit CMP -q --raw plain.iso t.wia
rm -rf fst-zero zero.iso zero-*.rvz plain.iso direct.rvz

#------------------------------------------------------------------------------
section "RVZ (#rvz)"

# RVZ recreates junk data from a seed. The generator was verified against
# images made by Dolphin and against an independent implementation.
eq "junk data generator" "9db90a0434b74ec05ab4ac767dd371293dd936d8" \
			"$(wtest RVZ-JUNK 2>/dev/null | tail -1)"

eq "RVZ file type"	"RVZ/WII" "$(wit FILETYPE -H t.rvz | awk '{print $1}')"
ok "RVZ -> WBFS"		wit COPY -q t.rvz from-rvz.wbfs
ok "WBFS equals ISO"		wit CMP -q t.iso from-rvz.wbfs
ok "WBFS -> RVZ"		wit COPY -q from-rvz.wbfs from-wbfs.rvz
ok "RVZ equals ISO"		wit CMP -q t.iso from-wbfs.rvz

for c in none bzip2 lzma lzma2
do
    ok "RVZ compression $c"	wit COPY -q t.iso "c-$c.rvz" "--rvz=$c"
    ok "RVZ $c equals ISO"	wit CMP -q t.iso "c-$c.rvz"
done

# zstd is the default, but only if the tools were built with libzstd
if wit COPY -q t.iso c-zstd.rvz --rvz=zstd >/dev/null 2>&1
then
    ok "RVZ zstd equals ISO"	wit CMP -q t.iso c-zstd.rvz
    eq "RVZ default is zstd" "00000005" "$(od -An -tx1 -j 0x4c -N4 t.rvz | tr -d ' \n')"
else
    echo "  (built without zstd)"
fi

# chunk size: 128 KiB by default, 32 KiB to 2 MiB possible. The edge ISO has
# hash exceptions, which are split to the chunks if they are below 2 MiB.
eq "RVZ default chunk size" "00020000" "$(od -An -tx1 -j 0x54 -N4 t.rvz | tr -d ' \n')"
for size in 32K 128K 1M 2M 8M
do
    ok "RVZ chunk size $size"	wit COPY -q edge.iso "edge-$size.rvz" --rvz=lzma --chunk-size "$size"
    ok "RVZ $size equals ISO"	wit CMP -q edge.iso "edge-$size.rvz"
done
eq "RVZ chunk size limit" "00200000" "$(od -An -tx1 -j 0x54 -N4 edge-8M.rvz | tr -d ' \n')"

rejected()  # COMMAND... -> prints "rejected" if COMMAND fails
{
    "$@" >/dev/null 2>&1 && echo accepted || echo rejected
}
eq "RVZ rejects purge"	"rejected" "$(rejected wit COPY -q t.iso x.rvz --rvz=purge)"
eq "WIA rejects zstd"	"rejected" "$(rejected wit COPY -q t.iso x.wia --wia=zstd)"
rm -f edge.iso

#------------------------------------------------------------------------------
section "extract and recompose"

ok "extract"			wit EXTRACT -q t.iso ext
ok "extracted file content"	cmp ext/files/hello.txt fst/files/hello.txt
ok "recompose"			wit COPY -q ext re.iso
ok "recomposed equals ISO"	wit CMP -q t.iso re.iso

#------------------------------------------------------------------------------
section "timestamps (#12)"

touch -t 202001020304.05 t.iso
wit COPY -q t.iso ts.wia --wia=purge && wit COPY -q ts.wia ts.iso
eq "WIA purge keeps date" "2020-01-02" "$(date -r ts.iso +%F)"

#------------------------------------------------------------------------------
section "MOVE creates directories (#16)"

wit COPY -q t.iso m.wbfs --wbfs
ok "MOVE to new directory"	wit MOVE -q m.wbfs 'moved_%I/%I.wbfs'
ok "moved file exists"		test -f moved_WTST01/WTST01.wbfs

#------------------------------------------------------------------------------
section "escapes (#30)"

mkdir -p lib/my_game && cp moved_WTST01/WTST01.wbfs lib/my_game/
eq "%d is the source directory" \
    "lib/my_game-WTST01.wbfs" \
    "$(wit MOVE -t lib/my_game/WTST01.wbfs 'lib/%d-%I.wbfs' | sed -n 's/.* -> //p')"

#------------------------------------------------------------------------------
section "DOLPATCH (#29)"

dolpatch()  # XML -> prints the 4 patched bytes
{
    cp fst/sys/main.dol p.dol
    printf '%s\n' "$1" > p.xml
    wit DOLPATCH -q p.dol xml=p.xml >/dev/null 2>&1
    od -An -tx1 -j 0x110 -N4 p.dol | tr -d ' \n'
}
eq "value without 0x"	"11223344" "$(dolpatch '<memory offset="0x80004010" value="11223344"/>')"
eq "value with 0x"	"11223344" "$(dolpatch '<memory offset="0x80004010" value="0x11223344"/>')"
eq "original with 0x"	"aabbccdd" "$(dolpatch '<memory offset="0x80004010" original="0x10111213" value="0xAABBCCDD"/>')"
eq "wrong original"	"10111213" "$(dolpatch '<memory offset="0x80004010" original="0x99999999" value="0xAABBCCDD"/>')"

#------------------------------------------------------------------------------
section "titles (#5)"

printf 'WTST01 = Test Game\nWTST = Test Channel\n' > game-first.txt
printf 'WTST = Test Channel\nWTST01 = Test Game\n' > channel-first.txt
eq "ID6 before ID4"	"Test Game" "$(wit LIST -H --titles game-first.txt t.iso | sed 's/^WTST01 *//')"
eq "ID4 before ID6"	"Test Game" "$(wit LIST -H --titles channel-first.txt t.iso | sed 's/^WTST01 *//')"
eq "TITLES keeps both"	"2" "$(wit TITLES / game-first.txt | grep -c '^WTST')"

#------------------------------------------------------------------------------
section "wwt on a WBFS file"

truncate -s 1G drive.wbfs
ok "FORMAT"		wwt FORMAT -q --force drive.wbfs
ok "ADD"		wwt ADD -q -p drive.wbfs t.iso
eq "LIST"		"WTST01" "$(wwt LIST -p drive.wbfs | awk '/^WTST01/ {print $1}')"
ok "CHECK"		wwt CHECK -q -p drive.wbfs
ok "EXTRACT"		wwt EXTRACT -q -p drive.wbfs WTST01=from-wbfs.iso
ok "extracted equals ISO" wit CMP -q t.iso from-wbfs.iso
ok "REMOVE"		wwt REMOVE -q -p drive.wbfs WTST01
eq "empty after REMOVE"	"" "$(wwt LIST -p drive.wbfs | awk '/^WTST01/ {print $1}')"

#------------------------------------------------------------------------------
# optional: real disc images

if [[ -n ${WIT_TEST_IMAGES:-} ]]
then
    images=()
    while IFS= read -r img
    do
	images+=("$img")
    done < <(find "$WIT_TEST_IMAGES" -type f \( -iname '*.wbfs' -o -iname '*.iso' \
		-o -iname '*.wdf' -o -iname '*.wia' -o -iname '*.ciso' \) | sort)
    for img in ${images[@]+"${images[@]}"}
    do
	id="$(wit ID6 "$img")"
	section "real image $id ($(basename "$img"))"
	ok "$id verify"			wit VERIFY -q "$img"
	for fmt in iso wdf wia rvz ciso wbfs
	do
	    FMT="$(upper "$fmt")"
	    ok "$id -> $FMT"		wit COPY -q "$img" "real.$fmt" "--$fmt"
	    ok "$id $FMT equals source"	wit CMP -q "$img" "real.$fmt"
	    # WIA and RVZ decode to the same bytes as the ISO, also if unused
	    [[ $fmt == wia || $fmt == rvz ]] \
		&& ok "$id $FMT equals ISO, raw" wit CMP -q --raw real.iso "real.$fmt"
	    [[ $fmt == iso ]] || rm -f "real.$fmt"
	done
	rm -f real.iso
    done
    ((${#images[@]})) || echo "  (no images found in $WIT_TEST_IMAGES)"
fi

#------------------------------------------------------------------------------

printf '\n%d passed, %d failed\n' "$pass" "$fail"
((fail)) && printf '  failed: %s\n' "${failed[@]}"
exit $((fail > 0))
