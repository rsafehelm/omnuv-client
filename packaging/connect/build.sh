#!/usr/bin/env bash
# Builds Omnuv Connect for Ubuntu, Windows and macOS.
#
#     ./packaging/connect/build.sh [version]
#
# Everything is built in containers, so this needs Docker and nothing else on
# the host: no toolchain to install, and no root. Artifacts land in
# dist/connect/.
#
# Unsigned, deliberately, for now. Each platform warns about that in its own
# way and the README says what a person will see rather than pretending they
# will see nothing.
set -euo pipefail

# **One version, in packaging/connect/VERSION** (4 October 2026). It was a
# default here (0.1.0), an argument each caller typed, and a value in the macOS
# play, so a .deb once came out as 0.1.0 beside 0.2.0 installers. An argument
# that disagrees with the file is refused rather than obeyed.
VERSION_FILE="$(dirname "$0")/VERSION"
VERSION="$(tr -d '[:space:]' < "$VERSION_FILE")"
if [ -n "${1:-}" ] && [ "$1" != "$VERSION" ]; then
    echo "build.sh: asked for $1, but $VERSION_FILE says $VERSION; change the file, not the argument" >&2
    exit 2
fi
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/packaging/connect"
# **Which client commit this is** (4 October 2026). A macOS package from
# before a rename was served for five days and nothing said which commit it
# was; every installer now names the commit it was built from, and each input
# a rig made has to prove it came from this one. A tree with uncommitted
# changes has no commit to name, so it is refused; OMNUV_CONNECT_ALLOW_DIRTY=1
# builds one for a local test and says so in BUILT_FOR.
CLIENT_COMMIT="$(git -C "$ROOT" rev-parse HEAD)"
if [ -n "$(git -C "$ROOT" status --porcelain --untracked-files=no)" ]; then
    [ "${OMNUV_CONNECT_ALLOW_DIRTY:-}" = 1 ] || {
        echo "build.sh: $ROOT has uncommitted changes; an installer must name the commit it was built from" >&2
        exit 2
    }
    CLIENT_COMMIT="$CLIENT_COMMIT+dirty"
fi
# Beside the thing it builds, like tunnel/dist, and ignored by
# packaging/.gitignore. It was $ROOT/dist/connect while this lived in the
# private repository; the play that ships it reads onv_connect_dist now, so
# the path is declared in one place rather than assumed in two.
# The deployment this package points at. Overridable, because the address is
# per-deployment and the package is built per-deployment.
MANAGEMENT_URL="${OMNUV_MANAGEMENT_URL:?set OMNUV_MANAGEMENT_URL: the overlay address is per-deployment, and a default bakes one lab into every installer}"
# Where the application signs in. Per-deployment, like the overlay address.
CORE_URL="${OMNUV_CORE_URL:?set OMNUV_CORE_URL: where this deployment Core is}"
# **One directory per deployment, named by its Core's host**
# (dist/api.omnuv.com, dist/api.test.omnuv.com), which is where platform.yml
# ships each site from. Until 24 September 2026 one directory served both, so
# every switch between the mirror and production meant rebuilding or swapping
# it by hand, and a build for one site overwrote the other's packages.
# OMNUV_CONNECT_OUT still sends a one-off build (a refusal test) elsewhere.
CORE_HOST="$(printf '%s' "$CORE_URL" | sed -E 's#^[a-z]+://##; s#[/:].*$##')"
[ -n "$CORE_HOST" ] || { echo "OMNUV_CORE_URL has no host: $CORE_URL" >&2; exit 1; }
OUT="${OMNUV_CONNECT_OUT:-$HERE/dist/$CORE_HOST}"
# **A dirty build never lands where a release is shipped from** (4 October
# 2026). OMNUV_CONNECT_ALLOW_DIRTY names the files as a release would, so it
# is allowed only into an OMNUV_CONNECT_OUT outside dist/: platform.yml ships
# dist/<core host>, and a release-named installer of no commit must not be
# one directory listing away from it.
case "$CLIENT_COMMIT" in
    *+dirty)
        case "$(realpath -m "$OUT")/" in
            "$(realpath -m "$HERE/dist")/"*)
                echo "build.sh: a dirty tree builds only into an OMNUV_CONNECT_OUT outside $HERE/dist, not $OUT" >&2
                exit 2 ;;
        esac ;;
