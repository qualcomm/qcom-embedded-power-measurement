#!/bin/bash

# Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
# SPDX-License-Identifier: BSD-3-Clause

#!/usr/bin/env bash
set -euo pipefail

PKG_NAME="${PKG_NAME:-qualcomm-qepm}"
ARCH="${ARCH:-x64}"
MAINTAINER="${MAINTAINER:-Maintainer <maintainer@example.com>}"
DESCRIPTION="${DESCRIPTION:-Qualcomm Embedded Power Measurement tool package}"
INSTALL_PREFIX="${INSTALL_PREFIX:-/opt/qcom/QEPM}"
CONFIG_INSTALL_DIR="/var/lib/qcom/data/QEPM"
APP_NAME="$(basename "$INSTALL_PREFIX")"

case "${1:-}" in
  -v|--version|version)
    echo "$PKG_NAME $VERSION"
    exit 0
    ;;
esac

OPTION_ZIP="${1:-}"

BASE_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# Auto-detect version from version.h if not set
if [ -z "${VERSION:-}" ]; then
    VERSION_FILE="$BASE_DIR/../../src/libraries/qcommon-console/version.h"
    if [ -f "$VERSION_FILE" ]; then
        VERSION=$(grep -oP '(?<=#define QEPM_VERSION\s+")[^"]+' "$VERSION_FILE" || echo "5.5.2")
    else
        VERSION="5.5.2"
    fi
fi

# Source directories
REPO_ROOT="$(realpath "$BASE_DIR/../..")"
SRC_DIR="$(realpath "$REPO_ROOT/__Builds/Linux/Release")"
CONFIG_SRC_DIR="$(realpath "$REPO_ROOT/configurations")"
EXAMPLES_SRC_DIR="$(realpath "$REPO_ROOT/examples")"
INTERFACES_SRC_DIR="$(realpath "$REPO_ROOT/interfaces")"
PYTHON_SRC_DIR="$(realpath "$REPO_ROOT/interfaces/Python")"
PLUGINS_SRC_DIR="$SRC_DIR/plugins"

DOCS_SRC_DIR=""
for cand in "$REPO_ROOT/__Builds/docs" "$REPO_ROOT/docs/tools/_build/html" "$REPO_ROOT/docs"; do
    if [ -d "$cand/getting-started" ] && compgen -G "$cand/getting-started/*.html" >/dev/null 2>&1; then
        DOCS_SRC_DIR="$(realpath "$cand")"
        break
    fi
done
if [ -z "$DOCS_SRC_DIR" ] && [ -f "$REPO_ROOT/docs/tools/generate-docs.py" ]; then
    echo "Built HTML docs not found; generating via docs/tools/generate-docs.py..."
    if ! (cd "$REPO_ROOT/docs/tools" && python3 generate-docs.py); then
        echo "ERROR: docs/tools/generate-docs.py failed." >&2
        exit 1
    fi
    if [ -d "$REPO_ROOT/docs/tools/_build/html/getting-started" ] && compgen -G "$REPO_ROOT/docs/tools/_build/html/getting-started/*.html" >/dev/null 2>&1; then
        DOCS_SRC_DIR="$(realpath "$REPO_ROOT/docs/tools/_build/html")"
    fi
fi

OUTPUT_DIR="${OUTPUT_DIR:-$BASE_DIR/build}"

DEB_ARCH="$ARCH"
case "$(echo "$ARCH" | tr '[:upper:]' '[:lower:]')" in
  linux-anycpu|anycpu|any|noarch|all)
    DEB_ARCH="all"
    ;;
  x86_64|x64|amd64)
    DEB_ARCH="amd64"
    ;;
  aarch64|arm64)
    DEB_ARCH="arm64"
    ;;
  armhf)
    DEB_ARCH="armhf"
    ;;
  i386|x86)
    DEB_ARCH="i386"
    ;;
esac

if ! command -v dpkg-deb >/dev/null 2>&1; then
    echo "ERROR: dpkg-deb not found." >&2
    exit 1
fi

missing=0

for d in bin lib; do
    if [ ! -d "$SRC_DIR/$d" ]; then
        echo "ERROR: Missing source directory: $SRC_DIR/$d" >&2
        missing=1
    elif [ -z "$(ls -A "$SRC_DIR/$d")" ]; then
        echo "ERROR: Source directory empty: $SRC_DIR/$d" >&2
        missing=1
    fi
done

if [ ! -d "$CONFIG_SRC_DIR" ]; then
    echo "ERROR: Missing configurations directory: $CONFIG_SRC_DIR" >&2
    missing=1
fi

if { [ -z "$DOCS_SRC_DIR" ] || [ ! -d "$DOCS_SRC_DIR" ]; } && [ "${ALLOW_MISSING_DOCS:-0}" != "1" ]; then
    echo "ERROR: Missing built HTML docs directory (getting-started/*.html not found)." >&2
    missing=1
