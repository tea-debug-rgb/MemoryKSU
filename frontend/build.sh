#!/usr/bin/env bash
# Called by ../build.sh. Public SDK tools only; never generates or replaces a signing key.
# https://developer.android.com/tools/aapt2
# https://developer.android.com/tools/d8
# https://developer.android.com/tools/apksigner
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
[ "$#" -eq 4 ] || { echo 'usage: frontend/build.sh <sdk> <output> <version> <version-code>' >&2; exit 2; }
SDK="$1"; OUT="$2"; VERSION="$3"; VERSION_CODE="$4"
TOOLS="$SDK/build-tools/36.0.0"
ANDROID_JAR="$SDK/platforms/android-36/android.jar"
fail() { echo "frontend/build.sh: $*" >&2; exit 1; }
native_path() { if command -v cygpath >/dev/null 2>&1; then cygpath -m "$1"; else printf '%s\n' "$1"; fi; }
tool() {
  local name="$1" suffix
  for suffix in '' '.exe' '.bat'; do
    if [ -f "$TOOLS/$name$suffix" ]; then printf '%s\n' "$TOOLS/$name$suffix"; return; fi
  done
  fail "missing SDK tool $name under $TOOLS"
}
AAPT2="$(tool aapt2)"; ZIPALIGN="$(tool zipalign)"; APKSIGNER="$(tool apksigner)"; D8="$(tool d8)"
[ -f "$ANDROID_JAR" ] || fail 'Android SDK platform 36 is required'
command -v javac >/dev/null 2>&1 || fail 'JDK 17+ javac is required'
[ -n "${MEMORYKSU_KEYSTORE:-}" ] && [ -f "$MEMORYKSU_KEYSTORE" ] || fail 'set MEMORYKSU_KEYSTORE to your retained signing keystore'
[ -n "${MEMORYKSU_KEYSTORE_PASSWORD_FILE:-}" ] && [ -f "$MEMORYKSU_KEYSTORE_PASSWORD_FILE" ] || fail 'set MEMORYKSU_KEYSTORE_PASSWORD_FILE to a private password file outside the repository'
KEY_ALIAS="${MEMORYKSU_KEY_ALIAS:-memoryksu}"
PYTHON="${MEMORYKSU_PYTHON:-python}"
rm -rf "$OUT"
mkdir -p "$OUT/gen" "$OUT/classes" "$OUT/dex"
"$AAPT2" compile --dir "$(native_path "$ROOT/res")" -o "$(native_path "$OUT/compiled-res.zip")"
"$AAPT2" link "$(native_path "$OUT/compiled-res.zip")" --manifest "$(native_path "$ROOT/AndroidManifest.xml")" \
  -I "$(native_path "$ANDROID_JAR")" --min-sdk-version 31 --target-sdk-version 36 \
  --version-code "$VERSION_CODE" --version-name "$VERSION" --java "$(native_path "$OUT/gen")" \
  -o "$(native_path "$OUT/resources.apk")"
mapfile -t SOURCES < <(find "$ROOT/src" "$OUT/gen" -type f -name '*.java' | sort)
SOURCES_NATIVE=()
for source in "${SOURCES[@]}"; do SOURCES_NATIVE+=("$(native_path "$source")"); done
# javac needs the Java 8 lambda bootstrap; Android's stub LambdaMetafactory is not a
# compiler bootstrap library. d8 desugars the resulting Java 8 bytecode for Android.
javac -encoding UTF-8 --release 8 \
  -classpath "$(native_path "$ANDROID_JAR")" -d "$(native_path "$OUT/classes")" "${SOURCES_NATIVE[@]}"
mapfile -t CLASSES < <(find "$OUT/classes" -type f -name '*.class' | sort)
[ "${#CLASSES[@]}" -gt 0 ] || fail 'javac produced no classes'
CLASSES_NATIVE=()
for class_file in "${CLASSES[@]}"; do CLASSES_NATIVE+=("$(native_path "$class_file")"); done
"$D8" --min-api 31 --lib "$(native_path "$ANDROID_JAR")" --output "$(native_path "$OUT/dex")" "${CLASSES_NATIVE[@]}"
[ -f "$OUT/dex/classes.dex" ] && [ ! -f "$OUT/dex/classes2.dex" ] || fail 'companion must contain exactly one dex'
# Fixed entry metadata before alignment and signing; no timestamp-dependent JAR signing.
"$PYTHON" - "$(native_path "$OUT")" <<'PY'
import sys, zipfile
from pathlib import Path
root = Path(sys.argv[1])
with zipfile.ZipFile(root / 'resources.apk') as resources:
    entries = {name: resources.read(name) for name in resources.namelist()}
entries['classes.dex'] = (root / 'dex/classes.dex').read_bytes()
with zipfile.ZipFile(root / 'base.apk', 'w') as archive:
    for name, data in sorted(entries.items()):
        entry = zipfile.ZipInfo(name, (2000, 1, 1, 0, 0, 0))
        entry.compress_type = zipfile.ZIP_STORED
        entry.external_attr = 0o100644 << 16
        archive.writestr(entry, data)
PY
"$ZIPALIGN" -f 4 "$(native_path "$OUT/base.apk")" "$(native_path "$OUT/aligned.apk")"
"$APKSIGNER" sign --ks "$(native_path "$MEMORYKSU_KEYSTORE")" --ks-key-alias "$KEY_ALIAS" \
  --ks-pass "file:$(native_path "$MEMORYKSU_KEYSTORE_PASSWORD_FILE")" \
  --v1-signing-enabled false --v2-signing-enabled true --v3-signing-enabled true --v4-signing-enabled false \
  --out "$(native_path "$OUT/companion.apk")" "$(native_path "$OUT/aligned.apk")"
"$APKSIGNER" verify --verbose --print-certs --min-sdk-version 31 "$(native_path "$OUT/companion.apk")"
"$AAPT2" dump badging "$(native_path "$OUT/companion.apk")" > "$OUT/badging.txt"
grep -Fq "package: name='com.memoryksu.companion' versionCode='$VERSION_CODE' versionName='$VERSION'" "$OUT/badging.txt" || fail 'APK package identity or version does not match'
printf 'PASS companion APK %s (%s), retained signing key\n' "$VERSION" "$VERSION_CODE"
