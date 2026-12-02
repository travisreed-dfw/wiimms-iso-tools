# Notes for coding agents

This is a community fork of Wiimm's ISO Tools (`wit`, `wwt`, `wdf`, `wfuse`).
README.md covers what the tools do, how to build them and what changed from
upstream. This file covers how to work on the repo and past pitfalls.

## Rules

- **Linux and macOS (Apple Silicon) CLI only.** Don't add Windows support or
  GUI work. Old upstream code paths for other systems can stay but needn't be
  maintained. On macOS there is no `wfuse` (it would need macFUSE) and no
  Intel build.
- **Scripts must run on macOS too:** bash 3.2 (no `${var^^}`, no `globstar`,
  no `mapfile`), GNU make 3.81, and BSD tools (no `cp --sparse`, `touch -d`,
  `sed -i` without a suffix, `nproc`, `sha256sum`).
- **Never commit or distribute disc images.** `TestWBFS files/` holds the
  maintainer's real Wii games for local testing. It and `*.wbfs`, `*.iso`,
  `*.wia` and the other image extensions are in `.gitignore`; keep it that way.
- **No `Co-Authored-By` or other AI attribution lines** in commits or PR text.
- **Commit as you go**, in small commits with clear messages. Add a regression
  test to `project/tests/run-tests.sh` with each bug fix.
- **Text files are ASCII or UTF-8 without a BOM.** Upstream had Latin-1 files;
  they were converted. Never read or write source files as Latin-1.
  `python3 project/tests/check-encoding.py` checks this and runs in CI.
- Keep it DRY: code shared by `wit` and `wwt` lives in
  `project/src/wwt+wit-cmd.c` (included by both), not copied.

## Layout

| Path | What |
|------|------|
| `project/Makefile`, `project/setup.sh` | build; `setup.sh` probes the system and writes `Makefile.setup` |
| `project/src/` | the tools; `lib-wia.c` is the WIA and RVZ format, `lib-sf.c` the file layer |
| `project/src/libbz2/`, `lzma/`, `zstd/` | bundled compression libraries; don't edit them |
| `project/dclib/` | Wiimm's general C library |
| `project/setup/`, `project/templates/` | install scripts and docs, filled in by `make` (`@@VAR@@` placeholders) |
| `project/tests/run-tests.sh` | test suite (`make check`); builds a synthetic disc with `make-test-disc.py`, so no game data is needed |
| `.github/workflows/ci.yml` | CI: gcc and clang on Linux x86_64 and arm64, Apple clang on macOS arm64, an LTO build, install/uninstall, lint; a `v*` tag publishes release tarballs |

The version is `VERSION_NUM` in `project/Makefile`; release notes go in
`project/templates/module/last-history.txt`. Builds print the git commit
(`v3.06-fork.3 git 222ad4f8`), not upstream's SVN revision.

## Releasing

1. Set `VERSION_NUM` in `project/Makefile` and add the notes to
   `last-history.txt`. Push and wait for CI.
2. Push an annotated tag `v<version>`. CI publishes the Linux and macOS
   tarballs with `SHA256SUMS`.
3. Update `Formula/wiimms-iso-tools.rb` in the tap
   `travisreed-dfw/homebrew-tap` (checkout: `~/github/homebrew-tap`): `url`,
   `version` and the `sha256` of the tag's source tarball. Homebrew can't
   derive the version from a tag like `v3.06-fork.2`, so keep it explicit.
   Check with `brew install --build-from-source`, `brew test` and
   `brew audit --strict` before pushing.

GitHub's macOS arm64 runners are sometimes short: a job that isn't picked up
within 15 minutes is cancelled and the run shows as failed. That isn't a test
failure; rerun it with `gh run rerun <id> --failed`.

## Building and testing

