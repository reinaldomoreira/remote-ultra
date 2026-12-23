# Our .rpm: the files that build-rpm.sh has laid out and the names and versions that it defines.
Name: %{slug}
Version: %{app_version}
Release: 1%{?dist}
Summary: Remote desktop for games and work
License: GPL-3.0-only
URL: %{homepage}
Vendor: %{publisher}
# build-rpm.sh copies the host's needs from its own package. The client brings its libraries, so looking for more in /opt
# would ask for them, and offer them to other packages
AutoReqProv: no
%{host_requires}
# What the AppImage leaves to the system
Requires: alsa-lib
Requires: fontconfig
Requires: freetype
Requires: libglvnd-egl
Requires: libglvnd-glx
Requires: libglvnd-opengl
Requires: libva
Obsoletes: Sunshine
Conflicts: Sunshine

# Both programs are packed as they were built
%global debug_package %{nil}
%global __os_install_post %{nil}

%description
Controls other computers and lets this one be controlled, with low latency.
Based on Sunshine and Moonlight, not affiliated with them. It replaces an
installed Sunshine and keeps its settings and paired devices.

%install
cp -a %{root}/. %{buildroot}/

%post
%{host_post}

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