fi

if [ ! -d "$EXAMPLES_SRC_DIR" ]; then
    echo "ERROR: Missing examples directory: $EXAMPLES_SRC_DIR" >&2
    missing=1
fi

if [ ! -d "$INTERFACES_SRC_DIR" ]; then
    echo "ERROR: Missing interfaces directory: $INTERFACES_SRC_DIR" >&2
    missing=1
fi

if [ ! -d "$PYTHON_SRC_DIR" ]; then
    echo "ERROR: Missing python directory: $PYTHON_SRC_DIR" >&2
    missing=1
fi

if [ ! -d "$PLUGINS_SRC_DIR" ]; then
    echo "ERROR: Missing plugins directory: $PLUGINS_SRC_DIR" >&2
    missing=1
fi

if [ "$missing" -ne 0 ]; then
    exit 1
fi

WORKDIR="$(mktemp -d -t "${PKG_NAME}-build-XXXXXX")"
BUILDROOT="$WORKDIR/${PKG_NAME}_${VERSION}"

trap 'if [ "${NO_CLEANUP:-0}" -ne 1 ]; then rm -rf "$WORKDIR"; fi' EXIT

mkdir -p "$BUILDROOT/DEBIAN"
mkdir -p "$BUILDROOT$INSTALL_PREFIX/bin"
mkdir -p "$BUILDROOT$INSTALL_PREFIX/lib"
mkdir -p "$BUILDROOT$INSTALL_PREFIX/examples"
mkdir -p "$BUILDROOT$INSTALL_PREFIX/python"
mkdir -p "$BUILDROOT$INSTALL_PREFIX/plugins"
mkdir -p "$BUILDROOT$INSTALL_PREFIX/docs/$APP_NAME"
mkdir -p "$BUILDROOT$CONFIG_INSTALL_DIR/configurations"
mkdir -p "$BUILDROOT$CONFIG_INSTALL_DIR/interfaces"
mkdir -p "$OUTPUT_DIR"

chmod 0755 "$BUILDROOT/DEBIAN"

echo "Copying bin..."
cp -a "$SRC_DIR/bin/." "$BUILDROOT$INSTALL_PREFIX/bin/"

echo "Copying lib..."
cp -a "$SRC_DIR/lib/." "$BUILDROOT$INSTALL_PREFIX/lib/"

echo "Copying configurations..."
cp -a "$CONFIG_SRC_DIR/." \
      "$BUILDROOT$CONFIG_INSTALL_DIR/configurations/"

echo "Copying examples..."
cp -a "$EXAMPLES_SRC_DIR/." \
      "$BUILDROOT$INSTALL_PREFIX/examples/"

echo "Copying interfaces..."

for cppMod in EPMDev UDASDev; do
    CPP_HEADER_SRC="$INTERFACES_SRC_DIR/C++/$cppMod"

    if [ -d "$CPP_HEADER_SRC" ]; then
        CPP_HEADER_DEST="$BUILDROOT$CONFIG_INSTALL_DIR/interfaces/C++/$cppMod"
        mkdir -p "$CPP_HEADER_DEST"
        find "$CPP_HEADER_SRC" -maxdepth 1 -type f -name '*.h' \
            -exec cp -a {} "$CPP_HEADER_DEST/" \;
    else
        echo "WARNING: No interfaces/C++/$cppMod directory found; C++ headers will be absent from the package." >&2
    fi
done

for lang in Python "C#"; do
    LANG_SRC="$INTERFACES_SRC_DIR/$lang"

    if [ -d "$LANG_SRC" ]; then
        LANG_DEST="$BUILDROOT$CONFIG_INSTALL_DIR/interfaces/$lang"
        mkdir -p "$LANG_DEST"
        cp -a "$LANG_SRC/." "$LANG_DEST/"
    else
        echo "WARNING: No interfaces/$lang directory found; $lang interface will be absent from the package." >&2
    fi
done

echo "Copying Python..."
cp -a "$PYTHON_SRC_DIR/." \
      "$BUILDROOT$INSTALL_PREFIX/python/"

echo "Copying plugins..."
cp -a "$PLUGINS_SRC_DIR/." \
      "$BUILDROOT$INSTALL_PREFIX/plugins/"

if [ -n "$DOCS_SRC_DIR" ] && [ -d "$DOCS_SRC_DIR" ]; then
    echo "Copying docs from $DOCS_SRC_DIR..."
    cp -a "$DOCS_SRC_DIR/." \
          "$BUILDROOT$INSTALL_PREFIX/docs/$APP_NAME/"