The maintainer's machine is an arm64 Mac. A native build there (`cd project
&& make && make check`) tests the macOS target; copy the tree first if you
don't want build outputs in the checkout. For the Linux target build in
Docker. This image has everything the build, tests and lint need:

```sh
docker build -t wit-dev - <<'EOF'
FROM debian:stable
RUN apt-get update -qq && apt-get install -y -qq build-essential clang \
    libfuse-dev libncurses-dev zlib1g-dev libbz2-dev libssl-dev python3 xxd \
    curl sudo git shellcheck valgrind >/dev/null && rm -rf /var/lib/apt/lists/*
EOF

# copy the tree so build outputs don't land in the checkout
docker run --rm -v "$PWD":/src:ro wit-dev bash -c '
  cp -a /src/project /tmp/p && cd /tmp/p && make -j"$(nproc)" CC=clang && make check'
```

Use `--platform linux/amd64` for x86_64 and `ubuntu:24.04` to match CI's
clang 18 (Debian stable has a newer clang). `WIT_TEST_IMAGES=dir make check`
also round-trips real images; `WIT_TEST_KEEP=dir` keeps the files of failed
tests. `make distrib` must run alone from a clean tree (not with `-j`).

`setup.sh` links OpenSSL's SHA1 when `/usr/include/openssl/sha.h` exists and
uses its bundled code otherwise. GitHub's runners have `libssl-dev`
preinstalled, so CI uses OpenSSL; install `libssl-dev` locally to match.

## Things that have bitten us

- **The composed test disc is different on every run.** `wit COPY fst t.iso`
  picks a random title key, so the encrypted sectors differ each time. A bug
  that depends on the data shows up as a failure "tied to the job": every
  test on that disc fails, the next run passes. Before blaming CPU, toolchain
  or environment, compose in a loop and keep the failing ISO:

  ```sh
  for i in $(seq 200); do wit COPY -q -o fst t.iso; wit COPY -q -o t.iso t.wia
    wit CMP -q t.iso t.wia || cp --sparse=always t.iso bad$i.iso; done
  ```

  This is how the "WIA wrong on arm64 with clang, in CI only" failures of
  run 46720728042 were found: about 4% of composed discs failed there. The
  cause was sparse writing (`SparseHelper` in `lib-sf.c`), which skips zeros
  at both ends of a write buffer, while WIA prefills its partition buffer
  with a non-zero empty sector. It hit arm64 with clang most because only
  non-x86 code handles unaligned buffers bytewise, and clang's buffer was
  unaligned; with gcc and on x86_64 it needed a zero 32-bit word at a buffer
  edge. Fixed in `WriteWIA()`; the test is "WIA keeps zeros at sector edges".
- **Test RVZ and WIA against Dolphin, not only against wit.** Debian's
  `dolphin-emu` package has the command line tool, so no GUI is needed:

  ```sh
  docker build -t wit-dolphin - <<'EOF'
  FROM debian:stable
  RUN apt-get update -qq && apt-get install -y -qq --no-install-recommends \
      dolphin-emu >/dev/null && rm -rf /var/lib/apt/lists/*
  EOF
  docker run --rm -v "$PWD":/w wit-dolphin /usr/games/dolphin-tool \
      convert -i /w/t.iso -o /w/t.rvz -f rvz -c zstd -b 131072 -l 5
  ```

  Dolphin writes ISOs through Docker's file sharing as full files, not
  sparse: 4.7 GB for each single layer disc. Delete them as you go; a full
  disk also hangs Docker Desktop.

  Compare its decode with `wit COPY --raw` (plain `COPY` skips unused
  sectors). Use a real game from `TestWBFS files/` too: the synthetic disc
  has no junk data and few hash exceptions.
- **Dolphin reads chunks larger than 2 MiB wrong** (v2503, WIA and RVZ, even
  its own files; wit reads them right). So wit never writes such a RVZ. Don't
  take a mismatch with Dolphin at these sizes as a wit bug.
- **bzip2 reads direct from the `FILE`**, so `WFile_t::file_off` is stale
  afterwards and `SeekF()` to the same offset does nothing. RVZ groups that
  share their data triggered that; `decompress_data()` resets the position.
- **zstd is bundled** as one generated file, `project/src/zstd/zstd.c`
  (about 2 MB). Don't edit it; `src/zstd/README.txt` says how to regenerate
  it from a verified release. `NO_ZSTD=1 make` builds without it.
- `SparseHelper` is only safe for formats whose untouched areas read as
  zeros. Keep that in mind when a write function prefills a buffer.
- **A WIA or RVZ must decode to the same bytes as the plain ISO copy**
  (`wit CMP --raw a.iso a.rvz`), so that a direct WBFS to RVZ has the disc
  hash of Dolphin's RVZ of that ISO. `wit CMP` without `--raw` doesn't see
  the difference, it skips unused sectors. Zeros aren't a valid encrypted
  sector: they are stored as their decrypted bytes plus hash exceptions,
  also for the padding of the hash block, and a group without data would
  decode to empty encrypted sectors instead, so `write_unused_part_groups()`
  writes the untouched ones. WIA `none` and `purge` are left out on purpose
  (`keep_zeros` in `lib-wia.c`): the files grew by 20% to 57%. Check a
  change with `dolphin-tool verify -a sha1` on the ISO and on wit's file.
- clang warns about `-Waddress-of-packed-member` in `src/lib-wia.c`. Unaligned
  access is legal on arm64 and x86_64, so it is harmless there.