esac

# A full build starts from an empty directory. A partial one
# (OMNUV_CONNECT_ONLY) must not: emptying it took the other platforms'
# artifacts with it, and the next platform.yml run ships the directory as it
# is, so the mirror would have lost its macOS package (24 September 2026,
# restored from the mirror's own copy by its hash).
if [ -z "${OMNUV_CONNECT_ONLY:-}" ]; then
    rm -rf "$OUT"
elif [ -f "$OUT/BUILT_FOR" ] && [ "$(sed -n 's/^commit=//p' "$OUT/BUILT_FOR")" != "$CLIENT_COMMIT" ]; then
    # A partial build keeps the other platforms' files, and BUILT_FOR names one
    # commit for all of them: they must be this commit's, or be rebuilt.
    echo "build.sh: $OUT holds installers from $(sed -n 's/^commit=//p' "$OUT/BUILT_FOR"), not $CLIENT_COMMIT; build all three" >&2
    exit 2
fi
mkdir -p "$OUT"
echo "omnuv-connect $VERSION -> overlay $MANAGEMENT_URL, core $CORE_URL"
# **What this build points at, written beside it.** Every installer bakes in
# one deployment's addresses, and the directory's name alone is a convention;
# platform.yml reads this and refuses a directory built for another
# deployment, or one that does not say.
printf 'core_url=%s\nmanagement_url=%s\nversion=%s\ncommit=%s\n' "$CORE_URL" "$MANAGEMENT_URL" "$VERSION" "$CLIENT_COMMIT" > "$OUT/BUILT_FOR"

# An input a rig made is taken only from this commit, built clean: its
# sidecar says so, and its checksum is the one taken where it was made.
# Usage: from_this_commit <file> <sidecar> <what>
from_this_commit() {
    local meta="$2"
    [ -f "$meta" ] || { echo "  $3 FAILED: $meta is missing; it names the commit $1 was built from" >&2; return 1; }
    local c k
    c="$(sed -n 's/^commit=//p' "$meta")"; k="$(sed -n 's/^clean=//p' "$meta")"
    [ "$c" = "$CLIENT_COMMIT" ] || { echo "  $3 FAILED: $1 was built from $c, and this is $CLIENT_COMMIT" >&2; return 1; }
    [ "$k" = yes ] || { echo "  $3 FAILED: $1 is not from a clean build (clean=$k); release installers are" >&2; return 1; }
    [ "$(sha256sum "$1" | cut -d' ' -f1)" = "$(sed -n 's/^sha256=//p' "$meta")" ] || {
        echo "  $3 FAILED: $1 does not match the checksum taken where it was built" >&2; return 1; }
}

# **The .deb says its commit, read back out of the built file** (4 October
# 2026): the control file's Omnuv-Commit and, with the client inside, the
# BUILT_FROM installed beside it. Read by dpkg-deb in a container, never
# taken from the arguments that went in.
# Usage: deb_names_its_commit <file in $OUT> [<BUILT_FROM's path inside>]
deb_names_its_commit() {
    local said control inside
    said="$(docker run --rm -v "$OUT:/out:ro" debian:trixie-slim sh -c '
        set -e
        printf "control=%s\n" "$(dpkg-deb -f "/out/$1" Omnuv-Commit)"
        if [ -n "$2" ]; then dpkg-deb --fsys-tarfile "/out/$1" | tar -xO "$2" | sed -n "s/^commit=/inside=/p"; fi
    ' sh "$1" "${2:-}")" || { echo "  deb    FAILED: could not read $1 back" >&2; return 1; }
    control="$(printf '%s\n' "$said" | sed -n 's/^control=//p')"
    inside="$(printf '%s\n' "$said" | sed -n 's/^inside=//p')"
    [ "$control" = "$CLIENT_COMMIT" ] || {
        echo "  deb    FAILED: $1 says Omnuv-Commit ${control:-(none)}, and this is $CLIENT_COMMIT" >&2; return 1; }
    if [ -n "${2:-}" ] && [ "$inside" != "$CLIENT_COMMIT" ]; then
        echo "  deb    FAILED: $1's ${2#./} names ${inside:-nothing}, and this is $CLIENT_COMMIT" >&2; return 1
    fi
    echo "  deb    $1 names commit $CLIENT_COMMIT"
}

