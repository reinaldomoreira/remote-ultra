#!/usr/bin/env bash
# The container image of a distribution we make a package for: packaging/linux/image.sh <fedora|arch>
# Fedora: the current version. Raise it here, and the stock package's name in ci.yaml, when a new one comes out.
set -euo pipefail
case $1 in
  fedora) echo fedora:45@sha256:a7d72ba2745b100a3351087472e5ee7b2450af7cf331e7673007e3817612839c ;;
  arch) echo archlinux:base-devel@sha256:754e5935939a70ad97ee24578ecab61bd0d04575d9d6ad0a4063bda57c825d36 ;;
  *) echo "No image for $1" >&2 && exit 1 ;;
esac
