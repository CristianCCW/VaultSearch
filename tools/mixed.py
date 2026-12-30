"""Generate a new fictional collection, then exercise the real personal HTTP API."""
from gate import BUILD, server
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED
import os, secrets, tempfile, sys, time

def pages(*texts):
    """A PDF with a page for each text."""
    first=[10+2*i for i in range(len(texts))]
    out='%PDF-1.4\n1 0 obj <</Type/Catalog /Pages 2 0 R>> endobj\n2 0 obj <</Type/Pages /Kids['+' '.join('%d 0 R'%n for n in first)+'] /Count %d /MediaBox [0 0 612 792] /Resources <</Font <</F1 5 0 R>>>> >> endobj\n'%len(texts)
    out+='5 0 obj <</Type/Font /Subtype/Type1 /BaseFont/Helvetica /Encoding/WinAnsiEncoding>> endobj\n'
    for n,text in zip(first,texts):
        draw='BT /F1 12 Tf 60 700 Td (%s) Tj ET'%text
        out+='%d 0 obj <</Type/Page /Parent 2 0 R /Contents %d 0 R>> endobj\n%d 0 obj <</Length %d>> stream\n%s\nendstream endobj\n'%(n,n+1,n+1,len(draw),draw)
    return (out+'trailer <</Root 1 0 R>>\n').encode()

def pdf(image=False, content=None):
    stream = b'q 80 0 0 80 60 600 cm /Scan Do Q' if image else b'BT /F1 12 Tf 60 700 Td (Quasar review every six months) Tj ET'
    if content is not None: stream=content
    objs = [b'<< /Type /Catalog /Pages 2 0 R >>',
            b'<< /Type /Pages /Kids [3 0 R] /Count 1 >>',
            b'<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> /XObject << /Scan 6 0 R >> >> /Contents 4 0 R >>',
            b'<< /Length %d >>\nstream\n'%len(stream)+stream+b'\nendstream',
            b'<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>',
            b'<< /Type /XObject /Subtype /Image /Width 2 /Height 2 /ColorSpace /DeviceGray /BitsPerComponent 8 /Length 4 >>\nstream\n\x00\xff\xff\x00\nendstream']
    data=b'%PDF-1.4\n'
    offsets=b'0000000000 65535 f \n'
    for i,obj in enumerate(objs,1):
        offsets+=b'%010d 00000 n \n'%len(data)
        data+=b'%d 0 obj\n'%i+obj+b'\nendobj\n'
    return data+b'xref\n0 7\n'+offsets+b'trailer\n<< /Root 1 0 R /Size 7 >>\nstartxref\n%d\n%%%%EOF\n'%len(data)

def word(path,text):
    from html import escape
    with ZipFile(path,'w',ZIP_DEFLATED) as z:
        z.writestr('[Content_Types].xml','<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/></Types>')
        z.writestr('_rels/.rels','<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/></Relationships>')
        z.writestr('word/document.xml','<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:body><w:p><w:r><w:t>'+escape(text)+'</w:t></w:r></w:p></w:body></w:document>')

def office(path,main,kind,parts,more=''):
    """A file of parts: (name, content type, xml). `main` is the part with references rId1, rId2... of `kind` to the others."""
    types='http://schemas.openxmlformats.org/officeDocument/2006/relationships/'
    head='<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
    rels='<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">%s</Relationships>'
    folder,name=main[0].rsplit('/',1)
    with ZipFile(path,'w',ZIP_DEFLATED) as z:
        z.writestr('[Content_Types].xml',head+'<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
            +''.join('<Override PartName="/%s" ContentType="application/vnd.openxmlformats-officedocument.%s+xml"/>'%(n,t) for n,t,_ in [main]+parts)+'</Types>')
        z.writestr('_rels/.rels',head+rels%('<Relationship Id="rId1" Type="%sofficeDocument" Target="%s"/>'%(types,main[0])))
        z.writestr(folder+'/_rels/'+name+'.rels',head+rels%''.join('<Relationship Id="rId%d" Type="%s%s" Target="%s"/>'%(i,types,kind,n[len(folder)+1:]) for i,(n,_,_) in enumerate(parts,1)))
        for n,_,xml in [main]+parts: z.writestr(n,head+xml)