fill() {
    sed -e "s|@MANAGEMENT_URL@|$MANAGEMENT_URL|g" -e "s|@CORE_URL@|$CORE_URL|g" \
        -e "s|@VERSION@|$VERSION|g" "$1"
}

# ---------- Ubuntu / Debian ----------
# **One .deb holding the client, its Qt and the tunnel service** (the
# operator's decision, 24 September 2026), when a staged client is handed in:
# OMNUV_CLIENT_LINUX_DIR is what linux/stage-client.sh wrote. Built by
# linux/package-deb.sh inside OMNUV_DEB_IMAGE (default omnuv-client-linux:local,
# the image the client was built in), because working out Depends needs the
# libraries the client was built against.
#
# Without one, the wrapper-only package is built as before and named
# -noclient, which Core's downloads list does not offer to a buyer: it installs
# NetBird and upstream Moonlight, which is what the decision replaced.
build_deb() {
    if [ -z "${OMNUV_CLIENT_LINUX_DIR:-}" ]; then
        build_deb_wrapper
        return
    fi
    [ -x "$OMNUV_CLIENT_LINUX_DIR/bin/OmnuvClient.bin" ] || {
        echo "  deb    FAILED: no staged client at OMNUV_CLIENT_LINUX_DIR=$OMNUV_CLIENT_LINUX_DIR" >&2; return 1; }
    [ -x "$ROOT/tunnel/dist/onvtunneld" ] || {
        echo "  deb    FAILED: no tunnel/dist/onvtunneld; run tunnel/build.sh linux" >&2; return 1; }
    # **And built from this tree's tunnel source** (4 October 2026): the
    # daemon's BUILT_FROM, written by tunnel/build.sh, names the source digest
    # and the bytes; a daemon from older source is not packaged.
    local tunnel_source tunnel_rec
    tunnel_source="$("$ROOT/tunnel/source-digest.sh")" || return 1
    tunnel_rec="$ROOT/tunnel/dist/onvtunneld.BUILT_FROM"
    [ "$(sed -n 's/^source=//p' "$tunnel_rec" 2>/dev/null)" = "$tunnel_source" ] &&
        [ "$(sed -n 's/^sha256=//p' "$tunnel_rec")" = "$(sha256sum "$ROOT/tunnel/dist/onvtunneld" | cut -d' ' -f1)" ] || {
        echo "  deb    FAILED: tunnel/dist/onvtunneld was not built from this tree's tunnel source ($tunnel_source); run tunnel/build.sh linux" >&2; return 1; }
    # The staged client names its commit (stage-client.sh, OMNUV_CLIENT_COMMIT).
    local staged_from
    staged_from="$(sed -n 's/^commit=//p' "$OMNUV_CLIENT_LINUX_DIR/BUILT_FROM" 2>/dev/null)"
    [ "$staged_from" = "$CLIENT_COMMIT" ] || {
        echo "  deb    FAILED: the staged client is from ${staged_from:-an unnamed commit}, and this is $CLIENT_COMMIT" >&2; return 1; }
    local stage="$OUT/.deb-full"
    rm -rf "$stage" && mkdir -p "$stage"
    fill "$HERE/omnuv-connect" > "$stage/omnuv-connect"
    cp -a "$OMNUV_CLIENT_LINUX_DIR" "$stage/client"
    cp "$ROOT/tunnel/dist/onvtunneld" "$stage/onvtunneld"
    docker run --rm -v "$HERE/linux:/linux:ro" -v "$ROOT/app/omnuv:/app/omnuv:ro" -v "$stage:/in:ro" -v "$OUT:/out" \
        "${OMNUV_DEB_IMAGE:-omnuv-client-linux:local}" bash -c "
        set -e
        apt-get -qq update >/dev/null 2>&1
        DEBIAN_FRONTEND=noninteractive apt-get -qq install -y dpkg-dev >/dev/null 2>&1
        bash /linux/package-deb.sh /in/client /in/onvtunneld /in/omnuv-connect '$VERSION' /out '$CLIENT_COMMIT'
        chown $(id -u):$(id -g) /out/omnuv-connect_${VERSION}_amd64.deb" \
        || { echo "  deb    FAILED: packaging did not finish" >&2; return 1; }
    rm -rf "$stage"
    deb_names_its_commit "omnuv-connect_${VERSION}_amd64.deb" ./opt/omnuv/BUILT_FROM || return 1
    echo "  deb    omnuv-connect_${VERSION}_amd64.deb (client, Qt and tunnel service)"
}

