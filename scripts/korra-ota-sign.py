#!/usr/bin/env python3
"""Sign a KorraOS rootfs.tar.gz release image with Ed25519 (KORRAOS-OTA-V1 manifest)."""
import argparse
import hashlib
import os
import subprocess
import sys
import tempfile


def sha256_file(path: str) -> tuple[str, int]:
    h = hashlib.sha256()
    total = 0
    with open(path, "rb") as f:
        while True:
            chunk = f.read(131072)
            if not chunk:
                break
            h.update(chunk)
            total += len(chunk)
    return h.hexdigest(), total


def main() -> int:
    ap = argparse.ArgumentParser(description="Sign KorraOS OTA rootfs.tar.gz with Ed25519")
    ap.add_argument("image", help="Path to rootfs.tar.gz")
    ap.add_argument("--version", required=True, help="Release version (e.g. 1.1.0)")
    ap.add_argument("--key", default=os.path.expanduser("~/.korraos-ota-signing.key"),
                    help="Path to Ed25519 PEM private key")
    ap.add_argument("--board", default="wd-korra-rtd1195", help="Target board identifier")
    ap.add_argument("-o", "--output", help="Output manifest path (default: <image>.manifest)")
    args = ap.parse_args()

    if not os.path.isfile(args.image):
        sys.stderr.write(f"ERROR: image not found: {args.image}\n")
        return 1
    if not os.path.isfile(args.key):
        sys.stderr.write(f"ERROR: private key not found: {args.key}\n")
        return 1

    digest, size = sha256_file(args.image)
    payload = (
        f"KORRAOS-OTA-V1\n"
        f"version={args.version}\n"
        f"board={args.board}\n"
        f"file={os.path.basename(args.image)}\n"
        f"size={size}\n"
        f"sha256={digest}\n"
    ).encode("utf-8")

    with tempfile.NamedTemporaryFile(delete=False) as tf_in, tempfile.NamedTemporaryFile(delete=False) as tf_sig:
        in_path, sig_path = tf_in.name, tf_sig.name
        tf_in.write(payload)
    try:
        subprocess.check_call([
            "openssl", "pkeyutl", "-sign", "-inkey", args.key,
            "-rawin", "-in", in_path, "-out", sig_path,
        ])
        with open(sig_path, "rb") as f:
            sig = f.read()
        if len(sig) != 64:
            sys.stderr.write(f"ERROR: unexpected Ed25519 signature length: {len(sig)}\n")
            return 1
    finally:
        for p in (in_path, sig_path):
            try:
                os.unlink(p)
            except OSError:
                pass

    out_path = args.output or (args.image + ".manifest")
    with open(out_path, "wb") as f:
        f.write(payload + f"sig={sig.hex()}\n".encode("ascii"))
    print(f"[korra-ota-sign] Signed {out_path} (version={args.version}, size={size}, sha256={digest[:16]}...)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