def workbook(path,sheets):
    from html import escape
    ns='xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"'
    cell=lambda v:'<c><v>%s</v></c>'%v if isinstance(v,(int,float)) else '<c t="inlineStr"><is><t>%s</t></is></c>'%escape(v)
    office(path,('xl/workbook.xml','spreadsheetml.sheet.main','<workbook %s><sheets>%s</sheets></workbook>'%(ns,''.join('<sheet name="%s" sheetId="%d" r:id="rId%d"/>'%(escape(n),i,i) for i,n in enumerate(sheets,1)))),'worksheet',
        [('xl/worksheets/sheet%d.xml'%i,'spreadsheetml.worksheet','<worksheet %s><sheetData>%s</sheetData></worksheet>'%(ns,''.join('<row>'+''.join(map(cell,r))+'</row>' for r in rows))) for i,rows in enumerate(sheets.values(),1)])

def slides(path,*texts):
    """Enough for VaultSearch. PowerPoint would also want a design."""
    from html import escape
    ns='xmlns:p="http://schemas.openxmlformats.org/presentationml/2006/main" xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"'
    office(path,('ppt/presentation.xml','presentationml.presentation.main','<p:presentation %s><p:sldIdLst>%s</p:sldIdLst></p:presentation>'%(ns,''.join('<p:sldId id="%d" r:id="rId%d"/>'%(255+i,i) for i in range(1,len(texts)+1)))),'slide',
        [('ppt/slides/slide%d.xml'%i,'presentationml.slide','<p:sld %s><p:cSld><p:spTree><p:sp><p:txBody><a:p><a:r><a:t>%s</a:t></a:r></a:p></p:txBody></p:sp></p:spTree></p:cSld></p:sld>'%(ns,escape(t))) for i,t in enumerate(texts,1)])