build_deb_wrapper() {
    local stage="$OUT/.deb"
    rm -rf "$stage"
    mkdir -p "$stage/DEBIAN" "$stage/usr/bin" "$stage/usr/share/doc/omnuv-connect"
    fill "$HERE/omnuv-connect" > "$stage/usr/bin/omnuv-connect"
    chmod 0755 "$stage/usr/bin/omnuv-connect"
    # The desktop entry is what makes omnuv:// links in the console clickable.
    mkdir -p "$stage/usr/share/applications"
    cp "$HERE/linux/omnuv-connect.desktop" "$stage/usr/share/applications/"
    install -m 0755 "$HERE/linux/preinst" "$stage/DEBIAN/preinst"
    cat > "$stage/DEBIAN/postinst" <<'POST'
#!/bin/sh
set -e
# Tell the desktop a new scheme handler exists. Absent on a server, which is
# fine: there is nothing there to click a link.
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database -q /usr/share/applications || true
fi
POST
    chmod 0755 "$stage/DEBIAN/postinst"
    cat > "$stage/DEBIAN/control" <<CTL
Package: omnuv-connect
Version: $VERSION
Section: net
Priority: optional
Architecture: all
Depends: curl
Recommends: flatpak
Maintainer: Omnuv <ops@omnuv.com>
Omnuv-Commit: $CLIENT_COMMIT
Description: Join a device to your Omnuv private network
 One command that installs the tunnel client if it is missing, joins your
 private network with the key from your Omnuv console, and tells you whether
 it worked. Machines are then reachable by name, for example gpu-1.internal.
 .
 The tunnel and game streaming clients are installed from their own
 publishers rather than copied into this package.
CTL
    cp "$HERE/README.md" "$stage/usr/share/doc/omnuv-connect/README" 2>/dev/null || true
    # fakeroot so files are owned by root inside the package without needing it here.
    docker run --rm -v "$OUT:/out" -w /out debian:trixie-slim \
        sh -c "apt-get -qq update >/dev/null && apt-get -qq install -y fakeroot >/dev/null \
               && fakeroot dpkg-deb --build .deb omnuv-connect_${VERSION}-noclient_all.deb" >/dev/null
    rm -rf "$stage"
    deb_names_its_commit "omnuv-connect_${VERSION}-noclient_all.deb" || return 1
    echo "  deb    $(basename "$OUT"/omnuv-connect_*.deb)"
}