else
    echo "WARNING: No built HTML docs directory found; offline documentation will be absent from the package." >&2
fi

find "$BUILDROOT$INSTALL_PREFIX/bin" -type f -exec chmod 755 {} \;
find "$BUILDROOT$INSTALL_PREFIX/lib" -type f -exec chmod 755 {} \;

find "$BUILDROOT$INSTALL_PREFIX/examples" -type f -exec chmod 644 {} \; || true
find "$BUILDROOT$INSTALL_PREFIX/plugins" -type f -exec chmod 644 {} \; || true
find "$BUILDROOT$INSTALL_PREFIX/python" -type f -exec chmod 644 {} \; || true
find "$BUILDROOT$INSTALL_PREFIX/docs" -type f -exec chmod 644 {} \; || true

find "$BUILDROOT$CONFIG_INSTALL_DIR/configurations" -type f -exec chmod 644 {} \; || true

find "$BUILDROOT$CONFIG_INSTALL_DIR/interfaces" -type f -exec chmod 644 {} \; || true
find "$BUILDROOT$CONFIG_INSTALL_DIR/interfaces" -type d -exec chmod 755 {} \; || true
find "$BUILDROOT$CONFIG_INSTALL_DIR/interfaces" -type f -name '*.sh' -exec chmod 755 {} \; || true

###############################################################################
# Validate Qt Plugin Dependencies
###############################################################################

echo ""
echo "Validating Qt plugin dependencies..."

find "$BUILDROOT$INSTALL_PREFIX/plugins" \
    -type f \
    -name "*.so*" | while read -r plugin
do

    missing=$(
        LD_LIBRARY_PATH="$BUILDROOT$INSTALL_PREFIX/lib" \
        ldd "$plugin" 2>/dev/null |
        grep "not found" |
        grep -v "libxcb-" ||
        true
    )

    if [ -n "$missing" ]; then

        echo ""
        echo "ERROR: Missing dependencies detected for:"
        echo "  $plugin"
        echo ""
        echo "$missing"
        exit 1

    fi

done

echo "Qt plugin dependency validation passed."

###############################################################################
# Verify Qt XCB Runtime Support
###############################################################################

if [ -d "$BUILDROOT$INSTALL_PREFIX/plugins/platforms" ]; then

    if ! find "$BUILDROOT$INSTALL_PREFIX/lib" \
            -name "libQt6XcbQpa.so*" | grep -q .; then

        echo ""
        echo "ERROR: libQt6XcbQpa was not packaged."
        echo "Expected to find:"
        echo "  libQt6XcbQpa.so"
        echo "  libQt6XcbQpa.so.6"
        echo "  libQt6XcbQpa.so.<version>"
        echo ""
        echo "Please fix the Qt deployment step."
        exit 1

    fi

fi

###############################################################################
# Fix RUNPATH for deployed binaries
###############################################################################

if command -v patchelf >/dev/null 2>&1; then

    echo "Fixing RUNPATH..."

    find "$BUILDROOT$INSTALL_PREFIX/bin" \
        -type f \
        -executable | while read -r exe
    do
        echo "Patching: $exe"

        patchelf \
            --set-rpath '$ORIGIN/../lib' \
            "$exe"
    done

else

    echo "WARNING: patchelf not found."
    echo "Install it using:"
    echo "  sudo apt install patchelf"

fi

chown -R root:root "$BUILDROOT" 2>/dev/null || true

cat > "$BUILDROOT/DEBIAN/control" <<EOF
Package: $PKG_NAME
Version: $VERSION
Section: utils
Priority: optional
Architecture: $DEB_ARCH
Maintainer: $MAINTAINER
Depends: bash, coreutils, libxcb-cursor0, libxcb-icccm4, libxcb-util1, libxcb-image0, libxcb-keysyms1, libxcb-render-util0, libusb-0.1-4
Description: $DESCRIPTION
EOF

chmod 0644 "$BUILDROOT/DEBIAN/control"

cat > "$BUILDROOT/DEBIAN/postinst" <<EOF
#!/usr/bin/env bash
set -e

INSTALL_PREFIX="$INSTALL_PREFIX"
CONFIG_DIR="$CONFIG_INSTALL_DIR/configurations"
INTERFACES_DIR="$CONFIG_INSTALL_DIR/interfaces"
LOG_FILE="\$INSTALL_PREFIX/qepm_install.log"

export LD_LIBRARY_PATH="\$INSTALL_PREFIX/lib:\${LD_LIBRARY_PATH:-}"

mkdir -p "\$INSTALL_PREFIX" || true

touch "\$LOG_FILE" || true
chmod 0644 "\$LOG_FILE" || true

