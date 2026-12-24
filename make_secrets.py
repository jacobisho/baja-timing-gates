#!/usr/bin/env python3
"""Make a random radio key and wifi password and write them to gate/ and base/."""
import argparse
import os
import secrets
from pathlib import Path

here = Path(__file__).resolve().parent
files = [here / d / "secrets.h" for d in ("gate", "base")]

ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument("--force", action="store_true", help="replace the existing secrets")
if any(f.exists() for f in files) and not ap.parse_args().force:
    raise SystemExit("secrets.h already exists. Use --force to replace it, then flash all three boards again.")
ap.parse_args()

key = secrets.token_hex(32)
# no letters or digits that look alike, since this gets typed on a phone
password = "".join(secrets.choice("abcdefghjkmnpqrstuvwxyz23456789") for _ in range(14))

for f in files:
    text = f'#pragma once\n#define TG_KEY "{key}"\n'
    if f.parent.name == "base":
        text += f'#define AP_PASS "{password}"\n'
    f.unlink(missing_ok=True)
    fd = os.open(f, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, "w") as out:
        out.write(text)

print("Wrote gate/secrets.h and base/secrets.h. The wifi password is AP_PASS in base/secrets.h.")
print("Flash all three boards, they only talk to each other if the key matches.")
