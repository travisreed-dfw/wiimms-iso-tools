Zstandard 1.5.7 as a single source file
=======================================

zstd.c is generated from the official release of Zstandard
(https://github.com/facebook/zstd, dual licensed BSD / GPLv2, see LICENSE and
COPYING). It is needed for RVZ images, which usually are compressed with zstd.
zstd.h and zstd_errors.h are unchanged copies of lib/zstd.h and
lib/zstd_errors.h.

To update, download and verify the release tarball, then run in its directory
build/single_file_libs:

    python3 combine.py -r ../../lib -x legacy/zstd_legacy.h \
        -o zstd.c /path/to/src/zstd/zstd-in.c

zstd-in.c is build/single_file_libs/zstd-in.c without ZSTD_MULTITHREAD (the
tools don't link pthread) and without the dictionary builder. It is the
input of the generator only and isn't compiled.

Release used: zstd-1.5.7.tar.gz
SHA256: eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3