echo "" >> "\$LOG_FILE"
echo "==============================================================" >> "\$LOG_FILE"
echo "[QEPM] Installation started: \$(date)" >> "\$LOG_FILE"
echo "==============================================================" >> "\$LOG_FILE"
echo "[QEPM] Install prefix   : \$INSTALL_PREFIX" >> "\$LOG_FILE"
echo "[QEPM] Configurations   : \$CONFIG_DIR" >> "\$LOG_FILE"
echo "[QEPM] Interfaces       : \$INTERFACES_DIR" >> "\$LOG_FILE"

chmod -R 0755 "\$INSTALL_PREFIX" || true
chmod -R 0755 "$CONFIG_INSTALL_DIR" || true

chown -R root:root "\$INSTALL_PREFIX" || true
chown -R root:root "$CONFIG_INSTALL_DIR" || true

###############################################################################
# Ensure libxcb-cursor0 is installed
###############################################################################

if ! ldconfig -p 2>/dev/null | grep -q "libxcb-cursor.so.0"; then

    echo "[QEPM] libxcb-cursor0 not found. Installing..." \
        >> "\$LOG_FILE"

    apt-get update \
        >> "\$LOG_FILE" 2>&1 || true

    DEBIAN_FRONTEND=noninteractive \
    apt-get install -y \
        libxcb-cursor0 \
        libxcb-icccm4 \
        libxcb-util1 \
        libxcb-image0 \
        libxcb-keysyms1 \
        libxcb-render-util0 \
        libusb-0.1-4 \
    >> "\$LOG_FILE" 2>&1 || true

    ldconfig >/dev/null 2>&1 || true

    if ldconfig -p 2>/dev/null | grep -q "libxcb-cursor.so.0"; then

        echo "[QEPM] Successfully installed libxcb-cursor0." \
            >> "\$LOG_FILE"

    else

        echo "[QEPM] WARNING: Failed to install libxcb-cursor0." \
            >> "\$LOG_FILE"

    fi

fi

echo "[QEPM] Installation complete." >> "\$LOG_FILE"

exit 0
EOF

chmod 0755 "$BUILDROOT/DEBIAN/postinst"

cat > "$BUILDROOT/DEBIAN/prerm" <<'EOF'
#!/usr/bin/env bash
set -e

LOG_FILE="/opt/qcom/QEPM/qepm_install.log"

if [ -f "$LOG_FILE" ]; then
    echo "" >> "$LOG_FILE" 2>&1
    echo "==============================================================" >> "$LOG_FILE" 2>&1
    echo "[QEPM] Uninstall started: $(date)" >> "$LOG_FILE" 2>&1
    echo "==============================================================" >> "$LOG_FILE" 2>&1
fi

exit 0
EOF

chmod 0755 "$BUILDROOT/DEBIAN/prerm"

cat > "$BUILDROOT/DEBIAN/postrm" <<'EOF'
#!/usr/bin/env bash
set -e

LOG_FILE="/opt/qcom/QEPM/qepm_install.log"

# Remove installation log
rm -f "$LOG_FILE"

# Remove QEPM install directory if empty
rmdir /opt/qcom/QEPM 2>/dev/null || true
rmdir /var/lib/qcom/data/QEPM/interfaces 2>/dev/null || true
rmdir /var/lib/qcom/data/QEPM/configurations 2>/dev/null || true
rmdir /var/lib/qcom/data/QEPM 2>/dev/null || true

# Remove parent directory if empty
rmdir /var/lib/qcom/data 2>/dev/null || true

exit 0
EOF

chmod 0755 "$BUILDROOT/DEBIAN/postrm"

OUTPUT_DEB="$OUTPUT_DIR/${PKG_NAME}_${VERSION}_${ARCH}.deb"

echo "Building package -> $OUTPUT_DEB"

if dpkg-deb --help 2>&1 | grep -q -- '--root-owner-group'; then
    dpkg-deb --build --root-owner-group "$BUILDROOT" "$OUTPUT_DEB"
else
    dpkg-deb --build "$BUILDROOT" "$OUTPUT_DEB"
fi

echo "Successfully built: $OUTPUT_DEB"

ZIP_FOLDER="${PKG_NAME}_${VERSION}_${ARCH}"

if [ "${OPTION_ZIP:-}" = "zip" ]; then
    mkdir -p "$ZIP_FOLDER"

    cp "$OUTPUT_DEB" "$ZIP_FOLDER/"

    [ -f "./README.md" ] && \
        cp "./README.md" "$ZIP_FOLDER/"

    [ -f "./CHANGELOG.md" ] && \
        cp "./CHANGELOG.md" "$ZIP_FOLDER/"

    zip -r "${ZIP_FOLDER}.zip" "$ZIP_FOLDER"

    rm -rf "$ZIP_FOLDER"

    echo "Archive created: ${ZIP_FOLDER}.zip"
fi
