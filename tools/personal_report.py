"""Render metric tables and failure ledger from saved, unrounded observations."""
import json
from statistics import mean
from gate import ROOT

def render(data):
    lines=[]
    add=lines.append
    modes={'hybrid':'Hybrid','semantic':'Meaning','keyword':'Keywords','all':'All words'}
    for d in data:
        add('## '+d['version'].title()+' filtering\n')
        add(f"One shared import of 40 files took {d['import_ms']:.1f} ms. The separate all-words token index took {d['prep_ms']:.2f} ms from extracted bodies. Failed imports: {len(d['failed'])}.\n")
        add('| Category | Mode | Top 1 | Top 3 | MRR@10 | Empty | Weak hits | Unflagged hits | Mean ms |')
        add('|---|---|---:|---:|---:|---:|---:|---:|---:|')
        for cat in ['answerable','identifier','paraphrase','terminology','fact','absent','all 40']:
            rows=[r for r in d['rows'] if cat=='all 40' or r['category']==cat or cat=='answerable' and r['source']!='-']
            n=len(rows)
            for mode,label in modes.items():
                trials=[r[mode] for r in rows]
                ranks=[t['rank'] for t in trials]
                empty=sum(not t['ids'] for t in trials)
                weak=sum(bool(t['ids']) and t['weak'] for t in trials)
                acc='— | — | —' if cat in ('absent','all 40') else f"{ranks.count(1)}/{n} | {sum(0<r<=3 for r in ranks)}/{n} | {mean(1/r if r else 0 for r in ranks):.4f}"
                add(f"| {cat} | {label} | {acc} | {empty} | {weak} | {n-empty-weak} | {mean(t['ms'] for t in trials):.3f} |")
        add('')
    add('## Failure ledger\n')
    add('Numbers follow the [frozen key](personal-key.tsv). Every non-first positive, weak positive and nonempty negative appears below. A cell shows the rank of the accepted source and the first returned path. Miss means outside the first ten. Empty means no documents. A dash means a correct first result without warning or a correct empty negative. W marks a weak warning. Where a result changed, the left side is before and the right side is after.\n')
    add('| # | Question | Hybrid | Meaning | Keywords | All words |')
    add('|---:|---|---|---|---|---|')
    def failure(r,m):
        t=r[m]
        if not t['ids']: return '—' if r['source']=='-' else 'empty'
        if t['rank']==1 and not t['weak']: return '—'
        rank='false hit' if r['source']=='-' else str(t['rank'] or 'miss')
        return rank+(' W' if t['weak'] else '')+' '+t['ids'][0]
    for a,b in zip(*[d['rows'] for d in data],strict=True):
        assert a['question']==b['question']
        cells=[]
        for m in modes:
            x,y=failure(a,m),failure(b,m)
            cells.append(x if x==y else x+' → '+y)
        if set(cells)!={'—'}:
            add('| '+str(a['number'])+' | '+a['question']+' | '+' | '.join(cells)+' |')
    return '\n'.join(lines)+'\n'

if __name__=='__main__':
    folder=ROOT/'docs'
    page=folder/'personal-benchmark.md'
    header=page.read_text(encoding='utf8').split('## Before filtering')[0].rstrip()
    data=json.loads((folder/'personal-results.json').read_text(encoding='utf8'))
    page.write_bytes((header+'\n\n'+render(data)).encode())
