"""Exercise the personal Windows binary through its real loopback interface.
Never accepts an existing folder, vault, credential or remote URL.
"""
import hashlib
import http.client
import json
import os
from pathlib import Path
import secrets
import subprocess
import tempfile
from contextlib import contextmanager
from urllib.parse import urlsplit

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build-direct"
EXE = BUILD / "vaultsearch.exe"
QUESTION = "How long can former employees retain access?"

@contextmanager
def server(base, folder, env):
    child = subprocess.Popen([EXE, "personal", folder, "--threads", os.environ.get("VS_TEST_THREADS", "3")], cwd=base, env=env,
                             stdout=subprocess.PIPE, text=True)
    try:
        url = urlsplit(child.stdout.readline().strip())
        assert url.hostname == "127.0.0.1" and url.fragment.startswith("personal=")
        cookie = ""
        def request(path, body=None, expected=200):
            nonlocal cookie
            conn = http.client.HTTPConnection("127.0.0.1", url.port, timeout=60)
            headers = {"Cookie": cookie, "Content-Type": "application/json"}
            conn.request("GET" if body is None else "POST",path,
                         None if body is None else json.dumps(body), headers)
            response = conn.getresponse()
            data = response.read().decode()
            if response.getheader("Set-Cookie"):
                cookie = response.getheader("Set-Cookie").split(";")[0]
            conn.close()
            assert response.status == expected, (path,response.status,data[:200])
            return json.loads(data) if path.startswith("/api/") else data
        assert 'id="import-files"' in request("/")
        assert "checkSource" in request("/app.js")
        request("/api/library",{"action":"list"},401)
        start = {"code":url.fragment.split("=",1)[1]}
        request("/api/personal/start",start)
        assert request("/api/me")["user"] == "personal"
        request("/api/personal/start",start,401)
        yield request
    finally:
        if child.poll() is None: child.terminate()
        child.wait(timeout=10)

def gate(number):
    base = Path(tempfile.mkdtemp(dir=BUILD,prefix="gate-"))
    env = dict(os.environ, VAULTSEARCH_STATE_DIR=str(base/"state"),
               VAULTSEARCH_PASSPHRASE=secrets.token_urlsafe(32), TMP=str(base),TEMP=str(base))
    docs = base/"Fictional policies"
    docs.mkdir()
    source = docs/"Identity Lifecycle.txt"
    four = "Example Ridge • Section 4.2\nUpon separation, user credentials shall be disabled within four hours."
    eight = four.replace("four","eight")
    source.write_bytes(four.encode())
    backup=docs/"Continuity.txt"
    backup.write_text("Fictional café. Backup restoration exercises occur every 90 days.",encoding="utf8")
    (docs/"Travel.txt").write_text("Example Ridge. Submit travel receipts to accounting.",encoding="utf8")
    (docs/"bad.txt").write_bytes(b"\xff")
    (docs/"ignored.bin").write_text("Fictional placeholder",encoding="utf8")
    print(f"Run {number} · {base.name} · {QUESTION}")
    with server(base,docs,env) as req:
        def lib(action, name=source.name):
            return req("/api/library",{"action":action,"id":name})
        def results():
            return req("/api/search",{"query":QUESTION,"mode":"hybrid"})["results"]
        result = lib("import")
        states = {f["id"]: f["status"] for f in result["report"]}
        assert list(states.values()).count("added")==3 and len(result["items"])==3
        assert states["bad.txt"]=="failed" and states["ignored.bin"]=="unsupported"
        print("Setup PASS: 3 indexed, 1 failed, 1 unsupported. Anonymous and reused launch codes denied.")
        hits = results()
        assert hits
        print("1 PASS: hybrid query returned",len(hits),"results")
        rank = [r["id"] for r in hits].index(source.name)+1
        assert rank <= 3 and "four hours" in "".join(p["text"] for p in hits[rank-1]["snippet"])
        print("2 PASS: four hours at rank",rank)
        doc = req("/api/document",{"id":source.name})
        v = lib("verify")
        assert v["state"]=="matched" and v["original"]==four==doc["text"]
        assert v["relative"]==source.name and v["indexed"]
        assert v["digest"]==hashlib.blake2b(source.read_bytes(),digest_size=32).hexdigest()
        print("3 PASS: disk original, digest, path and indexed text match")
        source.write_bytes(eight.encode())
        assert source.read_text(encoding="utf8")==eight
        print("4 PASS: source changed to eight hours")
        v = lib("verify")
        assert v["state"]=="changed" and v["original"]==eight
        assert req("/api/document",{"id":source.name})["text"]==four
        print("5 PASS: changed detected, old indexed copy distinguished")
        assert lib("reindex")["report"][0]["status"]=="updated"
        assert lib("verify")["state"]=="matched"
        assert any(h["id"]==source.name and "eight hours" in "".join(p["text"] for p in h["snippet"]) for h in results())
        assert req("/api/document",{"id":source.name})["text"]==eight
        print("6 PASS: reindexed, eight hours searchable")
        moved=docs/"Moved.txt"
        backup.rename(moved)
        assert lib("verify",backup.name)["state"]=="missing"
        moved.rename(backup)
        assert len(lib("remove")["items"])==2
    with server(base,docs,env) as req:
        assert len(lib("list")["items"])==2
        assert not any(h["id"]==source.name for h in results())
        req("/api/document",{"id":source.name},404)
        assert source.read_bytes()==eight.encode()
    vault, = (base/"personal-vault").iterdir()
    audit=subprocess.check_output([EXE,"audit","show","--vault",vault],env=env,cwd=base,text=True)
    assert "library.remove" in audit and all(k not in audit for k in [QUESTION,source.name,backup.name,"four hours","eight hours"])
    print("7 PASS: removed, absent after restart, source intact. Missing-file and audit checks passed.")
if __name__=="__main__":
    for i in (1,2): gate(i)
