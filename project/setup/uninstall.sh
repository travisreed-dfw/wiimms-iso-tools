#!/usr/bin/env bash

    #####################################################################
    ##                 __            __ _ ___________                  ##
    ##                 \ \          / /| |____   ____|                 ##
    ##                  \ \        / / | |    | |                      ##
    ##                   \ \  /\  / /  | |    | |                      ##
    ##                    \ \/  \/ /   | |    | |                      ##
    ##                     \  /\  /    | |    | |                      ##
    ##                      \/  \/     |_|    |_|                      ##
    ##                                                                 ##
    ##                        Wiimms ISO Tools                         ##
    ##                      https://wit.wiimm.de/                      ##
    ##                                                                 ##
    #####################################################################
    ##                                                                 ##
    ##   This file is part of the WIT project.                         ##
    ##   Visit https://wit.wiimm.de/ for project details and sources.  ##
    ##                                                                 ##
    ##   Copyright (c) 2009-2021 by Dirk Clemens <wiimm@wiimm.de>      ##
    ##                                                                 ##
    #####################################################################
    ##                                                                 ##
    ##   This file uninstalls the distribution.                        ##
    ##                                                                 ##
    #####################################################################


#------------------------------------------------------------------------------
# options: --yes (don't ask), --no-sudo (already root or installing to a
# user-writable path)

assume_yes=0
try_sudo=1
for arg in "$@"
do
    case "$arg" in
	-y|--yes)	assume_yes=1 ;;
	--no-sudo)	try_sudo=0 ;;
	*)		echo "usage: $0 [--yes] [--no-sudo]" >&2; exit 1 ;;
    esac
done

#------------------------------------------------------------------------------
# settings (filled in by the Makefile, same values as install.sh)

BASE_PATH="@@INSTALL-PATH@@"
BIN_PATH="$BASE_PATH/bin"
SHARE_PATH="@@SHARE-PATH@@"

BIN_FILES="@@BIN-FILES@@ @@WDF-LINKS@@"

#------------------------------------------------------------------------------
# find installed files

targets=()
for f in $BIN_FILES
do
    [[ -e "$BIN_PATH/$f" || -L "$BIN_PATH/$f" ]] && targets+=("$BIN_PATH/$f")
done
[[ -d "$SHARE_PATH" ]] && targets+=("$SHARE_PATH")

if (( ${#targets[@]} == 0 ))
then
    echo "*** no WIT installation found in $BIN_PATH or $SHARE_PATH"
    exit 0
fi

echo "*** the following will be removed:"
printf '    %s\n' "${targets[@]}"

if (( !assume_yes ))
then
    read -r -p "Remove these files? [y/N] " answer
    [[ $answer =~ ^[yY]([eE][sS])?$ ]] || { echo "*** uninstall cancelled"; exit 0; }
fi

#------------------------------------------------------------------------------
# sudo? (only if a target isn't writable by the current user)

if (( try_sudo )) && [[ $(id -u) != 0 ]]
then
    for t in "${targets[@]}"
    do
	if [[ ! -w "$(dirname "$t")" ]]
	then
	    echo "*** need root privileges to uninstall => try sudo ***"
	    exec sudo "$0" --yes --no-sudo
	fi
    done
fi

#------------------------------------------------------------------------------
# remove and verify

rm -rf -- "${targets[@]}"

status=0
for t in "${targets[@]}"
do
    [[ -e "$t" || -L "$t" ]] && { echo "!!! still exists: $t" >&2; status=1; }
done

((status)) || echo "*** Wiimms ISO Tools removed"
exit $status