# ---------- Windows ----------
# **The installer people get, when there is one (OMNUV_WINDOWS_SETUP).** The
# rig's WiX bundle (lab-windows-msi.yml, `dist/OmnuvSetup.exe`): the client,
# the tunnel service and its rule, the omnuv:// handler and the VC++ runtime,
# proved on 9102 by lab-windows-install.yml. Published under the name Core's
# downloads offer as Windows (`-setup.exe`). Nothing in it names a site: the
# client signs in to production unless a person chooses another deployment.
build_exe_released() {
    local exe="$OMNUV_WINDOWS_SETUP"
    [ -f "$exe" ] && [ "$(stat -c%s "$exe")" -gt 10000000 ] || {
        echo "  exe    FAILED: $exe is missing or too small to carry the client" >&2; return 1; }
    from_this_commit "$exe" "$exe.built-from" "exe   " || return 1
    # The MSI's version is VERSION (wix/Omnuv/Omnuv.wixproj); omnuv's
    # lab-windows-msi.yml reads it back out of the built MSI and the bundle,
    # and writes it into the sidecar.
    local built_version
    built_version="$(sed -n 's/^version=//p' "$exe.built-from")"
    [ "$built_version" = "$VERSION" ] || {
        echo "  exe    FAILED: $exe carries version ${built_version:-(not recorded)}, and this is $VERSION" >&2; return 1; }
    cp "$exe" "$OUT/OmnuvConnect-$VERSION-setup.exe"
    chmod 0644 "$OUT/OmnuvConnect-$VERSION-setup.exe"
    echo "  exe    OmnuvConnect-${VERSION}-setup.exe (the rig's bundle, $(stat -c%s "$exe") bytes)"
}

build_exe() {
    if [ -n "${OMNUV_WINDOWS_SETUP:-}" ]; then build_exe_released; return $?; fi
    local stage="$OUT/.nsis"
    rm -rf "$stage" && mkdir -p "$stage"
    fill "$HERE/omnuv-connect.ps1" > "$stage/omnuv-connect.ps1"
    cp "$HERE/nsis/record-owner.ps1" "$HERE/nsis/netbird-check.js" "$HERE/nsis/omnuv-connect.nsi" "$stage/"

    # **The client ships inside the installer, or the installer says it did
    # not.** Until 15 September the package installed *upstream's* Moonlight
    # with `winget`, so a buyer following the product's own path ran a client
    # with none of this repository's work in it. Our build is produced by MSVC
    # on the Windows rig and cannot be made in this Linux container, so it is
    # handed in: `OMNUV_CLIENT_DIR=<windeployqt output>`, which is exactly
    # `build/deploy-x64-release` on the rig and the same tree
    # `lab-windows-install.yml` takes as its artifact.
    #
    # Absent, the installer is wrapper-only and **says so in its name**, so a
    # wrapper-only build can never be mistaken for the shippable one on a
    # directory listing — the failure this is here to prevent is silent.
    local client_files=""
    local suffix=""
    if [ -n "${OMNUV_CLIENT_DIR:-}" ]; then
        [ -x "$OMNUV_CLIENT_DIR/OmnuvClient.exe" ] || {
            echo "  exe    FAILED: no OmnuvClient.exe in OMNUV_CLIENT_DIR=$OMNUV_CLIENT_DIR" >&2
            return 1
        }
        mkdir -p "$stage/client"
        cp -r "$OMNUV_CLIENT_DIR/." "$stage/client/"

        # **The private network, checked rather than assumed.** Neither file is
        # linked — `onvtunneld.exe` is a service the client talks to over a
        # named pipe, and it lazy-loads `wintun.dll` when it creates the
        # adapter — so `windeployqt` copies neither, nothing fails to build
        # without them, and a buyer discovers it at the first join. They are
        # put beside the binary on the rig (`omnuv-build.ps1`); this is the
        # claim that they survived the trip.
        # WINTUN-LICENSE.txt with them: the rig build keeps it beside the DLL,
        # because Wintun may be redistributed only with its notices (clauses
        # 3(c) and 3(d)), so it travels in the same folder rather than being
        # fetched again here.
        for lib in onvtunneld.exe wintun.dll WINTUN-LICENSE.txt; do
            [ -f "$stage/client/$lib" ] || {
                echo "  exe    FAILED: $lib is missing from OMNUV_CLIENT_DIR=$OMNUV_CLIENT_DIR" >&2
                echo "         The client would install and report itself unable to reach the network." >&2
                return 1
            }
        done
        client_files="-DCLIENT_DIR=client"
        echo "  exe    including the client from $OMNUV_CLIENT_DIR ($(du -sh "$stage/client" | cut -f1))"
        echo "  exe    with onvtunneld.exe $(stat -c%s "$stage/client/onvtunneld.exe") and wintun.dll $(stat -c%s "$stage/client/wintun.dll")"
    else
        suffix="-noclient"
        echo "  exe    WARNING: no OMNUV_CLIENT_DIR; building a wrapper-only installer" >&2
    fi
    # EnVar puts the install directory on PATH for every user; it is the one
    # plugin this installer needs and it ships with the Debian nsis package.
    docker run --rm -v "$OUT:/out" -w /out/.nsis debian:trixie-slim sh -c "
        set -e
        apt-get -qq update >/dev/null 2>&1
        DEBIAN_FRONTEND=noninteractive apt-get -qq install -y nsis >/dev/null 2>&1
        makensis -DVERSION=$VERSION $client_files -DOUTFILE=/out/OmnuvConnect-${VERSION}${suffix}-setup.exe omnuv-connect.nsi
    " >/dev/null 2>&1 || {
        # **Only the wrapper-only build may be skipped.** A shippable installer
        # was asked for with OMNUV_CLIENT_DIR, and reporting SKIPPED with exit 0
        # there let a run that produced nothing read as green.
        if [ -n "${OMNUV_CLIENT_DIR:-}" ]; then
            echo "  exe    FAILED: makensis did not build the installer (inputs left in $OUT/.nsis)" >&2
            return 1
        fi
        echo "  exe    SKIPPED (inputs left in $OUT/.nsis)"; return 0;
    }
    rm -rf "$stage"
    echo "  exe    OmnuvConnect-${VERSION}${suffix}-setup.exe"
}

