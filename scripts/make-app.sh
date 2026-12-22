#!/bin/bash
# Bundles the SwiftPM executable into build/ZXSim.app.
# Usage: scripts/make-app.sh [release|debug]
set -euo pipefail
cd "$(dirname "$0")/.."
CONFIG="${1:-release}"
swift build -c "$CONFIG"
BIN="$(swift build -c "$CONFIG" --show-bin-path)"
APP="build/ZXSim.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp "$BIN/ZXSim" "$APP/Contents/MacOS/ZXSim"
# SwiftPM resource bundle (CRT.metal shader source).
if [ -d "$BIN/ZXSim_ZXSim.bundle" ]; then cp -R "$BIN/ZXSim_ZXSim.bundle" "$APP/Contents/Resources/"; fi
# ROMs, if present in the repo (48.rom is freely distributable; trdos.rom is user-supplied).
for r in 48.rom trdos.rom; do [ -f "roms/$r" ] && cp "roms/$r" "$APP/Contents/Resources/$r" || true; done

EXTS="tap tzx wav trd scl sna z80 zip"
DOCS=""
for e in $EXTS; do
  DOCS="$DOCS<dict><key>CFBundleTypeName</key><string>ZX Spectrum .$e file</string><key>CFBundleTypeExtensions</key><array><string>$e</string></array><key>CFBundleTypeRole</key><string>Viewer</string><key>LSHandlerRank</key><string>Alternate</string></dict>"
done

for e in nes; do
  DOCS="$DOCS<dict><key>CFBundleTypeName</key><string>NES .$e file</string><key>CFBundleTypeExtensions</key><array><string>$e</string></array><key>CFBundleTypeRole</key><string>Viewer</string><key>LSHandlerRank</key><string>Alternate</string></dict>"
done

# ZXSim's own saved-state files (.zxstate): ZXSim owns the type and exports its UTI.
DOCS="$DOCS<dict><key>CFBundleTypeName</key><string>ZXSim saved state</string><key>CFBundleTypeExtensions</key><array><string>zxstate</string></array><key>LSItemContentTypes</key><array><string>com.zxsim.zxstate</string></array><key>CFBundleTypeRole</key><string>Editor</string><key>LSHandlerRank</key><string>Owner</string></dict>"
UTIS="<dict><key>UTTypeIdentifier</key><string>com.zxsim.zxstate</string><key>UTTypeDescription</key><string>ZXSim saved state</string><key>UTTypeConformsTo</key><array><string>public.data</string></array><key>UTTypeTagSpecification</key><dict><key>public.filename-extension</key><array><string>zxstate</string></array></dict></dict>"

# NES saved states (.nesstate), also ZXSim's own type.
DOCS="$DOCS<dict><key>CFBundleTypeName</key><string>ZXSim NES saved state</string><key>CFBundleTypeExtensions</key><array><string>nesstate</string></array><key>LSItemContentTypes</key><array><string>com.zxsim.nesstate</string></array><key>CFBundleTypeRole</key><string>Editor</string><key>LSHandlerRank</key><string>Owner</string></dict>"
UTIS="$UTIS<dict><key>UTTypeIdentifier</key><string>com.zxsim.nesstate</string><key>UTTypeDescription</key><string>ZXSim NES saved state</string><key>UTTypeConformsTo</key><array><string>public.data</string></array><key>UTTypeTagSpecification</key><dict><key>public.filename-extension</key><array><string>nesstate</string></array></dict></dict>"

cat > "$APP/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleName</key><string>ZXSim</string>
  <key>CFBundleDisplayName</key><string>ZXSim</string>
  <key>CFBundleIdentifier</key><string>com.zxsim.ZXSim</string>
  <key>CFBundleExecutable</key><string>ZXSim</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>0.1</string>
  <key>CFBundleVersion</key><string>1</string>
  <key>LSMinimumSystemVersion</key><string>14.0</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSPrincipalClass</key><string>NSApplication</string>
  <key>LSApplicationCategoryType</key><string>public.app-category.games</string>
  <key>CFBundleDocumentTypes</key><array>$DOCS</array>
  <key>UTExportedTypeDeclarations</key><array>$UTIS</array>
</dict></plist>
PLIST

# Ad-hoc sign so Gatekeeper/Metal/audio permissions behave on Apple silicon.
codesign --force --deep --sign - "$APP" >/dev/null 2>&1 || echo "warning: codesign failed"
echo "Built $APP"
