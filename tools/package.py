"""python tools/package.py [program]: collects the Windows desktop package in build-direct/dist. Publishes nothing."""
import getpass, hashlib, re, shutil, subprocess, sys
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED
from gate import BUILD, ROOT
from mixed import pdf, word, workbook

version = re.search(r"project\(VaultSearch VERSION ([\d.]+)", (ROOT / "CMakeLists.txt").read_text())[1]
name = f"VaultSearch-Desktop-{version}-Windows-x64"
dist = BUILD / "dist"
out = dist / name
if out.exists(): shutil.rmtree(out)
out.mkdir(parents=True)
exe = out / "VaultSearch Desktop.exe"
if len(sys.argv) > 1: shutil.copy2(sys.argv[1], exe)
else:
    shutil.copy2(BUILD / exe.name, exe)
    subprocess.run(["strip", str(exe)], check=True)
shutil.copy2(ROOT / "LICENSE", out)
shutil.copy2(ROOT / "packaging/Read me first.txt", out)
shutil.copytree(ROOT / "licenses", out / "licenses")
shutil.copytree(ROOT / "models", out / "models")
for part in ("httplib", "json", "monocypher"):
    (out / "third_party" / part).mkdir(parents=True)
    for f in (ROOT / "third_party" / part).glob("LICEN*"): shutil.copy2(f, out / "third_party" / part)

# Invented client files, so that a first try needs no private documents.
ex = out / "Example files"
def put(path, text):
    p = ex / path; p.parent.mkdir(parents=True, exist_ok=True)
    if p.suffix == ".docx": word(p, text)
    elif p.suffix == ".pdf":
        import textwrap
        p.write_bytes(pdf(content=("BT /F1 11 Tf 50 740 Td 16 TL " + " ".join(f"({l}) Tj T*" for l in textwrap.wrap(text, 75)) + " ET").encode("ascii")))
    else: p.write_text(text, encoding="utf8")
put("Policies/Leavers.md", "# Leavers\n\nUpon separation, user credentials shall be disabled within four hours. The line manager returns badges and laptops to the service desk on the last working day.")
put("Policies/Visitors v1.docx", "Visitor parking costs $10 per day. Visitors sign the register at the east gate. Badges are returned on leaving. Escorts stay with their guests at all times.")
put("Policies/Visitors v2.docx", "Visitor parking costs $12 per day. Visitors sign the register at the east gate. Badges are returned on leaving. Escorts stay with their guests at all times.")
put("Policies/Travel.txt", "Staff obtain written authorization from the security director before carrying a company laptop across a national border. Use a clean loan unit where possible.")
put("Evidence/Restore test.pdf", "Restore exercise EV-0412. On March 3, 2026 the finance archive was recovered to a clean server. Three records were opened and compared with the paper inventory. No differences were found.")
put("Evidence/Access review.html", "<html><body><h1>Access review EV-0398</h1><p>Entitlements of the warehouse team were compared with their duties in January. Two unused administrator accounts were closed.</p></body></html>")
workbook(ex / "Evidence/Suppliers.xlsx", {"Contracts": [["Supplier", "Service", "Yearly cost", "Notice period", "Owner"],
    ["Halden Office", "Furniture rental", 48000, "3 months", "Mira Lund"], ["Clearwater", "Window cleaning", 12500, "6 weeks", "Joel Park"],
    ["Redfern Security", "Night guards", 86000, "6 months", "Ana Silva"], ["Tellmark", "Phone lines", 9400, "1 month", "Mira Lund"]]})
put("Notes/Kickoff.txt", "Kickoff call. The client wants evidence collected by the end of the quarter. Ask who approves exceptions for personal phones.")

# Nothing of the person who built it may travel along.
user = getpass.getuser().lower()
traces = [f"users{slash}{user}" for slash in "\\/"] + ["vaultsearch-desktop-slice"]
for f in out.rglob("*"):
    if f.is_file():
        data = f.read_bytes().lower()
        for t in traces: assert t.encode() not in data and t.encode("utf-16-le") not in data, (f, t)
# It has to start on a clean PC: no DLL beyond those of Windows.
needs = [n for n in (b"vcruntime", b"msvcp", b"libgcc", b"libstdc++", b"winpthread") if re.search(re.escape(n) + rb"[\w.+-]*\.dll", exe.read_bytes().lower())]
assert not needs, needs
archive = dist / (name + ".zip")
with ZipFile(archive, "w", ZIP_DEFLATED, compresslevel=9) as z:
    for f in sorted(out.rglob("*")):
        if f.is_file(): z.write(f, f"{name}/{f.relative_to(out).as_posix()}")
digest = hashlib.sha256(archive.read_bytes()).hexdigest()
(dist / "SHA256SUMS.txt").write_text(f"{digest}  {archive.name}\n", newline="\n")
print(archive.name, round(archive.stat().st_size / 2**20, 1), "MB", digest)
