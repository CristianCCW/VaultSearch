"""Smoke test the unmodified application with a fresh local vault; creates no users."""
from pathlib import Path
import os, secrets, subprocess as sp, tempfile
build=Path('build-direct').resolve()
run=Path(tempfile.mkdtemp(dir=build,prefix='baseline-'))
docs=run/'fiction'
docs.mkdir()
(docs/'iris.txt').write_text('Fictional inventory: indigo comet IRIS-702.',encoding='utf8')
(docs/'ember.md').write_text('# Fictional archive\nCopper lighthouse EMBER-843.',encoding='utf8')
env=dict(os.environ,VAULTSEARCH_PASSPHRASE=secrets.token_urlsafe(30),
         VAULTSEARCH_STATE_DIR=str(run/'state'),TMP=str(run),TEMP=str(run))
def cli(*args):
    cmd=[str(build/'vaultsearch.exe'),*args,'--vault',str(run/'library')]
    print(sp.list2cmdline(cmd),flush=True)
    out=sp.check_output(cmd,env=env,text=True)
    print(out.strip())
    return out
cli('init')
assert '2 added' in cli('import',str(docs),'--level','PUBLIC','--roles','*')
assert '2 documents' in cli('stats')
assert '2 unchanged' in cli('import',str(docs),'--level','PUBLIC','--roles','*')
sp.run([str(build/'readback.exe'),str(run/'library')],env=env,check=True)
