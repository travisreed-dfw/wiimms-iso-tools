# Wiimms ISO Tools (community fork)

[![CI](https://github.com/travisreed-dfw/wiimms-iso-tools/actions/workflows/ci.yml/badge.svg)](https://github.com/travisreed-dfw/wiimms-iso-tools/actions/workflows/ci.yml)

Free command line tools for Linux and macOS that convert, check and organise
Wii and GameCube game files (disc images). The main tool is called `wit`.

Typical uses:

- Turn a `.wbfs` or `.iso` game into a `.rvz` for the
  [Dolphin](https://dolphin-emu.org/) emulator, or back again.
- Turn an `.iso` or `.rvz` of a Wii game into a `.wbfs` for a USB loader on a
  real Wii.
- Check that a game file isn't damaged.
- List, rename and sort a folder full of games.

This page starts with the basics. Everything else (all formats, build
instructions, the details of RVZ, what this fork changed) is in the
[Reference](#reference) below.

## Install

**macOS** (Apple Silicon), with [Homebrew](https://brew.sh/):

```sh
brew install travisreed-dfw/tap/wiimms-iso-tools
```

**Linux**: download the file for your computer from the
[releases](https://github.com/travisreed-dfw/wiimms-iso-tools/releases)
page (`x86_64` for most PCs, `arm64` for ARM computers), then:

```sh
tar xzf wit-<version>-linux-x86_64.tar.gz
cd wit-v*/
./install.sh
```

Check that it works with `wit --version`. More ways to install, and how to
uninstall, are under [Install in detail](#install-in-detail).

## Everyday tasks

Type these in a terminal. Replace `game` with the name of your file; put
names with spaces in quotes, like `"My Game.wbfs"`.

| I want to... | Command |
|--------------|---------|
| make an RVZ for Dolphin | `wit COPY game.wbfs game.rvz` |
| make a WBFS for a Wii USB loader | `wit COPY game.iso game.wbfs` (or from `game.rvz`) |
| get a plain ISO | `wit COPY game.wbfs game.iso` |
| check that a Wii game isn't damaged | `wit VERIFY game.wbfs` |
| check that a copy has the same game data | `wit CMP game.wbfs game.rvz` |
| see all games in a folder | `wit LIST-L ~/wii` |
| see what is inside a game | `wit DUMP game.wbfs` |

The new file's type comes from its ending: `.rvz`, `.wbfs`, `.iso` and so on.
A conversion never changes the file you start with. It only writes the new
one, so you decide when to delete the old one. Run `wit CMP` on the two
first.

`wit HELP` lists every command and `wit HELP COPY` explains one. There are
more examples under [More commands](#more-commands).

## Which format should I use?

| You want to... | Use | Why |
|----------------|-----|-----|
| play in Dolphin | `.rvz` | Dolphin's own format, small and fast to load |
| play on a real Wii with a USB loader | `.wbfs` | what the loaders expect |
| store games in as little space as possible | `.wia` | the smallest, but slow to make; see [Speed and size](#speed-and-size) |
| use another program that needs it | `.iso` | the plain format that everything reads; the largest |

The game is the same in each of them, and you can convert between them in
any direction.

## Good to know

- Converting a large game takes a minute or two. Add `-P` to see a progress
  counter while it works.
- Files made from a `.wbfs` don't have the checksum of a "good dump" that
  websites list. A WBFS file leaves out the unused filler of the disc, and
  that can't be brought back. The game itself is complete.
- NKit files and Windows are not supported. On macOS there is no `wfuse`.
- Stuck? `wit HELP`, the original documentation at <https://wit.wiimm.de/>,
  or open an
  [issue](https://github.com/travisreed-dfw/wiimms-iso-tools/issues).

---

## Reference

The technical details. Contents:
[About this fork](#about-this-fork) ·
[Tools](#tools) ·
[Image formats](#image-formats) ·
[Install in detail](#install-in-detail) ·
[More commands](#more-commands) ·
[RVZ](#rvz) ·
[Tests](#tests) ·
[What changed in this fork](#what-changed-in-this-fork) ·
[Contributing](#contributing) ·
[License](#license)

### About this fork

Command line tools for Linux and macOS to list, verify, convert, extract,
compose, patch and rename Wii and GameCube disc images, and to manage WBFS
drives.

This is a maintained fork of [Wiimm/wiimms-iso-tools](https://github.com/Wiimm/wiimms-iso-tools)
by Dirk Clemens (Wiimm), whose last release was 3.05a in 2022. It merges the
pull requests that were sent upstream, fixes open issues, and adds RVZ
support, tests, CI and release builds for Linux and macOS (Apple Silicon).
See [What changed](#what-changed-in-this-fork).

The original documentation at <https://wit.wiimm.de/> still describes all
commands and options.

### Tools

| Tool    | Purpose |
|---------|---------|
| `wit`   | Wiimms ISO Tool: list, verify, convert, extract, compose, patch and rename disc images |
| `wwt`   | Wiimms WBFS Tool: format WBFS drives and partitions; add, extract, remove and check discs |
| `wdf`   | Pack and unpack WDF and CISO, unpack WIA, dump all of them and GCZ (also installed as `wdf-cat` and `wdf-dump`); it doesn't handle RVZ |
| `wfuse` | Mount a disc image, WBFS file or WBFS partition as a file system (needs FUSE) |

### Image formats

| Format | Extension | Read | Write | Notes |
|--------|-----------|:----:|:-----:|-------|
| ISO    | `.iso`    | ✓ | ✓ | plain image, written as a sparse file |
| WBFS   | `.wbfs`   | ✓ | ✓ | single-disc WBFS files and WBFS drives |
| WDF    | `.wdf`    | ✓ | ✓ | Wii Disc Format v1 and v2 |
| WIA    | `.wia`    | ✓ | ✓ | compressed: none, purge, bzip2, lzma, lzma2 |
| RVZ    | `.rvz`    | ✓ | ✓ | Dolphin's format: zstd, none, bzip2, lzma, lzma2; see [RVZ](#rvz) |
| CISO   | `.ciso`, `.wbi` | ✓ | ✓ | compact ISO |
| GCZ    | `.gcz`    | ✓ | ✓ | Dolphin's compressed format, needs zlib |
| FST    | directory | ✓ | ✓ | an extracted disc; `wit` composes it back into an image |

NKit images are not supported.

### Install in detail

#### Homebrew (macOS)

```sh
brew install travisreed-dfw/tap/wiimms-iso-tools
```

This builds `wit`, `wwt` and `wdf` from source, which takes less than a minute
and needs nothing but the Xcode command line tools. Use the full name as
shown; Homebrew refuses the short name for a tap it doesn't know yet. After
the install, `brew upgrade wiimms-iso-tools` updates the tools and
`brew uninstall wiimms-iso-tools` removes them. `wit GETTITLES` downloads
current game titles; run it again after an upgrade. The formula is in the tap
[travisreed-dfw/homebrew-tap](https://github.com/travisreed-dfw/homebrew-tap).

#### Release build

Each [release](https://github.com/travisreed-dfw/wiimms-iso-tools/releases)
has static builds for Linux x86_64 and arm64, and a build for macOS on Apple
Silicon:

```sh
tar xzf wit-<version>-linux-x86_64.tar.gz    # or -linux-arm64, -macos-arm64
cd wit-v*/
./install.sh          # installs to /usr/local, uses sudo if needed
```

`./uninstall.sh` removes it again.

The macOS build is not signed. `install.sh` removes the quarantine flag from
the installed tools. If macOS still refuses to run something from a tarball
you downloaded with a browser, clear the flag yourself:
`xattr -dr com.apple.quarantine wit-v*/`. The macOS build has no `wfuse`, and
`wwt` on real WBFS drives is untested there.

#### Build from source

Install a C compiler, GNU make and the libraries:

```sh
# Debian / Ubuntu
sudo apt install build-essential libncurses-dev zlib1g-dev libfuse-dev

# Fedora
sudo dnf install gcc make ncurses-devel zlib-devel fuse-devel

# Arch Linux
sudo pacman -S base-devel ncurses zlib fuse2
```

zlib is only needed for GCZ and FUSE only for `wfuse`; the rest builds without
them. bzip2, LZMA and zstd are bundled.

On macOS the Xcode command line tools (`xcode-select --install`) are all you
need: they include clang, make, zlib and ncurses.

Build, test and install:

```sh
cd project
make                  # or: make CC=clang
make check            # run the test suite
sudo make install     # installs to /usr/local
```

`make install` uses `sudo` by itself when the destination isn't writable, so
plain `make install PREFIX=$HOME/.local` works for a user-writable prefix.

| Variable | Default | Meaning |
|----------|---------|---------|
| `CC`     | `gcc`   | C compiler; `clang` works too |
| `PREFIX` | `/usr/local` | install location. The share path is compiled in, so pass it to `make` as well as `make install` |
| `XFLAGS` | | extra compiler flags, e.g. `XFLAGS=-flto=auto` |

`make uninstall` (or `./uninstall.sh --yes`) removes the installed files, and
`make help` lists the other targets.

After installing, `wit GETTITLES` downloads current game titles from
[GameTDB](https://www.gametdb.com/).

### More commands

```sh
wit LIST-L ~/wii                      # list all images in a directory
wit VERIFY game.wbfs                  # check hashes and signatures
wit COPY game.iso game.wbfs --wbfs    # convert (also --wdf, --wia, --rvz, --ciso, --gcz, --iso)
wit COPY game.iso game.wia --wia=lzma # convert with a chosen compression
wit COPY game.wbfs game.rvz           # WBFS to RVZ for Dolphin, and back:
wit COPY game.rvz game.wbfs
wit EXTRACT game.wbfs game-dir        # extract files and system data
wit COPY game-dir new.wbfs --wbfs     # compose an image from an extracted disc
wit CMP a.iso b.wbfs                  # compare the content of two images
wit DUMP game.wbfs                    # show IDs, region, partitions and files

wit MOVE -r ~/wii '%y/%i.wbfs'        # rename to "Title [ID6]/ID6.wbfs"

wwt FORMAT /dev/sdX1                  # make a WBFS partition (erases it!)
wwt ADD -a game.iso                   # add to the WBFS drive found automatically
wwt LIST -a                           # list discs on all WBFS drives
```

`wit HELP` lists every command and `wit HELP COPY` explains one.

#### File name escapes

`COPY`, `MOVE` and the other commands that write images replace these escapes
in the destination. If escapes are used, missing directories are created.
`--esc` selects another escape character.

| Escape | Replaced by |
|--------|-------------|
| `%i` | ID6 of the disc |
| `%n` | name stored in the disc header |
| `%t` | title from the title database, or `%n` if there is none |
| `%e` | default extension of the output format, e.g. `wbfs` |
| `%p` | directory of the source file |
| `%d` | last directory name of the source path (new in this fork) |
| `%f` | file name of the source; `%g` without and `%h` only the extension |
| `%x` | `title [ID6].ext` |
| `%y` | `title [ID6]` |
| `%+` | `ID6.wbfs` for WBFS output, otherwise `%x` |

### RVZ

RVZ is the compressed format of the [Dolphin](https://dolphin-emu.org/)
emulator. `wit` and `wwt` read and write it like any other image format, so
every conversion works directly, for example WBFS to RVZ and back, without an
ISO in between. The output type is taken from the extension `.rvz` or from
the option `--rvz[=compr]`.

```sh
wit COPY game.wbfs game.rvz                 # zstd level 5, 128 KiB chunks (Dolphin's defaults)
wit COPY game.iso  game.rvz --rvz=zstd.9    # another level, or: none, bzip2, lzma, lzma2
wit COPY game.iso  game.rvz --chunk-size 2M # chunk size: 32K to 2M, a power of 2
wit COPY game.rvz  game.wbfs                # back to WBFS (or .iso, .wdf, .wia, ...)
wit CMP  game.wbfs game.rvz                 # compare the used sectors
```

#### Speed and size

Converting to and from RVZ with the default settings is fast, about 100 MB
per second on a current laptop: a few seconds for a small game and under a
minute for a 4 GB one. The compression method decides how long it takes and
how small the file gets. Measured with one 206 MB WBFS file:

| Options | Time | Size | Use it for |
|---------|-----:|-----:|------------|
| `--rvz` (zstd level 5, 128 KiB chunks) | 3 s | 122 MB | the default; same settings as Dolphin |
| `--rvz=zstd.9` | 4 s | 121 MB | hardly worth it |
| `--rvz=lzma` | 27 s | 113 MB | a smaller file, if you can wait |
| `--rvz=lzma --chunk-size 2M` | 29 s | 106 MB | the smallest RVZ; Dolphin loads large chunks a bit slower |
| `--wia` (lzma, 40 MiB chunks) | 39 s | 83 MB | archiving, not for Dolphin (see below) |

Tips:

- Unpacking is much faster than packing with every method, so a slow method
  costs its time only once.
- Bigger chunks compress better, because more data is compressed together,
  but an emulator has to unpack a whole chunk to read a part of it.
- For the smallest archive that only `wit` has to read, WIA with its default
  settings beats every RVZ. Convert it to RVZ when you want to play it.
- `wit CMP source.wbfs new.rvz` after a conversion confirms that the copy is
  complete, before you delete the source.

Things to know:

- **Reading** supports everything Dolphin writes: all compression methods,
  all chunk sizes and the regeneration of junk data ("RVZ packing").
- **Writing** doesn't pack junk data. This doesn't matter for scrubbed sources
  like WBFS files. An unscrubbed ISO becomes larger than with Dolphin; Dolphin
  reads the result all the same.
- Like the other formats, `wit` copies only the used sectors unless you add
  `--raw`. So a round trip keeps the game data, but not the junk between the
  files.
- An RVZ or WIA decodes to the same bytes as a plain ISO copy of the source,
  unused sectors included. So `wit COPY game.wbfs game.rvz` gives the disc
  hash (`dolphin-tool verify`) of the RVZ that Dolphin makes of
  `wit COPY game.wbfs game.iso`, without the ISO in between. Images written
  by older versions decode unused sectors of a partition to empty encrypted
  sectors instead of zeros, and so does WIA with `--wia=none` or
  `--wia=purge`, where the zeros would cost 20% and more. The game data is
  the same in all of them.
- `dolphin-tool verify` reports errors in unused blocks, with low severity,
  for an image made of a scrubbed source like a WBFS file. That is the
  zeroed space, the same as in an ISO copy, and no game reads it. A scrubbed
  image never has the hash of a good dump, whatever tool converts it.
- Chunks are limited to 2 MiB when writing, because Dolphin (tested with
  v2503) reads images with larger chunks wrong, even its own. This also hits
  WIA files, where `wit` uses 40 MiB chunks by default: write a WIA that
  Dolphin shall read with `--wia=lzma@1`.

### Tests

`make check` runs [project/tests/run-tests.sh](project/tests/run-tests.sh).
It builds a tiny synthetic Wii disc, so no game data is needed, and checks
conversions to and from every format, the compression methods and chunk sizes
of WIA and RVZ, extract and recompose, `wwt` on a WBFS file, and regression
tests for the fixed issues.

To also verify and round-trip your own images:

```sh
WIT_TEST_IMAGES=~/wii make check
```

The images are only read. Disc images are in `.gitignore`; never commit them.

CI builds with gcc and clang on Linux x86_64 and arm64 and with Apple clang on
macOS arm64, runs the tests, does an LTO build with type-mismatch checks, and
tests install, `GETTITLES` and uninstall. Pushing a `v*` tag publishes release
builds.

The test suite checks RVZ only against `wit` itself. Compatibility with
Dolphin was checked by hand with `dolphin-tool` v2503 in both directions;
[AGENTS.md](AGENTS.md) describes how to repeat that.

### What changed in this fork

Pull requests that were sent upstream:

| PR | Change | Author |
|----|--------|--------|
| [#8](https://github.com/Wiimm/wiimms-iso-tools/pull/8)   | more robust `fallocate` detection | TobiX |
| [#13](https://github.com/Wiimm/wiimms-iso-tools/pull/13) | ignore build outputs (the `.gitignore` part) | fpiesche |
| [#14](https://github.com/Wiimm/wiimms-iso-tools/pull/14) | `"%s"` format strings for `-Werror=format-security` | trofi |
| [#23](https://github.com/Wiimm/wiimms-iso-tools/pull/23) | keep more Latin-1 characters in file names | phacoxcll |
| [#36](https://github.com/Wiimm/wiimms-iso-tools/pull/36) | build fixes for arm64 and non-GNU awk | thebillington |
| [#37](https://github.com/Wiimm/wiimms-iso-tools/pull/37) | uninstall script, now generated like `install.sh` | sgrontflix |
| [#38](https://github.com/Wiimm/wiimms-iso-tools/pull/38) | sort titles before loading them | alberic89 |

PR #3 was already fixed in 3.05a. The Docker and CI parts of #13 and the
macOS changes in #34 are replaced by the CI and the macOS support of this
fork.

Issues fixed:

| Issue | Fix |
|-------|-----|
| [#5](https://github.com/Wiimm/wiimms-iso-tools/issues/5)   | `MOVE '%X'` named games after their channel: a channel's ID4 line in the title file deleted the game's ID6 entry |
| [#9](https://github.com/Wiimm/wiimms-iso-tools/issues/9)   | RVZ images can be read and written, see [RVZ](#rvz) |
| [#16](https://github.com/Wiimm/wiimms-iso-tools/issues/16) | `MOVE` creates missing directories like `COPY` |
| [#18](https://github.com/Wiimm/wiimms-iso-tools/issues/18) | native builds for macOS on Apple Silicon |
| [#19](https://github.com/Wiimm/wiimms-iso-tools/issues/19) | builds with clang (`make CC=clang`) |
| [#26](https://github.com/Wiimm/wiimms-iso-tools/issues/26) | `install.sh` on macOS printed `xattr` errors for other programs' files: it now touches only the tools it installs |
| [#27](https://github.com/Wiimm/wiimms-iso-tools/issues/27) | LTO builds failed because a stale copy of `dclib-utf8` declared functions with the wrong types |
| [#29](https://github.com/Wiimm/wiimms-iso-tools/issues/29) | `DOLPATCH` accepts `0x`-prefixed hex in Riivolution XML |
| [#30](https://github.com/Wiimm/wiimms-iso-tools/issues/30) | new `%d` escape for the source's directory name |
| [#31](https://github.com/Wiimm/wiimms-iso-tools/issues/31) | `GETTITLES` works for normal users: it downloads to a temp directory and uses `sudo` only to install |
| [#32](https://github.com/Wiimm/wiimms-iso-tools/issues/32) | `wwt` tried to open `/dev/0`, `/dev/1`, … on systems with LVM or LUKS (`dm-N`) devices |

Not reproducible with 3.05a and later: #12 (file dates are kept; a test covers
it) and #28 (auto-detected WBFS drives work; its log shows the `/dev/N` bug
fixed by #32).

Not planned: composing GameCube images (#24), NKit support (#10), Windows
builds, and macOS builds for Intel. The remaining open issues are questions or
feature requests.

Found and fixed in this fork:

- WIA images could contain a wrong byte in a partition sector that began or
  ended with a zero byte. Images made by older versions can be checked with
  `wit VERIFY` or `wit CMP` against their source.
- WIA and RVZ decoded unused sectors of a partition to empty encrypted
  sectors, where a plain ISO copy has zeros, so the disc hash differed from
  the ISO's. A zeroed sector inside a partition came back with other bytes,
  even with `--raw`. See [RVZ](#rvz).
- `make PREFIX=...` was ignored by make 3.81, and `install.sh` always asked
  for `sudo`, even for a destination the user can write to.

Also: code shared between `wit` and `wwt` instead of copied, dead code
removed, `PREFIX` support and a `make uninstall` target.

### Contributing

Issues and pull requests are welcome. Please run `make check` before opening a
pull request and add a test with bug fixes.

### License

GPL-2.0-or-later, see [project/gpl-2.0.txt](project/gpl-2.0.txt).
Copyright © 2009–2022 Dirk Clemens (Wiimm), plus the contributors listed above.

The bundled libraries keep their own licenses: bzip2 (`project/src/libbz2`),
the LZMA SDK (`project/src/lzma`) and Zstandard (`project/src/zstd`, BSD or
GPL-2.0).
