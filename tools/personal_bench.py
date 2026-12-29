"""One scored pass on an independent fresh library. See docs/personal-protocol.md."""
import csv
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import sys
import tempfile
from time import perf_counter
import gate
from personal_corpus import create

MODES=['hybrid','semantic','keyword','all']
KEY=gate.ROOT/'docs/personal-key.tsv'
def tokens(s):
    return set(re.findall(r'\w+',s.casefold()))

def run(version):
    assert version in ('before','after')
    if version=='before':
        gate.EXE=gate.BUILD/'before-personal.exe'
    base=Path(tempfile.mkdtemp(dir=gate.BUILD,prefix='bench-'+version+'-'))
    print(base.name,flush=True)
    folder=base/'Library'
    originals=create(folder)
    questions=list(csv.DictReader(KEY.read_text(encoding='utf-8-sig').splitlines(),delimiter='\t'))
    assert len(questions)==40 and all(q['source']=='-' or q['source'] in originals for q in questions)
    env=dict(os.environ,VAULTSEARCH_STATE_DIR=str(base/'state'),VAULTSEARCH_PASSPHRASE=secrets.token_hex(24))
    stats={'version':version,'exe':hashlib.sha256(gate.EXE.read_bytes()).hexdigest(),
           'key':hashlib.sha256(KEY.read_bytes()).hexdigest(),'rows':[]}
    with gate.server(base,folder,env) as req:
        start=perf_counter()
        imported=req('/api/library',{'action':'import'})
        stats['import_ms']=(perf_counter()-start)*1000
        stats['failed']=[r for r in imported['report'] if r['state']!='indexed']
        docs={}
        for item in imported['items']:
            name=item['relative']
            doc=req('/api/document',{'id':name})
            assert not doc['summary']
            assert re.sub(r'\s+','',doc['text']).removeprefix('#')==re.sub(r'\s+','',originals[name]),name
            docs[name]=doc['text']
        print('Verified',len(docs),'extracted bodies, failures',stats['failed'],flush=True)
        start=perf_counter()
        index={name:tokens(name+' '+docs[name]) for name in sorted(docs)}
        stats['prep_ms']=(perf_counter()-start)*1000
        for i,q in enumerate(questions):
            row=dict(q,number=i+1)
            k=i%4
            for mode in MODES[k:]+MODES[:k]:
                start=perf_counter()
                if mode=='all':
                    words=tokens(q['question'])
                    ids=[name for name,t in index.items() if words<=t][:10]
                    weak=False
                else:
                    resp=req('/api/search',{'query':q['question'],'mode':mode,'limit':10})
                    ids=[h['id'] for h in resp['results']]
                    weak=resp['weak']
                ms=(perf_counter()-start)*1000
                row[mode]=dict(ids=ids,weak=weak,ms=ms,rank=ids.index(q['source'])+1 if q['source'] in ids else 0)
            stats['rows'].append(row)
        dest=gate.BUILD/('personal-'+version+'.json')
        dest.write_text(json.dumps(stats,indent=2),encoding='utf8')
        print(dest,flush=True)

if __name__=='__main__':
    run(sys.argv[1])
