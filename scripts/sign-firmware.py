#!/usr/bin/env python3
"""Makes an update file (docs/FIRMWARE-UPDATE.md, "Update file"): signed header + image.

  sign-firmware.py --board lcdwiki-es3c35p --version 1.2.0 --image firmware.bin --public-keys firmware/src/update/fw_keys.h \\
                   (--key-file dev.pem | --keychain-item NAME) --out lcdwiki-es3c35p.dpfw

The private key (PEM, P-256) comes from a file or from the login keychain (`security`, a generic password item). It goes to
openssl through a pipe and is never printed or written. Its public half has to be in --public-keys, the header the firmware was
built with: a deck would refuse the file otherwise. Standard library and the openssl command only.
"""
import argparse
import hashlib
import os
import re
import struct
import subprocess
import sys

FORMAT = 1


def openssl(key, *args, data=b""):
    """Runs openssl with the private key on a pipe of its own (/dev/fd/N) and `data` on stdin."""
    read, write = os.pipe()
    os.write(write, key)  # a P-256 key fits into the pipe
    os.close(write)
    try:
        done = subprocess.run(["openssl", *(a.replace("KEY", "/dev/fd/%d" % read) for a in args)], input=data,
                              capture_output=True, pass_fds=(read,))
    finally:
        os.close(read)
    if done.returncode != 0:
        sys.exit("error: openssl cannot use the key (a P-256 private key in PEM form is needed)")
    return done.stdout


def raw_signature(der):
    """DER SEQUENCE { INTEGER r, INTEGER s } -> r and s, 32 bytes each."""
    out, at = b"", 2
    for _ in range(2):
        assert der[at] == 2
        size = der[at + 1]
        out += int.from_bytes(der[at + 2:at + 2 + size], "big").to_bytes(32, "big")
        at += 2 + size
    return out


def public_keys(path):
    """The uncompressed points in a C header: every run of 65 bytes that starts with 0x04."""
    text = re.sub(r"//.*", "", open(path, encoding="utf-8").read())
    found = set()
    for block in re.findall(r"\{([^{}]*)\}", text):
        values = bytes(int(v, 16) for v in re.findall(r"0x([0-9a-fA-F]{2})\b", block))
        if len(values) == 65 and values[0] == 4:
            found.add(values)
    return found


def main():
    p = argparse.ArgumentParser()
    for name in ("board", "version", "image", "public-keys", "out"):
        p.add_argument("--" + name, required=True)
    source = p.add_mutually_exclusive_group(required=True)
    source.add_argument("--key-file")
    source.add_argument("--keychain-item")
    a = p.parse_args()
    if not re.fullmatch(r"\d{1,5}\.\d{1,5}\.\d{1,5}(-dev)?", a.version):
        sys.exit("error: the version must look like 1.2.3")
    if a.keychain_item and a.version.endswith("-dev"):
        sys.exit("error: a development build is not signed with the release key")
    image = open(a.image, "rb").read()
    # The file must be the firmware it is called: the image holds its own board id and version.
    for text in (a.board, a.version):
        if text.encode() + b"\0" not in image:
            sys.exit('error: %s does not contain "%s"; is it another build?' % (a.image, text))
    if a.key_file:
        key = open(a.key_file, "rb").read()
    else:
        found = subprocess.run(["security", "find-generic-password", "-w", "-s", a.keychain_item], capture_output=True)
        if found.returncode != 0:
            sys.exit('error: no keychain item "%s"' % a.keychain_item)
        key = found.stdout.strip()
        if not key.startswith(b"-----"):  # security prints an item with line breaks as hex digits
            key = bytes.fromhex(key.decode())
    public = openssl(key, "ec", "-in", "KEY", "-pubout", "-outform", "DER")[-65:]
    if public not in public_keys(a.public_keys):
        sys.exit("error: %s does not hold the public half of this key" % a.public_keys)
    header = struct.pack("<4sII48s24s32s12x", b"DPFW", FORMAT, len(image), a.board.encode(), a.version.encode(),
                         hashlib.sha256(image).digest())
    assert len(header) == 128
    signature = raw_signature(openssl(key, "dgst", "-sha256", "-sign", "KEY", data=header))
    with open(a.out, "wb") as f:
        f.write(header + signature + image)
    print("%s: firmware %s for %s, %d bytes" % (a.out, a.version, a.board, len(image)))


if __name__ == "__main__":
    main()
