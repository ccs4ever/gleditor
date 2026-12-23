# shellcheck shell=bash
# Sourced by every script that launches a program or test binary. `make` exports
# these three, so a script run from make already has them; run by hand, it would
# otherwise write the developer's real permascroll, settings, publication
# folders and content cache. An explicit value from the caller wins.
_xdg_root=$(cd "$(dirname "${BASH_SOURCE:-$0}")/.." && pwd)
export XDG_DATA_HOME="${XDG_DATA_HOME:-$_xdg_root/build/xdg/data}"
export XDG_CONFIG_HOME="${XDG_CONFIG_HOME:-$_xdg_root/build/xdg/config}"
export XDG_CACHE_HOME="${XDG_CACHE_HOME:-$_xdg_root/build/xdg/cache}"
unset _xdg_root
