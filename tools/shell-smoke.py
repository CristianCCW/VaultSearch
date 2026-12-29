"""Interactive Windows test. Opens a new fictional TXT file and Explorer."""
import os
from pathlib import Path
import secrets
import tempfile

from gate import BUILD, server


def main():
    base = Path(tempfile.mkdtemp(dir=BUILD, prefix="shell-"))
    docs = base / "Fictional"
    source = docs / "North" / "Example Ridge.txt"
    source.parent.mkdir(parents=True)
    source.write_bytes(b"Fictional VaultSearch shell test. No real data.")
    env = dict(os.environ, VAULTSEARCH_STATE_DIR=str(base / "state"),
               VAULTSEARCH_PASSPHRASE=secrets.token_hex(24))
    with server(base, docs, env) as request:
        result = request("/api/library", {"action": "import"})
        assert len(result["items"]) == 1
        for action in ("reveal", "open"):
            print("Testing", action, flush=True)
            result = request("/api/library", {"action": action, "id": source.relative_to(docs).as_posix()})
            assert result["ok"]
            print("PASS Windows accepted", action, "for", source)


if __name__ == "__main__":
    main()
