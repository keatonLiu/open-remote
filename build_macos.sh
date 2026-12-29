#!/usr/bin/env bash
set -euo pipefail
# Ensure Apple's native /usr/bin Mach-O tools (strip, otool, install_name_tool, lipo) take precedence
# over Homebrew GNU binutils, while keeping /opt/homebrew/bin available for cmake/ninja.
export PATH="/usr/bin:/bin:/usr/sbin:/sbin:/opt/homebrew/bin:/usr/local/bin:${PATH//\/opt\/homebrew\/opt\/binutils\/bin/}"

# One-click macOS build & DMG packaging script (Apple Silicon arm64 & Intel x86_64)
# Prerequisites on macOS: Xcode Command Line Tools + Homebrew (auto-installs cmake/ninja/qt@6 if missing)

ROOT_DIR="$(cd "$(dirname "$0")" && pwd)"
BUILD_DIR="$ROOT_DIR/build_macos"
DIST_DIR="$ROOT_DIR/dist_macos"
OSX_ARCHS="${OSX_ARCHS:-$(uname -m)}"
if [[ "$OSX_ARCHS" == *";"* ]]; then
    PKG_ARCH="universal"
else
    PKG_ARCH="$OSX_ARCHS"
fi

echo "=== [1/4] Checking macOS toolchain (target archs: $OSX_ARCHS) ==="
if ! command -v cmake >/dev/null 2>&1; then
    echo "Installing cmake & ninja via Homebrew..."
    brew install cmake ninja
fi

QT_PREFIX="${QT_PREFIX:-}"
if [ -z "$QT_PREFIX" ]; then
    if command -v brew >/dev/null 2>&1 && brew --prefix qt@6 >/dev/null 2>&1; then
        QT_PREFIX="$(brew --prefix qt@6)"
    elif [ -d "/opt/homebrew/opt/qt@6" ]; then
        QT_PREFIX="/opt/homebrew/opt/qt@6"
    elif [ -d "/usr/local/opt/qt@6" ]; then
        QT_PREFIX="/usr/local/opt/qt@6"
    else
        echo "Qt 6 not found. Installing qt@6 via Homebrew..."
        brew install qt@6
        QT_PREFIX="$(brew --prefix qt@6)"
    fi
fi
echo "Using Qt 6 at: $QT_PREFIX"

echo "=== [2/4] Configuring & Building OpenRemote.app (Release) ==="
GEN="Unix Makefiles"
if command -v ninja >/dev/null 2>&1; then
    GEN="Ninja"
fi

if [ -z "${OPENREMOTE_BUILD_NUMBER:-}" ] || [ "${OPENREMOTE_BUILD_NUMBER:-0}" = "0" ]; then
    OPENREMOTE_BUILD_NUMBER="$(git -C "$ROOT_DIR" rev-list --count HEAD 2>/dev/null || echo 0)"
fi
if [ -z "${OPENREMOTE_GIT_COMMIT:-}" ] || [ "${OPENREMOTE_GIT_COMMIT:-local}" = "local" ]; then
    OPENREMOTE_GIT_COMMIT="$(git -C "$ROOT_DIR" rev-parse --short=7 HEAD 2>/dev/null || echo local)"
fi
echo "Version: v1.2.${OPENREMOTE_BUILD_NUMBER} (${OPENREMOTE_GIT_COMMIT})"

cmake -S "$ROOT_DIR" -B "$BUILD_DIR" -G "$GEN" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$QT_PREFIX" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 \
    -DCMAKE_OSX_ARCHITECTURES="$OSX_ARCHS" \
    -DOPENREMOTE_BUILD_NUMBER="$OPENREMOTE_BUILD_NUMBER" \
    -DOPENREMOTE_GIT_COMMIT="$OPENREMOTE_GIT_COMMIT"

cmake --build "$BUILD_DIR" --parallel

echo "=== [3/4] Generating OpenRemote.icns, bundling Qt frameworks & ad-hoc codesign ==="
rm -rf "$DIST_DIR"
mkdir -p "$DIST_DIR"
cp -R "$BUILD_DIR/OpenRemote.app" "$DIST_DIR/OpenRemote.app"