# ---------- macOS ----------
#
# A .pkg built without a Mac, using the same tools Apple's own format is made
# of. Unsigned and unnotarised, so Gatekeeper refuses it on a double click and
# the buyer has to open it from the right-click menu once. The README says so.
# **The client package, when there is one (OMNUV_MACOS_PKG).** Built on the
# lab Mac by omnuv's lab-macos-connect-pkg.yml -e connect_pkg_release=true, the
# operator's decision of 24 September 2026 for the closed test. It is taken
# only when its sidecar names this build's addresses and version and its
# checksum is the one taken where it was built. A package built for the test
# mirror must never ship beside a production .deb.
build_pkg_released() {
    local pkg="$OMNUV_MACOS_PKG" meta="$OMNUV_MACOS_PKG.built-for"
    [ -f "$pkg" ] && [ -f "$meta" ] || {
        echo "  pkg    FAILED: $pkg or its .built-for is missing" >&2; return 1; }
    field() { sed -n "s/^$1=//p" "$meta"; }
    if [ "$(field core_url)" != "$CORE_URL" ] || [ "$(field management_url)" != "$MANAGEMENT_URL" ] \
        || [ "$(field version)" != "$VERSION" ]; then
        echo "  pkg    FAILED: $pkg was built for $(field core_url) $(field version), not $CORE_URL $VERSION" >&2
        return 1
    fi
    from_this_commit "$pkg" "$meta" "pkg   " || return 1
    cp "$pkg" "$OUT/OmnuvConnect-$VERSION.pkg"
    chmod 0644 "$OUT/OmnuvConnect-$VERSION.pkg"
    echo "  pkg    OmnuvConnect-${VERSION}.pkg (the client, built on the lab Mac)"
}

