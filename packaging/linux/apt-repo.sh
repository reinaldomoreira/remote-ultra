#!/usr/bin/env bash
# Makes a folder with our .deb an apt repository, signed with the default secret key of gpg.
#   packaging/linux/apt-repo.sh <folder>
# Flat, because the files of a GitHub release have no folders: the address is .../releases/latest/download/, the suite ./
set -euo pipefail
slug=$(jq -er .slug "$(dirname "$0")/../brand.json")
cd "$1"
apt-ftparchive packages . | sed 's|^Filename: \./|Filename: |' > Packages
release=$(apt-ftparchive -o "APT::FTPArchive::Release::Origin=$slug" -o "APT::FTPArchive::Release::Label=$slug" release .)
gpg --batch --yes --clearsign -o InRelease <<< "$release"
gpg --batch --yes --armor --export -o "$slug.asc"