# Build native macOS .icns bundle icon from macos/AppIcon.png using built-in sips + iconutil
if [ -f "$ROOT_DIR/macos/AppIcon.png" ]; then
    ICONSET_DIR="$DIST_DIR/OpenRemote.iconset"
    mkdir -p "$ICONSET_DIR" "$DIST_DIR/OpenRemote.app/Contents/Resources"
    /usr/bin/sips -z 16 16     "$ROOT_DIR/macos/AppIcon.png" --out "$ICONSET_DIR/icon_16x16.png" >/dev/null
    /usr/bin/sips -z 32 32     "$ROOT_DIR/macos/AppIcon.png" --out "$ICONSET_DIR/icon_16x16@2x.png" >/dev/null
    /usr/bin/sips -z 32 32     "$ROOT_DIR/macos/AppIcon.png" --out "$ICONSET_DIR/icon_32x32.png" >/dev/null
    /usr/bin/sips -z 64 64     "$ROOT_DIR/macos/AppIcon.png" --out "$ICONSET_DIR/icon_32x32@2x.png" >/dev/null
    /usr/bin/sips -z 128 128   "$ROOT_DIR/macos/AppIcon.png" --out "$ICONSET_DIR/icon_128x128.png" >/dev/null
    /usr/bin/sips -z 256 256   "$ROOT_DIR/macos/AppIcon.png" --out "$ICONSET_DIR/icon_128x128@2x.png" >/dev/null
    /usr/bin/sips -z 256 256   "$ROOT_DIR/macos/AppIcon.png" --out "$ICONSET_DIR/icon_256x256.png" >/dev/null
    /usr/bin/sips -z 512 512   "$ROOT_DIR/macos/AppIcon.png" --out "$ICONSET_DIR/icon_256x256@2x.png" >/dev/null
    /usr/bin/sips -z 512 512   "$ROOT_DIR/macos/AppIcon.png" --out "$ICONSET_DIR/icon_512x512.png" >/dev/null
    cp "$ROOT_DIR/macos/AppIcon.png" "$ICONSET_DIR/icon_512x512@2x.png"
    /usr/bin/iconutil -c icns "$ICONSET_DIR" -o "$DIST_DIR/OpenRemote.app/Contents/Resources/OpenRemote.icns"
    rm -rf "$ICONSET_DIR"
    echo "Embedded OpenRemote.icns into OpenRemote.app/Contents/Resources/"
fi

"$QT_PREFIX/bin/macdeployqt" "$DIST_DIR/OpenRemote.app" -verbose=1

# When building single-arch (e.g. arm64), thin bundled Universal Qt frameworks & plugins to reduce DMG size
if [[ "$OSX_ARCHS" != *";"* ]]; then
    echo "Thinning bundled Mach-O frameworks/plugins to $OSX_ARCHS..."
    find "$DIST_DIR/OpenRemote.app/Contents/Frameworks" "$DIST_DIR/OpenRemote.app/Contents/PlugIns" -type f 2>/dev/null | while read -r bin; do
        if /usr/bin/lipo -info "$bin" 2>/dev/null | grep -q "Architectures in the fat file:.*$OSX_ARCHS"; then
            /usr/bin/lipo -thin "$OSX_ARCHS" "$bin" -output "${bin}.thin" && mv "${bin}.thin" "$bin"
        fi
    done
fi

SIGN_ID="${MACOS_SIGN_IDENTITY:-}"
if [ -z "$SIGN_ID" ]; then
    if /usr/bin/security find-identity -v -p codesigning 2>/dev/null | grep -q '"OpenRemote Dev Sign"'; then
        SIGN_ID="OpenRemote Dev Sign"
    else
        SIGN_ID="-"
    fi
fi
echo "Signing OpenRemote.app with identity: $SIGN_ID"
/usr/bin/codesign --force --deep --sign "$SIGN_ID" "$DIST_DIR/OpenRemote.app"
/usr/bin/lipo -info "$DIST_DIR/OpenRemote.app/Contents/MacOS/OpenRemote"

echo "=== [4/4] Creating OpenRemote-macOS-${PKG_ARCH}.dmg ==="
DMG_STAGE="$DIST_DIR/dmg_stage"
mkdir -p "$DMG_STAGE"
cp -R "$DIST_DIR/OpenRemote.app" "$DMG_STAGE/"
ln -s /Applications "$DMG_STAGE/Applications"
if [ -f "$DIST_DIR/OpenRemote.app/Contents/Resources/OpenRemote.icns" ]; then
    cp "$DIST_DIR/OpenRemote.app/Contents/Resources/OpenRemote.icns" "$DMG_STAGE/.VolumeIcon.icns"
fi

DMG_OUT="$DIST_DIR/OpenRemote-macOS-${PKG_ARCH}.dmg"
hdiutil create -volname "OpenRemote" \
    -srcfolder "$DMG_STAGE" \
    -ov -format UDZO \
    "$DMG_OUT"

rm -rf "$DMG_STAGE"
echo ""
echo "========================================================"
echo " SUCCESS! macOS App & DMG ready:"
echo "   App : $DIST_DIR/OpenRemote.app"
echo "   DMG : $DMG_OUT"
echo "========================================================"
