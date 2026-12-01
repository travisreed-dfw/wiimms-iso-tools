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
    ##   This file loads the title files from WiiTDB.com               ##
    ##                                                                 ##
    #####################################################################


#------------------------------------------------------------------------------

NEEDED="wit tr"

BASE_PATH="@@INSTALL-PATH@@"
SHARE_PATH="@@SHARE-PATH@@"
export PATH="$BASE_PATH/bin:$PATH"   # use the installed wit
URI_TITLES="${WIT_TITLES_URI:-@@URI-TITLES@@}"   # override for testing
LANGUAGES="@@LANGUAGES@@"

# Work in ./share when called from make (the build tree), otherwise in a
# temporary directory: the installed share directory is usually read-only
# for normal users.
SHARE_DIR=./share
[[ $1 = --make || $1 = --cygwin ]] || {
    SHARE_DIR="$(mktemp -d)" || exit 1
    trap 'rm -rf "$SHARE_DIR"' EXIT
    cp -p "$SHARE_PATH"/titles*.txt "$SHARE_DIR" 2>/dev/null
}

#------------------------------------------------------------------------------

CYGWIN=0
if [[ $1 = --cygwin ]]
then
    shift
    CYGWIN=1
    SHARE_DIR=.
    export PATH=".:$PATH"
fi

#------------------------------------------------------------------------------

MAKE=0
if [[ $1 = --make ]]
then
    # it's called from make
    shift
    MAKE=1
fi

#------------------------------------------------------------------------------

function webget()
{
    if [[ $1 = file://* ]]
    then
	cat -- "${1#file://}"
    elif which wget >/dev/null 2>&1
    then
	wget -qO- "$1"
    elif which curl >/dev/null 2>&1
    then
	curl -fs "$1"
    else
	printf "\e[1;31mWarning: Neither »wget« nor »curl« found!\e[0m\n" >&2
	return 1
    fi
}

#------------------------------------------------------------------------------

function load_and_store()
{
    local URI="$1"
    local DEST="$2"
    local ADD="$3"

    echo "***    load $DEST from $URI"

    if webget "$URI" | LC_ALL=C sort - | wit titles / - >"$DEST.tmp" && test -s "$DEST.tmp"
    then
	if [[ $ADD != "" ]]
	then
	    wit titles / "$ADD" "$DEST.tmp" >"$DEST.tmp.2"
	    mv "$DEST.tmp.2" "$DEST.tmp"
	fi

	if [[ -s $DEST ]]
	then
	    grep -v ^TITLES "$DEST"     >"$DEST.tmp.1"
	    grep -v ^TITLES "$DEST.tmp" >"$DEST.tmp.2"
	    if ! diff -q "$DEST.tmp.1" "$DEST.tmp.2" >/dev/null
	    then
		#echo "            => content changed!"
		mv "$DEST.tmp" "$DEST"
	    fi
	else
	    mv "$DEST.tmp" "$DEST"
	fi
    fi
    rm -f "$DEST.tmp" "$DEST.tmp.1" "$DEST.tmp.2"
}

#------------------------------------------------------------------------------

errtool=
for tool in $NEEDED
do
    ((CYGWIN)) && [[ -x $tool.exe ]] && continue
    which $tool >/dev/null 2>&1 || errtool="$errtool $tool"
done

if [[ $errtool != "" ]]
then
    echo "missing tools in PATH:$errtool" >&2
    exit 2
fi

#------------------------------------------------------------------------------

mkdir -p "$SHARE_DIR"

load_and_store "$URI_TITLES" "$SHARE_DIR/titles.txt"

# load language specific title files

for lang in $LANGUAGES
do
    LANG="$( echo $lang | tr '[a-z]' '[A-Z]' )"
    load_and_store $URI_TITLES?LANG=$LANG "$SHARE_DIR/titles-$lang.txt" "$SHARE_DIR/titles.txt"
done

if (( !MAKE && !CYGWIN ))
then
    echo "*** install titles to $SHARE_PATH"
    SUDO=
    mkdir -p "$SHARE_PATH" 2>/dev/null
    if [[ ! -w $SHARE_PATH ]]
    then
	echo "*** need root privileges to write $SHARE_PATH => try sudo ***"
	SUDO=sudo
    fi
    $SUDO mkdir -p "$SHARE_PATH" \
	&& $SUDO cp "$SHARE_DIR"/titles*.txt "$SHARE_PATH" \
	|| exit 1
fi

