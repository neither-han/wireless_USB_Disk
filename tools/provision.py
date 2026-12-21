"""Create a per-build seed or show a device's local recovery credentials to the operator."""

import argparse, hashlib, secrets, pathlib, re, sys

root = pathlib.Path(__file__).resolve().parents[1]
seed = root / ".local" / "seed"
p = argparse.ArgumentParser()
p.add_argument("--header", type=pathlib.Path)
p.add_argument("--id")
a = p.parse_args()
if a.header:
    seed.parent.mkdir(exist_ok=True)
    if not seed.exists():
        with seed.open("x") as f:
            f.write(secrets.token_hex(32))
    key = seed.read_text().strip()
    if not re.fullmatch("[0-9a-f]{64}", key):
        sys.exit("Invalid provisioning seed")
    text = '#define NH_SEED "' + key + '"\n'
    if not a.header.exists() or a.header.read_text() != text:
        a.header.write_text(text)
elif a.id and re.fullmatch("[a-fA-F0-9]{12}", a.id) and sys.stdout.isatty():
    key = seed.read_text().strip()
    for purpose, n in [("AP", 16), ("ADMIN", 24)]:
        print(purpose, a.id.upper() if purpose=="AP" else hashlib.sha256(f"{key}/{purpose}/{a.id.upper()}".encode()).hexdigest()[:n])
else:
    sys.exit(
        "Use --id <12 hexadecimal digits> in a local interactive terminal. Do not capture output."
    )
