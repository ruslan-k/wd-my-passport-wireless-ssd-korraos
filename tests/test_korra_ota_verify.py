#!/usr/bin/env python3
"""Host integration & negative security tests for Ed25519 signed OTA verification."""
import os
import shutil
import subprocess
import tempfile

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
BIN = os.path.join(REPO, "src", "korra-ota-verify", "korra-ota-verify")
SIGN = os.path.join(REPO, "scripts", "korra-ota-sign.py")


def main():
    if not os.path.exists(BIN):
        subprocess.check_call(["make", "-C", os.path.join(REPO, "src", "korra-ota-verify"), "all"])

    # 1. Built-in RFC 8032 Ed25519 + NIST SHA-256 test vectors
    subprocess.check_call([BIN, "--self-test"])
    print("1. RFC 8032 Ed25519 + SHA-256 self-test vectors: PASS")

    tmpd = tempfile.mkdtemp(prefix="korra_ota_sig_")
    try:
        key_p = os.path.join(tmpd, "test_ed25519.key")
        wrong_key_p = os.path.join(tmpd, "wrong_ed25519.key")
        subprocess.check_call(["openssl", "genpkey", "-algorithm", "ED25519", "-out", key_p],
                              stderr=subprocess.DEVNULL)
        subprocess.check_call(["openssl", "genpkey", "-algorithm", "ED25519", "-out", wrong_key_p],
                              stderr=subprocess.DEVNULL)
        der = subprocess.check_output(["openssl", "pkey", "-in", key_p, "-pubout", "-outform", "DER"],
                                      stderr=subprocess.DEVNULL)
        pk_hex = der[-32:].hex()
        assert len(pk_hex) == 64

        img_p = os.path.join(tmpd, "rootfs.tar.gz")
        with open(img_p, "wb") as f:
            f.write(b"KORRAOS-FAKE-ROOTFS-PAYLOAD-" * 4096)

        # 2. Sign valid manifest with OpenSSL and verify with C korra-ota-verify
        man_p = os.path.join(tmpd, "rootfs.tar.gz.manifest")
        subprocess.check_call(["python3", SIGN, img_p, "--version", "1.1.0", "--key", key_p, "-o", man_p])
        out = subprocess.check_output([BIN, "--pubkey", pk_hex, img_p, man_p]).decode()
        assert out.startswith("OK version=1.1.0 board=wd-korra-rtd1195 "), out
        print("2. OpenSSL Ed25519 sign -> C korra-ota-verify valid bundle: PASS")

        # 3. Tampered image byte -> MUST reject
        tampered_img = os.path.join(tmpd, "tampered.tar.gz")
        data = bytearray(open(img_p, "rb").read())
        data[100] ^= 0xFF
        open(tampered_img, "wb").write(data)
        rc = subprocess.call([BIN, "--pubkey", pk_hex, tampered_img, man_p],
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        assert rc != 0, "Expected failure on tampered image"
        print("3. Tampered image rejected: PASS")

        # 4. Tampered manifest field (version/size) -> MUST reject
        tampered_man = os.path.join(tmpd, "tampered.manifest")
        open(tampered_man, "w").write(open(man_p).read().replace("1.1.0", "1.1.9"))
        rc = subprocess.call([BIN, "--pubkey", pk_hex, img_p, tampered_man],
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        assert rc != 0, "Expected failure on tampered manifest"
        print("4. Tampered manifest rejected: PASS")

        # 5. Wrong signing key -> MUST reject
        wrong_man = os.path.join(tmpd, "wrong.manifest")
        subprocess.check_call(["python3", SIGN, img_p, "--version", "1.1.0", "--key", wrong_key_p, "-o", wrong_man])
        rc = subprocess.call([BIN, "--pubkey", pk_hex, img_p, wrong_man],
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        assert rc != 0, "Expected failure on wrong key"
        print("5. Untrusted signing key rejected: PASS")

        # 6. Wrong board identifier -> MUST reject even with valid signature!
        bad_board_man = os.path.join(tmpd, "badboard.manifest")
        subprocess.check_call(["python3", SIGN, img_p, "--version", "1.1.0", "--board", "other-board",
                               "--key", key_p, "-o", bad_board_man])
        rc = subprocess.call([BIN, "--pubkey", pk_hex, img_p, bad_board_man],
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        assert rc != 0, "Expected failure on wrong board"
        print("6. Wrong board manifest rejected: PASS")

        # 7. Trailing data injection after sig= -> MUST reject
        trail_man = os.path.join(tmpd, "trail.manifest")
        open(trail_man, "w").write(open(man_p).read() + "extra=injected\n")
        rc = subprocess.call([BIN, "--pubkey", pk_hex, img_p, trail_man],
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        assert rc != 0, "Expected failure on trailing manifest garbage"
        print("7. Trailing manifest garbage rejected: PASS")

        # 8. Anti-rollback (--min-version): older version blocked, same & newer (incl. 1.10.0 > 1.9.9) allowed
        rc = subprocess.call([BIN, "--pubkey", pk_hex, "--min-version", "1.2.0", img_p, man_p],
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        assert rc != 0, "Expected downgrade 1.1.0 < 1.2.0 to be rejected"
        out_eq = subprocess.check_output([BIN, "--pubkey", pk_hex, "--min-version", "1.1.0", img_p, man_p]).decode()
        assert out_eq.startswith("OK version=1.1.0 ")
        man_110 = os.path.join(tmpd, "v110.manifest")
        subprocess.check_call(["python3", SIGN, img_p, "--version", "1.10.0", "--key", key_p, "-o", man_110])
        out_gt = subprocess.check_output([BIN, "--pubkey", pk_hex, "--min-version", "1.9.9", img_p, man_110]).decode()
        assert out_gt.startswith("OK version=1.10.0 ")
        print("8. Anti-rollback (--min-version semver check): PASS")

        print("ALL 8 KORRA-OTA-VERIFY ED25519 TESTS PASSED!")
    finally:
        shutil.rmtree(tmpd, ignore_errors=True)


if __name__ == "__main__":
    main()