build_pkg() {
    if [ -n "${OMNUV_MACOS_PKG:-}" ]; then build_pkg_released; return $?; fi
    local stage="$OUT/.pkg"
    local app="$stage/root/Applications/Omnuv Connect.app"
    rm -rf "$stage"
    mkdir -p "$stage/root/usr/local/bin" "$stage/scripts" "$stage/flat/Resources" \
             "$app/Contents/MacOS"
    fill "$HERE/omnuv-connect" > "$stage/root/usr/local/bin/omnuv-connect"
    chmod 0755 "$stage/root/usr/local/bin/omnuv-connect"
    # macOS registers a URL scheme from an application bundle's Info.plist, so
    # a command in /usr/local/bin cannot own one on its own. This bundle exists
    # only to receive the link and hand it over.
    install -m 0755 "$HERE/macos/check-netbird" "$stage/scripts/preinstall"
    fill "$HERE/macos/Info.plist" > "$app/Contents/Info.plist"
    cp "$HERE/macos/OmnuvConnect" "$app/Contents/MacOS/OmnuvConnect"
    chmod 0755 "$app/Contents/MacOS/OmnuvConnect"
    docker run --rm -v "$OUT:/out" -w /out/.pkg debian:trixie-slim sh -c '
        set -e
        apt-get -qq update >/dev/null 2>&1
        DEBIAN_FRONTEND=noninteractive apt-get -qq install -y xar cpio git g++ make libssl-dev >/dev/null 2>&1
        # Debian has xar but not bomutils, and a .pkg without a Bom is one the
        # macOS installer refuses. It is a small C++ program; building it here
        # is cheaper than requiring a Mac to make a Mac package.
        git clone -q --depth 1 https://github.com/hogliux/bomutils /tmp/bomutils
        make -C /tmp/bomutils -s >/dev/null 2>&1
        /tmp/bomutils/build/bin/mkbom -u 0 -g 80 root Bom
        ( cd root && find . | cpio -o --format odc --quiet ) | gzip -9 > Payload
        ( cd scripts && find . | cpio -o --format odc --quiet ) | gzip -9 > Scripts
        files=$( find root -type f | wc -l )
        kb=$( du -sk root | cut -f1 )
        cat > PackageInfo <<INFO
<pkg-info format-version="2" identifier="dev.omnuv.connect" version="'"$VERSION"'" install-location="/" auth="root">
  <scripts><preinstall file="./preinstall"/></scripts>
  <payload installKBytes="$kb" numberOfFiles="$files"/>
</pkg-info>
INFO
        cat > Distribution <<DIST
<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="1">
  <title>Omnuv Connect</title>
  <options customize="never" require-scripts="true" hostArchitectures="arm64,x86_64"/>
  <choices-outline><line choice="default"/></choices-outline>
  <choice id="default"><pkg-ref id="dev.omnuv.connect"/></choice>
  <pkg-ref id="dev.omnuv.connect" version="'"$VERSION"'" onConclusion="none">connect.pkg</pkg-ref>
</installer-gui-script>
DIST
        mkdir -p flat/connect.pkg
        mv Bom PackageInfo Payload Scripts flat/connect.pkg/
        mv Distribution flat/
        ( cd flat && xar --compression none -cf /out/OmnuvConnect-'"$VERSION"'.pkg . )
        # Written as root inside the container; clean up here so the host does
        # not need privileges to remove them.
        rm -rf /out/.pkg
        chmod 0644 /out/OmnuvConnect-'"$VERSION"'.pkg
    ' >/dev/null 2>&1 || { echo "  pkg    SKIPPED (inputs left in $OUT/.pkg)"; return 0; }
    rm -rf "$stage" 2>/dev/null || true
    echo "  pkg    OmnuvConnect-${VERSION}.pkg"
}

# **Only what changed** (OMNUV_CONNECT_ONLY="deb", say): a packaging change to
# one platform rebuilds that one, and leaves the others' artifacts in the
# directory untouched rather than rebuilt from inputs this run may not have.
for platform in ${OMNUV_CONNECT_ONLY:-deb exe pkg}; do
    case "$platform" in
        deb|exe|pkg) "build_$platform" ;;
        *) echo "OMNUV_CONNECT_ONLY names $platform; it is deb, exe or pkg" >&2; exit 1 ;;
    esac
done
# Every file shipped, by its checksum, so the platform's check binds each one
# to the commit named above (omnuv's tasks/connect-built-for.yml).
for f in "$OUT"/*; do
    [ -f "$f" ] && [ "$(basename "$f")" != BUILT_FOR ] || continue
    printf 'sha256.%s=%s\n' "$(basename "$f")" "$(sha256sum "$f" | cut -d' ' -f1)" >> "$OUT/BUILT_FOR"
done
echo "artifacts in ${OUT#"$ROOT"/}"
ls -1 "$OUT" 2>/dev/null | sed 's/^/  /'
