# Notes for coding agents

This is a community fork of Wiimm's ISO Tools (`wit`, `wwt`, `wdf`, `wfuse`).
README.md covers what the tools do, how to build them and what changed from
upstream. This file covers how to work on the repo and open problems.

## Rules

- **Linux CLI only.** Don't add macOS or Windows support or GUI work. Old
  upstream code paths for other systems can stay but needn't be maintained.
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
| `project/src/` | the tools; `lib-wia.c` is the WIA format, `lib-sf.c` the file layer |
| `project/dclib/` | Wiimm's general C library |
| `project/setup/`, `project/templates/` | install scripts and docs, filled in by `make` (`@@VAR@@` placeholders) |
| `project/tests/run-tests.sh` | test suite (`make check`); builds a synthetic disc with `make-test-disc.py`, so no game data is needed |
| `.github/workflows/ci.yml` | CI: gcc and clang on x86_64 and arm64, an LTO build, install/uninstall, lint; a `v*` tag publishes release tarballs |

The version is `VERSION_NUM` in `project/Makefile`; release notes go in
`project/templates/module/last-history.txt`. Builds print the git commit
(`v3.06-fork.1 git 222ad4f8`), not upstream's SVN revision.

## Building and testing

The maintainer's machine is an arm64 Mac, which can't build the Linux target,
so build in Docker. This image has everything the build, tests and lint need:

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

## Open problem: WIA images wrong on arm64 with clang, in CI only

**Symptom.** On run 46720728042 (commit b530342, a push to `master`), the
`test (arm64, clang)` job failed all seven WIA comparisons, and its re-run
(attempt 2) failed the same way:

```
FAIL  WIA equals ISO           ! ISOs differ: ISO:t.iso : WIA:t.wia
FAIL  back-wia.iso equals ISO  (WIA converted back to ISO)
FAIL  WIA none/purge/bzip2/lzma/lzma2 equals ISO
```

Every other format passed, as did gcc on arm64 and both compilers on x86_64.

**What that tells us.**
- The WIA *file* is wrong, not just the reader: converting it back to ISO
  gives different data, and `wit` wrote it without an error.
- Compression "none" fails too, so the bug is in WIA code shared by all
  compressions (partition data, hash handling, the group and exception
  tables), not in bzip2 or LZMA.
- It's tied to the job, not random per process. Both attempts of that run
  failed, all seven tests failed within each job, and the tag push of the
  *same commit* (run 46720739046) passed on the same runner type.
- Failing and passing jobs had the same runner image
  (`ubuntu24-arm64/20261122.193`) and the same clang (`1:18.0-59~exp2`).
  So it isn't a toolchain difference.
- About ten other CI runs, plus six runs of a temporary diagnostic workflow,
  all passed. The diagnostic runs all landed on Neoverse-N2 CPUs. Nobody
  recorded the CPU of the failing jobs.

**Ruled out locally** (all in Docker on arm64, none reproduced it):
- Debian clang 19: 40 WIA conversions and compares in a loop.
- Ubuntu 24.04 clang 18 (CI's compiler), with CI's exact build and test
  commands, and with environment sizes padded from 0 to 4 KB.
- `MALLOC_PERTURB_` with several values, when writing and when reading.
- valgrind `--track-origins=yes` on writing and reading WIA with a clang `-g`
  build: no invalid reads or uninitialised values. The only report was a
  `memcpy` whose source and destination are the *same* address, which is
  harmless (still worth finding: it suggests a copy that could also be called
  with partly overlapping buffers).

**Leading theories.**
1. *Uninitialised memory or an out-of-bounds read* in the WIA writer whose
   contents depend on the process environment (the branch and tag runs differ
   in `GITHUB_REF` and similar variables) or on code layout.
2. *An overlapping `memcpy`.* glibc picks its `memcpy` per CPU, and GitHub's
   arm64 pool may mix CPU types, so the same binary could behave differently
   on different hosts.
3. *CPU-dependent code in OpenSSL's SHA1* (CI links it; see above). Unlikely
   to be wrong itself, but a bug in how `wit` calls it could show up on only
   some CPUs.

clang warns about `-Waddress-of-packed-member` in `src/lib-wia.c` (e.g.
`&disc->raw_data_size` and `&disc->group_size` passed to `write_data`). Unaligned
access is legal on arm64, so this is probably not it, but it's in the right
code.

**Suggested next steps.**
1. Build with clang sanitizers and run `make check`:
   `XFLAGS='-g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer'`
   (ASan reports `memcpy-param-overlap`), then separately
   `-fsanitize=memory -fsanitize-memory-track-origins` (MemorySanitizer
   finds uninitialised reads that valgrind can miss; build without OpenSSL,
   zlib and FUSE so every library is instrumented). The Makefile strips
   binaries; turn that off for readable reports.
2. Add a CI step that logs the CPU (`lscpu`, `grep -m1 'CPU part' /proc/cpuinfo`)
   so a future failure can be tied to hardware.
3. If the sanitizers find nothing, add a manually triggered workflow that
   runs the WIA tests with clang on 20 or so arm64 runners at once. Arm64
   runners are free for public repos.

**Evidence already in place.** When a `wit CMP` test fails, `run-tests.sh`
reruns it with `-vv` and prints where the images differ. CI uploads the
small files of failed tests as the `failed-test-files-*` artifact.
The failed job logs (job IDs 142905107634 and 142917445025) are on GitHub
for about 90 days.

**Impact.** Release tarballs are built with gcc, which has never failed this
test on either architecture.
