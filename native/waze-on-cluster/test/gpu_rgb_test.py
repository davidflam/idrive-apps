"""Run the standalone headless GLES diagnostic against the real CPU packer."""
import random
import struct
import subprocess
import sys


def check(data, expected):
    result = subprocess.run([sys.argv[1]], input=data, stdout=subprocess.PIPE,
                            timeout=30, check=True).stdout.decode()
    print(result, end="")
    assert expected in result and "verify failed" not in result
    return result


def atlas(w, h, data):
    assert len(data) == w*h*3//2
    return struct.pack("=II", w, h) + data


rng = random.Random(191)
mixed = atlas(4, 4, bytes([128])*24)
mixed += atlas(68, 36, bytes(rng.randrange(256) for _ in range(68*36*3//2)))
mixed += atlas(640, 240, bytes(range(256))*900)
assert check(mixed, "blocks 9600").count("verify ok") == 3
full = atlas(1920, 720, rng.getrandbits(1920*720*12).to_bytes(2073600, "little"))
assert "verify ok" in check(full, "blocks 86400")
check(struct.pack("=II", 1924, 720), "invalid sample dimensions")
check(struct.pack("=II", 1920, 720), "truncated sample")
assert "verify ok" in check(b"", "synthetic fallback")