def fixture(folder):
    folder.mkdir()
    def put(name, data):
        p=folder/name
        p.parent.mkdir(parents=True,exist_ok=True)
        p.write_bytes(data if isinstance(data,bytes) else data.encode())
    put('Access/Offboarding.md','# Identity lifecycle\nUpon separation, user credentials shall be disabled within four hours.')
    put('East/Policy.txt','Amber workshop. Badge rotation every Tuesday.')
    put('West/Policy.txt','Blue workshop. Badge rotation every Friday.')
    put('West/Archive/Quarterly.HTML','<html><body><p>Juniper evidence review every quarter.</p></body></html>')
    put('Evidence.pdf',pages('Example Ridge evidence binder','','Quasar review every six months'))
    put('Scanned.pdf',pdf(True))
    put('Damaged.pdf',b'fictional malformed data')
    put('Travel.ods','fictional placeholder')
    put('Logo.png',b'fictional placeholder')
    put('Empty.txt',' \n')
    put('Encoding.txt',b'\xff')
    put('Oversize.txt',b'x'*(16*1024*1024+1))
    word(folder/'Emergency.docx','Marigold recovery drill every October.')
    workbook(folder/'Suppliers.xlsx',{'Rooms':[['Room','Seats'],['Heron',8],['Osprey',12]],'Contracts':[['Supplier','Notice period','Owner'],['Clearwater','6 months','Joel Park'],['Tellmark','4 months','Mira Lund'],['Redfern','2 months','Ana Silva']]})
    slides(folder/'Briefing.pptx','Example Ridge briefing','Saffron rehearsal every spring')
    for i in range(12):
        put('Controls/'+['Audit','Backup','Café','Devices','Encryption','Finance','Guests','Hosting','Inventory','Keys','Logs','Media'][i]+'.txt',
            'Example Ridge. Fictional control record %d. Retain evidence for an annual review.'%(i//2))
    assert sum(p.is_file() for p in folder.rglob('*'))==27

def test():
    base=Path(tempfile.mkdtemp(dir=BUILD,prefix='mixed-'))
    print(base.name)
    folder=base/'Example Ridge'
    fixture(folder)
    env=dict(os.environ,VAULTSEARCH_STATE_DIR=str(base/'state'),VAULTSEARCH_PASSPHRASE=secrets.token_hex(24))
    with server(base,folder,env) as req:
        def lib(action,id='',code=200):
            return req('/api/library',dict(action=action,id=id),code)
        data=lib('import')
        rows={r['id']:r['state'] for r in data['report']}
        print(Counter(rows.values()))
        assert len(rows)==27 and len(data['items'])==20,rows
        assert rows['Scanned.pdf']=='no extractable text' and rows['Damaged.pdf']=='failed'
        assert rows['Oversize.txt']=='too large' and rows['Logo.png']=='unsupported'
        paged={'Evidence.pdf':(3,3,'Page 3'),'Briefing.pptx':(2,2,'Slide 2'),'Suppliers.xlsx':(2,2,'Sheet Contracts')}
        for name,term in [('Evidence.pdf','Quasar'),('Briefing.pptx','Saffron'),('Suppliers.xlsx','Redfern'),('Emergency.docx','Marigold'),('West/Archive/Quarterly.HTML','Juniper'),('East/Policy.txt','Amber'),('West/Policy.txt','Blue'),('Access/Offboarding.md','four hours')]:
            check=lib('verify',name)
            assert term in check['original'] and check['state']=='matched'
            assert check['original'].count('\f')==paged.get(name,[0])[0]
            assert term in req('/api/document',{'id':name})['text']
            hit=req('/api/search',{'query':term})['results']
            first,last,place=paged.get(name,(None,None,None))
            assert [(h.get('pages'),h.get('place')) for h in hit if h['id']==name]==[([first,last] if first else None,place)],hit
        found=req('/api/search',{'query':'What is the notice period for Clearwater?'})
        assert found['state']=='strong' and found['answer']=='6 months',found
        print('PASS mixed extraction, duplicate names, 27 outcomes, page, slide and sheet of a result, a value from the right row')
        before=lib('list')['items']
        (folder/'East/Policy.txt').write_bytes(b'Updated policy.')
        (folder/'West/Policy.txt').rename(base/'Moved.txt')
        (folder/'New.txt').write_bytes(b'Temporary.')
        for bad in ['East/Policy.txt','West/Policy.txt','../Moved.txt','Logo.png','C:/outside.txt']:
            for action in ('open','reveal'): lib(action,bad,409)
        preview=lib('preview')
        changes={r['id']:r['change'] for r in preview['report']}
        assert [changes[x] for x in ['East/Policy.txt','West/Policy.txt','New.txt','Evidence.pdf']]==['changed','missing','new','unchanged']
        (folder/'New.txt').write_bytes(b'Revised.')
        assert 'stopped' in lib('apply',preview['preview'])
        assert lib('list')['items']==before
        token=lib('preview')['preview']
        folder.rename(base/'offline')
        assert 'stopped' in lib('apply',token)
        assert lib('list')['items']==before
        (base/'offline').rename(folder)
        applied=lib('apply',token)
        assert len(applied['items'])==21 and lib('verify','West/Policy.txt')['state']=='missing'
        assert req('/api/document',{'id':'East/Policy.txt'})['text']=='Updated policy.'
        print('PASS shell guard, read-only preview, stale rejection, disconnect, confirmed refresh and missing retention')
        for i in range(80):
            (folder/f'Batch{i}.txt').write_bytes(b'fictional exercise for import cancellation. '*200)
        with ThreadPoolExecutor(1) as pool:
            job=pool.submit(lib,'import')
            while not job.done():
                p=lib('progress')
                if p['phase']=='Reading' and p['done']>0:
                    assert lib('cancel')['cancel']
                    break
                time.sleep(.005)
            assert 'Cancelled' in job.result()['stopped']
        assert lib('list')['items']==applied['items']
    with server(base,folder,env) as req:
        assert lib('list')['items']==applied['items']
    print('PASS progress and cancellation with identical index records after restart')

if __name__=='__main__':
    if len(sys.argv)==1: test()
    else:
        dest=Path(sys.argv[1]).resolve()
        assert BUILD in dest.parents and not dest.exists()
        fixture(dest)
