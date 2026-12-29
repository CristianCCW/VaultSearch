"""Separate development library. Never reads the frozen test corpus."""
import gate, os, secrets, tempfile, sys
from pathlib import Path

docs = {
    'Exit.txt':'Upon separation, user credentials shall be disabled within four hours.',
    'Invoices.txt':'Retain invoices for seven years to support tax calculations.',
    'Forest.txt':'Volunteers retain field notes about the forest canopy.',
    'Plan.txt':'The former cafeteria building will become a conference center.',
    'Archive.txt':'Store signed invoices in the locked filing cabinet.',
    'Marina.txt':'All boats must be inspected before launch.',
    'Remote.txt':'Access to the mountain trail is restricted during storms.',
}
questions = [
    ('How long can former employees retain access?', 'Exit.txt'),
    ('How long should we retain invoices?', 'Invoices.txt'),
    ('Where are signed invoices stored?', 'Archive.txt'),
    ('When must boats be inspected?', 'Marina.txt'),
    ('Which employees retain a parking permit?', None),
    ('What is the annual price of fuel?', None),
]
if sys.argv[1]=='before': gate.EXE=gate.BUILD/'before-personal.exe'
base=Path(tempfile.mkdtemp(dir=gate.BUILD,prefix='dev-'))
folder=base/'Dev'
folder.mkdir()
for f,t in docs.items(): (folder/f).write_bytes(t.encode())
env=dict(os.environ,VAULTSEARCH_STATE_DIR=str(base/'state'),VAULTSEARCH_PASSPHRASE=secrets.token_hex(24))
with gate.server(base,folder,env) as req:
    assert len(req('/api/library',{'action':'import'})['items'])==len(docs)
    for q,target in questions:
        r=req('/api/search',{'query':q,'mode':'hybrid'})
        print(q,target,r['weak'],[(h['id'],round(h['semantic'],3),round(h['coverage'],3),round(h['score'],3)) for h in r['results']])
