#!/bin/sh
# Shared helpers for the hooks in this directory. Sourced by each hook, never run as a hook:
#   . "$(dirname "$0")/_lib.sh"
# POSIX sh only (Git Bash, macOS, Linux). Hooks stay self-contained: they never call tooling/.

# hand_off <hook> [args...]
# A repo-level core.hooksPath replaces the global one, which would silently drop the global
# dispatcher (main-branch commit guard, AI-trailer strip). Run the global hook of the same name
# first and return its status. Returns 0 when there is nothing to hand off to.
hand_off() {
  _hook=$1
  shift
  _global=$(git config --global --type=path --get core.hooksPath 2>/dev/null) || return 0
  [ -n "$_global" ] && [ -x "$_global/$_hook" ] || return 0
  # Recursion guard: a global path that is this very directory would call us again.
  _self=$(cd "$(dirname "$0")" && pwd -P)
  _target=$(cd "$_global" 2>/dev/null && pwd -P) || return 0
  [ "$_self" != "$_target" ] || return 0
  # Child process: the global hooks end in `exit`. stdin passes through.
  "$_global/$_hook" "$@"
}

