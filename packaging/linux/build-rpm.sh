#!/usr/bin/env bash
# One .rpm with host and client, for the Fedora that the host's package was built on. Run it there.
#   packaging/linux/build-rpm.sh <host.rpm> <client.AppImage> <version> <output folder>
# Repacked like the .deb. Needs rpm-build, cpio and jq.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
host=$(realpath "$1") client=$(realpath "$2") version=$3
mkdir -p "$4"
out=$(realpath "$4")
brand() { jq -er ".$1" "$here/../brand.json"; }
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
root=$work/root

mkdir "$root"
rpm2cpio "$host" | (cd "$root" && cpio -idm --quiet)
"$here/add-client.sh" "$root" "$client"
requires=$(rpm -qp --requires "$host" | sed -e '/^rpmlib(/d' -e 's/^/Requires: /')

rpmbuild -bb --quiet \
  --define "_topdir $work/rpmbuild" --define "_rpmdir $out" --define '_rpmfilename %{NAME}-%{VERSION}-%{RELEASE}.%{ARCH}.rpm' \
  --define "slug $(brand slug)" --define "publisher $(brand publisher)" --define "homepage $(brand homepage)" \
  --define "app_version $version" --define "root $root" --define "host_requires $requires" \
  --define "host_post %(cat '$here/../../sunshine/src_assets/linux/misc/postinst')" \
  "$here/app.spec"
