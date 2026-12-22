"""Downloads IROK's stock App V1.1.0 image to firmware/stock/ and checks its SHA-256.

The build and the check both start from this file. It is IROK's, so it is not in the repository.
"""
import hashlib
import os
import sys
import urllib.request

URL = "https://s.joyway.net/packages/firmware/mg75/MG75_PRO_App_v1.1.0_20260319a.bin"
SHA256 = "356aa3a6c6c77fde51f32d041c9aaa5b145aca183e8024e085410fdd20544feb"
STOCK_BIN = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "stock",
                                          "MG75_PRO_App_v1.1.0_20260319a.bin"))


def load_stock() -> bytes:
    """Returns the stock image, downloading it the first time."""
    if os.path.isfile(STOCK_BIN):
        with open(STOCK_BIN, "rb") as f:
            data = f.read()
    else:
        print(f"Downloading {URL}")
        with urllib.request.urlopen(URL, timeout=30) as r:
            data = r.read()
    got = hashlib.sha256(data).hexdigest()
    if got != SHA256:
        sys.exit(f"Wrong stock image: SHA-256 {got}, expected {SHA256}")
    if not os.path.isfile(STOCK_BIN):
        os.makedirs(os.path.dirname(STOCK_BIN), exist_ok=True)
        with open(STOCK_BIN, "wb") as f:
            f.write(data)
    return data


if __name__ == "__main__":
    load_stock()
    print(f"OK: {STOCK_BIN}")
