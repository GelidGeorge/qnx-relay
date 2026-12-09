#!/usr/bin/env python3
"""Make the fleet's certificate authority and one key and certificate per car (relayd -c).

    fleet/make-certs.py OUTDIR [NCARS]

Writes OUTDIR/ca.key (the authority's private key: stays on this machine, never on a car),
OUTDIR/carN/{ca.pub, car.key, car.cert} for each car, and OUTDIR/rogue/ with a key and a
certificate signed by a different, made-up authority (for the attack tests).
Format: car/include/relay_cert.h. Uses the openssl command (ECDSA P-256, SHA-256).
A demo authority: a real one keeps its key in a hardware module and issues short-lived
pseudonym certificates; this one is a file, and each car gets a single certificate.
"""
import os
import struct
import subprocess
import sys
import tempfile
import time

def run(*a, data=None):
    return subprocess.run(a, input=data, check=True, capture_output=True).stdout

def new_key(path):
    run("openssl", "ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", path)

def public_point(key_path):
    """The key's public point, compressed: 33 bytes (the end of its DER encoding)."""
    der = run("openssl", "ec", "-in", key_path, "-pubout", "-conv_form", "compressed", "-outform", "DER")
    return der[-33:]

def der_int(b, i):
    assert b[i] == 0x02
    n = b[i + 1]
    return int.from_bytes(b[i + 2:i + 2 + n], "big"), i + 2 + n

def sign(key_path, data):
    """ECDSA signature as r || s, 32 bytes each (openssl gives DER)."""
    with tempfile.NamedTemporaryFile() as f:
        f.write(data)
        f.flush()
        der = run("openssl", "dgst", "-sha256", "-sign", key_path, f.name)
    assert der[0] == 0x30
    i = 2 if der[1] < 0x80 else 2 + (der[1] & 0x7F)
    r, i = der_int(der, i)
    s, i = der_int(der, i)
    return r.to_bytes(32, "big") + s.to_bytes(32, "big")

def issue(ca_key, car_dir, serial, days=365):
    os.makedirs(car_dir, exist_ok=True)
    new_key(f"{car_dir}/car.key")
    body = struct.pack("<II", serial, int(time.time()) + days * 86400) + public_point(f"{car_dir}/car.key")
    open(f"{car_dir}/car.cert", "wb").write(body + sign(ca_key, body))
    open(f"{car_dir}/ca.pub", "wb").write(public_point(ca_key))

def main():
    out, n = sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 8
    os.makedirs(out, exist_ok=True)
    new_key(f"{out}/ca.key")
    for i in range(1, n + 1):
        issue(f"{out}/ca.key", f"{out}/car{i}", 1000 + i)
    with tempfile.TemporaryDirectory() as t:              # an authority nobody trusts
        new_key(f"{t}/ca.key")
        issue(f"{t}/ca.key", f"{out}/rogue", 6666)
    print(f"{out}: authority key, {n} car certificates (numbers 1001 to {1000 + n}), 1 rogue certificate")

if __name__ == "__main__":
    main()
