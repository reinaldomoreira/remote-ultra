#!/bin/bash
# Tiny apps for TestUpdater, with the product's name and id: one installed, the others in a .dmg like that of an update.
# Opened without arguments, an app writes its version beside itself and stays until that file is gone.
#   updater-apps.sh <new folder>
set -euo pipefail
brand=$(cd "$(dirname "$0")" && pwd)/../../../packaging/brand.json
name=$(plutil -extract name raw -o - "$brand")
id=$(plutil -extract id raw -o - "$brand")
mkdir -p "$1/installed"
cd "$1"
cat > app.c <<'C'
#include <stdio.h>
#include <string.h>
#include <unistd.h>
int main(int argc, char **argv) {
  if (argc > 1) return puts(VERSION) < 0 || END;
  char path[4096];
  snprintf(path, sizeof path, "%s", argv[0]);
  strcpy(strstr(path, ".app/") + 4, ".started");
  FILE *file = fopen(path, "w");
  fputs(VERSION, file);
  fclose(file);
  for (int i = 0; i < 600 && access(path, F_OK) == 0; i++) usleep(100000);
}
C

# app <folder> <version> <id> <oldest macOS> <what --version does at the end> [oldest macOS of a host inside]
app() {
  local contents="$1/$name.app/Contents"
  mkdir -p "$contents/MacOS"
  clang -DVERSION="\"$2\"" -DEND="$5" -o "$contents/MacOS/app" app.c
  plutil -create xml1 "$contents/Info.plist"
  plutil -insert CFBundleExecutable -string app "$contents/Info.plist"
  plutil -insert CFBundlePackageType -string APPL "$contents/Info.plist"
  plutil -insert CFBundleIdentifier -string "$3" "$contents/Info.plist"
  plutil -insert CFBundleShortVersionString -string "$2" "$contents/Info.plist"
  plutil -insert LSMinimumSystemVersion -string "$4" "$contents/Info.plist"
  if [ $# -gt 5 ]; then
    app "$1/$name.app/Contents/Library/LoginItems" "$2" "$3.host" "$6" 0
  fi
  codesign --force --sign - "$1/$name.app"
}
image() { hdiutil create -quiet -volname "$name" -srcfolder "$1" -ov "$1.dmg"; }

app installed 1.0.0 "$id" 13.0 0
app new 2.0.0 "$id" 13.0 0
app old 1.0.0 "$id" 13.0 0
app other 2.0.0 com.example.other 13.0 0
app too-new 2.0.0 "$id" 99.0 0
app does-not-start 2.0.0 "$id" 13.0 1
app hangs 2.0.0 "$id" 13.0 'sleep(600)'
app host-too-new 2.0.0 "$id" 13.0 0 99.0
app damaged 2.0.0 "$id" 13.0 0
echo changed > "damaged/$name.app/Contents/MacOS/added"
mkdir empty
for folder in new old other too-new does-not-start hangs host-too-new damaged empty; do
  image "$folder" || image "$folder" # hdiutil sometimes fails with "Resource busy"
done
