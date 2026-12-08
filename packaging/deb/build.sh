#!/bin/bash
# Bazarish project (c) 2026
# Builds, tests and packs bazarish-alias-relay for Debian 13: build.sh <out-dir>.
set -euo pipefail
umask 022

readonly kOut=$1
readonly kJobs=${BAZARISH_JOBS:-4}
readonly kBuild=build-deb
readonly kArch=$(dpkg --print-architecture)
readonly kPackage=bazarish-alias-relay
readonly kStage=$kBuild/stage

# A release tag, or dev with a commit count so that apt takes a later build for newer.
if tag=$(git describe --tags --exact-match 2>/dev/null); then
    if [[ ! $tag =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
        echo "a release tag is v and three numbers, as in v1.2.3: $tag" >&2
        exit 1
    fi
    readonly kVersion=${tag#v}
else
    readonly kVersion=0~dev.$(git rev-list --count HEAD)+$(git rev-parse --short HEAD)
fi

cmake -S . -B "$kBuild" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$kBuild" -j"$kJobs"
ctest --test-dir "$kBuild" -j"$kJobs" --output-on-failure

rm -rf "$kStage"
install -D -m 0755 "$kBuild/$kPackage" "$kStage/usr/lib/$kPackage/$kPackage"
strip --strip-unneeded "$kStage/usr/lib/$kPackage/$kPackage"
install -D -m 0644 "packaging/$kPackage.service" "$kStage/usr/lib/systemd/system/$kPackage.service"
mkdir -p "$kStage/usr/share/$kPackage/web"
cp -r web/. "$kStage/usr/share/$kPackage/web/"
for doc in README.md docs/Relay.md config.example.json; do
    install -D -m 0644 "$doc" "$kStage/usr/share/doc/$kPackage/$(basename "$doc")"
done

# dpkg-shlibdeps reads the package name from a control file beside the binaries.
readonly kProbe=$kBuild/shlibs
rm -rf "$kProbe"
mkdir -p "$kProbe/debian"
printf 'Source: %s\n\nPackage: %s\nArchitecture: any\n' "$kPackage" "$kPackage" > "$kProbe/debian/control"
readonly kPrograms=$PWD/$kStage/usr/lib/$kPackage
libraries=$(cd "$kProbe" && dpkg-shlibdeps -O "$kPrograms"/* | sed -n 's/^shlibs:Depends=//p')

mkdir -p "$kStage/DEBIAN"
cat > "$kStage/DEBIAN/control" <<CONTROL
Package: $kPackage
Version: $kVersion
Architecture: $kArch
Maintainer: Bazarish <gusto@bazari.sh>
Depends: adduser, systemd, $libraries
Section: net
Priority: optional
Homepage: https://bazarish.org
Description: Bazarish alias registry relay
 A full mirror of the Bazarish alias registry: it checks every head the master
 publishes and serves the read API to clients, with no account and no admin.
CONTROL
for script in postinst prerm postrm; do
    install -m 0755 "packaging/deb/$kPackage/$script" "$kStage/DEBIAN/$script"
done
mkdir -p "$kOut"
dpkg-deb --root-owner-group --build "$kStage" "$kOut/${kPackage}_${kVersion}_${kArch}.deb"
