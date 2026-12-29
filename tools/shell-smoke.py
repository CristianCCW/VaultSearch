"""Interactive Windows test. Opens a new fictional TXT file and Explorer."""
from gate import server, BUILD
import tempfile, os, secrets
from pathlib import Path
base=Path(tempfile.mkdtemp(dir=BUILD,prefix='shell-'))
docs=base/'Fictional'
folder=docs/'North'
folder.mkdir(parents=True)
(folder/'Example Ridge.txt').write_bytes(b'Fictional VaultSearch shell test. No real data.')
env=dict(os.environ,VAULTSEARCH_STATE_DIR=str(base/'state'),VAULTSEARCH_PASSPHRASE=secrets.token_hex(24))
with server(base,docs,env) as req:
    assert len(req('/api/library',{'action':'import'})['items'])==1
    for action in ['reveal','open']:
        print('Testing',action,flush=True)
        assert req('/api/library',{'action':action,'id':'North/Example Ridge.txt'})['ok']
        print('PASS Windows accepted',action,'for',folder/'Example Ridge.txt')

