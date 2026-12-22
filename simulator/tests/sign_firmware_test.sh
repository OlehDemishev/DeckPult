#!/usr/bin/env bash
# scripts/sign-firmware.py makes files this firmware accepts: signs a made-up image with a fresh key and gives it to fw_update_test.
#   sign_firmware_test.sh <repository> <fw_update_test>
set -euo pipefail
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
new_key() {
  openssl ecparam -name prime256v1 -genkey -noout -out "$dir/$1.pem"
  openssl ec -in "$dir/$1.pem" -pubout -outform DER 2>/dev/null | tail -c 65 >"$dir/$1.pub"
  { echo "#define K { \\"; od -An -v -tx1 "$dir/$1.pub" | sed -E 's/([0-9a-f]{2})/0x\1,/g; s/$/ \\/'; echo "},"; } >"$dir/$1.h"
}
sign() { python3 "$1/scripts/sign-firmware.py" --board board-a --version "$2" --image "$dir/image" --public-keys "$dir/$3.h" \
  --key-file "$dir/key.pem" --out "$dir/file" 2>/dev/null; }
new_key key
new_key other
{ head -c 9000 /dev/zero; printf 'board-a\0 1.3.0\0 '; head -c 50 /dev/zero; } >"$dir/image"
for _ in 1 2 3 4 5 6 7 8; do # signatures differ each time; short numbers in them must be padded
  sign "$1" 1.3.0 key >/dev/null
  "$2" "$dir/file" "$dir/key.pub"
done
! "$2" "$dir/file" "$dir/other.pub" >/dev/null || { echo "accepted with another key"; exit 1; }
! sign "$1" 1.4.0 key || { echo "signed under a version the image does not have"; exit 1; }
! sign "$1" 1.3.0 other || { echo "signed although the firmware does not know the key"; exit 1; }
