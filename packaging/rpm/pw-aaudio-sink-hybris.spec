%global debug_package %{nil}
%global __strip /bin/true
%global __provides_exclude_from ^%{_libdir}/pw-aaudio-sink-hybris/.*$
%global __requires_exclude_from ^%{_libdir}/spa-0\.2/aaudio/libspa-aaudio\.so$

Name:           pw-aaudio-sink-hybris
Version:        0.1.0
Release:        1%{?dist}
Summary:        PipeWire AAudio sink using a private libhybris runtime
License:        LGPL-2.1-or-later AND Apache-2.0 AND BSD-2-Clause AND BSD-3-Clause AND ISC AND MIT
Source0:        %{name}-%{version}.tar.gz

ExclusiveArch:  aarch64

BuildRequires:  coreutils
BuildRequires:  gcc
BuildRequires:  meson
BuildRequires:  ninja-build
BuildRequires:  patchelf
BuildRequires:  pipewire-devel >= 1.6.8
BuildRequires:  pkgconfig
Requires:       pipewire >= 1.6.8
Requires:       pipewire-libs >= 1.6.8

%description
A PipeWire SPA sink that sends 96 kHz stereo floating-point audio to Android's
AAudio API through a private, patched libhybris runtime. This package targets
Fedora 44 on aarch64 and contains no native-AAudio backend.

%prep
%autosetup

%build
(cd packaging/prebuilt/aarch64 && sha256sum -c SHA256SUMS)
ln -s libhybris-common.so.1.0.0 \
    packaging/prebuilt/aarch64/lib/libhybris-common.so

%set_build_flags
export CFLAGS="$CFLAGS -I$PWD/packaging/prebuilt/aarch64/include"
export LDFLAGS="$LDFLAGS -L$PWD/packaging/prebuilt/aarch64/lib"
%meson \
    -Daaudio_backend=hybris \
    -Dbuild_tests=false
%meson_build

%install
%meson_install

install -d %{buildroot}%{_libdir}/pw-aaudio-sink-hybris/libhybris/linker
install -p -m 0755 \
    packaging/prebuilt/aarch64/lib/libhybris-common.so.1.0.0 \
    %{buildroot}%{_libdir}/pw-aaudio-sink-hybris/libhybris-common.so.1.0.0
ln -s libhybris-common.so.1.0.0 \
    %{buildroot}%{_libdir}/pw-aaudio-sink-hybris/libhybris-common.so.1
ln -s libhybris-common.so.1.0.0 \
    %{buildroot}%{_libdir}/pw-aaudio-sink-hybris/libhybris-common.so
install -p -m 0755 \
    packaging/prebuilt/aarch64/lib/libhybris/linker/q.so \
    %{buildroot}%{_libdir}/pw-aaudio-sink-hybris/libhybris/linker/q.so

patchelf --set-rpath '$ORIGIN/../../pw-aaudio-sink-hybris' \
    %{buildroot}%{_libdir}/spa-0.2/aaudio/libspa-aaudio.so

install -d %{buildroot}%{_datadir}/pw-aaudio-sink-hybris
install -p -m 0644 config/container/90-aaudio-direct.conf \
    %{buildroot}%{_datadir}/pw-aaudio-sink-hybris/90-aaudio-direct.conf

install -d %{buildroot}%{_licensedir}/%{name}
install -p -m 0644 packaging/prebuilt/aarch64/licenses/LICENSE.* \
    %{buildroot}%{_licensedir}/%{name}/

%files
%{_libdir}/spa-0.2/aaudio/libspa-aaudio.so
%dir %{_libdir}/pw-aaudio-sink-hybris
%{_libdir}/pw-aaudio-sink-hybris/libhybris-common.so
%{_libdir}/pw-aaudio-sink-hybris/libhybris-common.so.1
%{_libdir}/pw-aaudio-sink-hybris/libhybris-common.so.1.0.0
%dir %{_libdir}/pw-aaudio-sink-hybris/libhybris
%dir %{_libdir}/pw-aaudio-sink-hybris/libhybris/linker
%{_libdir}/pw-aaudio-sink-hybris/libhybris/linker/q.so
%dir %{_datadir}/pw-aaudio-sink-hybris
%{_datadir}/pw-aaudio-sink-hybris/90-aaudio-direct.conf
%license %{_licensedir}/%{name}/LICENSE.*

%changelog
* Thu Jul 30 2026 OpenCode <noreply@localhost> - 0.1.0-1
- Initial Fedora 44 aarch64 package
