# Our .rpm: the files that build-rpm.sh has laid out and the names and versions that it defines.
Name: %{slug}
Version: %{app_version}
Release: 1%{?dist}
Summary: Remote desktop for games and work
License: GPL-3.0-only
URL: %{homepage}
Vendor: %{publisher}
# The host's needs: what its own package names, and the libraries that rpm finds. Not those of the client, which brings its
# own: rpm would ask for them, and offer them to other packages
%{host_requires}
%global __requires_exclude_from ^/opt/
%global __provides_exclude_from ^/opt/
# What the AppImage leaves to the system
Requires: alsa-lib
Requires: fontconfig
Requires: freetype
Requires: libglvnd-egl
Requires: libglvnd-glx
Requires: libglvnd-opengl
Requires: libva
# The host loads it to be found on the network, and runs without
Recommends: avahi
Obsoletes: Sunshine
Conflicts: Sunshine

# Both programs are packed as they were built
%global debug_package %{nil}
%global _build_id_links none
%global __os_install_post %{nil}

%description
Controls other computers and lets this one be controlled, with low latency.
Based on Sunshine and Moonlight, not affiliated with them. It replaces an
installed Sunshine and keeps its settings and paired devices.

%install
cp -a %{root}/. %{buildroot}/

%post
# The capabilities come with the file, below
modprobe uhid || :
udevadm control --reload-rules || :
udevadm trigger --property-match=DEVNAME=/dev/uinput || :
udevadm trigger --property-match=DEVNAME=/dev/uhid || :
udevadm trigger --subsystem-match=hidraw || :
udevadm trigger --subsystem-match=input || :

%files
%defattr(-,root,root)
%caps(cap_sys_admin,cap_sys_nice+p) /usr/bin/sunshine
/usr/bin/%{slug}
/usr/lib/modules-load.d/*
/usr/lib/systemd/user/*
/usr/lib/udev/rules.d/*
/usr/share/applications/*
/usr/share/icons/hicolor/scalable/apps/*
/usr/share/sunshine
/opt/%{slug}
