"""Uses the search as an AI assistant would, with the official Python client of the Model Context Protocol.

    pip install mcp
    python tools/check_mcp.py PROGRAM

Makes a demo vault in a temporary folder and connects as two people, over HTTP and over standard input, in the current
version of the protocol and in the one before it. Exits with an error if anything differs from what it should be."""
import asyncio, os, re, socket, subprocess, sys, tempfile, time, urllib.request
from pathlib import Path
from mcp import StdioServerParameters
from mcp.client.client import Client
from mcp.client.streamable_http import streamable_http_client
import httpx2

QUESTION, HIDDEN = "Known holes in our systems that are not patched yet", "MD-SEC-044"  # Maya may read it, Sam may not


async def ask(target, mode, sees):
    async with Client(target, mode=mode) as c:
        assert [t.name for t in (await c.list_tools()).tools] == ["search_documents", "read_document"]
        found = await c.call_tool("search_documents", {"query": QUESTION, "limit": 10})
        assert not found.is_error, found
        ids = [r["id"] for r in found.structured_content["results"]]
        assert (HIDDEN in ids) == sees and len(ids) == 10, ids
        text = await c.call_tool("read_document", {"id": HIDDEN})
        none = await c.call_tool("read_document", {"id": "MD-SEC-999"})
        assert none.is_error and text.is_error != sees
        if sees: assert ids[0] == HIDDEN and found.structured_content["strong_match"] and "VULN-318" in text.structured_content["text"]
        else: assert text.content == none.content, "a hidden document must look like a missing one"
        wrong = await c.call_tool("search_documents", {"query": QUESTION, "limit": 0})
        assert wrong.is_error and "limit" in wrong.content[0].text
        return c.protocol_version


async def main():
    exe = str(Path(sys.argv[1]).resolve())
    base = Path(tempfile.mkdtemp(prefix="vaultsearch-mcp-"))
    vault = str(base / "vault")
    env = dict(os.environ, VAULTSEARCH_STATE_DIR=str(base / "state"), VAULTSEARCH_PASSPHRASE="demo-vault-not-for-real-data")
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    server = subprocess.Popen([exe, "demo", "--vault", vault, "--port", str(port)], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(600):
            try:
                urllib.request.urlopen(f"http://127.0.0.1:{port}/", timeout=2).close()
                break
            except OSError:
                assert server.poll() is None, "the server ended"
                time.sleep(0.5)
        for user, sees in (("maya.chen", True), ("sam.okafor", False)):
            out = subprocess.run([exe, "user", "token", user, "--days", "1", "--vault", vault], env=env, check=True, capture_output=True, text=True).stdout
            token = re.search(r"^vst_[0-9a-f]{64}$", out, re.M)[0]
            for mode in ("auto", "legacy"):
                async with httpx2.AsyncClient(headers={"Authorization": "Bearer " + token}, timeout=60) as http:
                    print(f"PASS {user} over HTTP, protocol", await ask(streamable_http_client(f"http://127.0.0.1:{port}/mcp", http_client=http), mode, sees))
                command = StdioServerParameters(command=exe, args=["mcp", "--as", user, "--vault", vault], env=env)
                print(f"PASS {user} over standard input, protocol", await ask(command, mode, sees))
            subprocess.run([exe, "user", "revoke", user, "--vault", vault], env=env, check=True, capture_output=True)
            request = urllib.request.Request(f"http://127.0.0.1:{port}/mcp", b"{}", {"Content-Type": "application/json", "Authorization": "Bearer " + token})
            try:
                urllib.request.urlopen(request, timeout=10)
                raise AssertionError("a revoked token still works")
            except urllib.error.HTTPError as e:
                assert e.code == 401, e.code
            print(f"PASS the token of {user} ended")
    finally:
        server.kill()


if __name__ == "__main__": asyncio.run(main())
