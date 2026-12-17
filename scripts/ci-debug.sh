#!/bin/bash
# TEMPORARY: run the macOS tests under lldb and print the crash.
D=$(xcode-select -p)
X=$(find "$PWD/app-macos/.build/arm64-apple-macosx/debug" -maxdepth 4 -type f -name DeckPultPackageTests | head -1)
H=$D/Toolchains/XcodeDefault.xctoolchain/usr/libexec/swift/pm/swiftpm-testing-helper
P=$D/Platforms/MacOSX.platform/Developer
cp "$H" /tmp/helper && codesign -f -s - /tmp/helper
sudo DevToolsSecurity -enable
for i in 1 2 3 4 5; do
  sudo xcrun lldb --batch -o "settings set target.env-vars DYLD_FRAMEWORK_PATH=$P/Library/Frameworks DYLD_LIBRARY_PATH=$P/usr/lib" \
    -o run -k "thread info" -k "bt 60" -k "register read" -k "disassemble -p" -k "thread backtrace all -c 12" -k "quit 1" \
    -- /tmp/helper --test-bundle-path "$X" "$X" --testing-library swift-testing > lldb.txt 2>&1
  if grep -q "stop reason" lldb.txt; then grep -v "Test \|Suite " lldb.txt | tail -400; exit 0; fi
done
tail -40 lldb.txt; sudo ls -la /Library/Logs/DiagnosticReports
