"""Export ordinary files from the local NIST snapshot and invented procedures."""
import json
import textwrap
from html import escape
from mixed import pdf, word
from gate import ROOT

CONTROLS = "AC-7 AC-11 AC-17 AU-8 AU-9 CP-9 CP-10 IA-5 IR-4 IR-6 MA-2 MP-6 PE-8 PE-13 PS-4 RA-5 SC-8 SC-28 SI-2 SI-3".split()
OPS = {
"Continuity.docx": "BR-417 Cold site transfer. If the primary hall is declared uninhabitable, the duty lead dispatches two technicians to the reserve site. Bring the sealed network diagrams. Record arrival with facilities before powering on any equipment.",
"Partners.html": "VC-82 Supplier attestations. Procurement must obtain a signed statement of compliance at renewal. Reject undated forms and refer conflicting statements to counsel. Store the signed original with the contract.",
"Custody.md": "KS-305 Master keys. Dual custody applies whenever the safe is opened. One custodian reads the serial number aloud while the other compares it with the register. Both initial the entry before leaving.",
"Travel.md": "International assignments. Obtain written authorization from the security director before carrying a company laptop across a national border. Use a clean loan unit where possible. Return the device to support for inspection upon arrival home.",
"Reception.pdf": "Front desk instructions. For a package left without an owner, clear the lobby and contact building security. Do not move the item. Note the discovery time and wait outside the marked area.",
"Recovery.docx": "Archive restoration test. Mount the recovered volume read only. Open three randomly selected records and compare the contents with the paper inventory. A directory listing alone does not constitute a pass.",
"Mobility.html": "Internal moves. On reassignment to another business unit, Identity Operations reviews entitlements against the new duties. Remove obsolete grants before issuing any additional privileges.",
"Mail.pdf": "Suspicious correspondence. Send suspected fraudulent messages requesting passwords to the abuse queue as attachments. Preserve the original headers. Do not follow links or reply to the sender.",
"Endpoints.txt": "Personally owned devices are prohibited on the corporate wireless network. Only the Workplace Risk Council may authorize a waiver. Each approval must identify one device and a date of expiry.",
"Factors.md": "Missing second factor. If the hardware fob cannot be located, suspend the authenticator and call the service desk. Retrieve a replacement in person with photo identification.",
"Automation.docx": "Nonhuman accounts. Copperwheel renews service account passwords on a rolling schedule. Jobs must fetch the current secret at startup. Never embed a password in an unattended script.",
"Video.pdf": "Loading dock surveillance. Retain camera footage for 21 days. A written hold from counsel suspends automatic deletion for the named recording. Restrict playback to loss prevention personnel.",
"Equipment.txt": "Presentation equipment checkout. Bring each borrowed projector back by noon the next business day. Coil the power cord separately and ask the attendant to close the loan ticket.",
"Dining.html": "Cafeteria payments. Five consecutive incorrect PIN attempts freeze the card. The cashier may take cash but cannot unlock an account. Bring photo identification to the cashier supervisor.",
"Stores.md": "Emergency radio supplies. Spare batteries are in room B14 beside the dispatch counter. Inspect each pack for leakage before field use. Charge depleted packs on the blue shelf.",
"Licenses.pdf": "Software asset review. Reconcile the license register against installed applications every six weeks. Send a variance list to procurement and attach purchase receipts to disputed entries.",
"Records.txt": "Retain original expense receipts until the end of the fiscal year. Accounting will arrange shredding after the external examination closes. Never discard an item under a legal hold.",
"Facilities.html": "During the monthly emergency exercise, inspect lighting in the loading dock and stairwells. Report damaged fixtures to maintenance. Keep all exit doors clear.",
"Warehouse.docx": "Stockroom opening procedure. Inspect the perimeter for signs of water intrusion and photograph damaged cartons before handling them. Forward repair requests to the shift coordinator.",
"Guest.txt": "A sponsor must meet each visitor at reception and return the temporary badge at departure. Guests cannot borrow office equipment or enter the archive room without an escort."
}

def create(root):
    (root/'NIST').mkdir(parents=True)
    (root/'Ops').mkdir()
    texts = {}
    for line in (ROOT/'data/nist/nist.jsonl').read_text(encoding='utf8').splitlines():
        doc=json.loads(line)
        code=doc['id'].split(':')[-1]
        if code in CONTROLS:
            content=doc['title']+'\n\n'+doc['text']
            name='NIST/'+code+'.txt'
            (root/name).write_bytes(content.encode())
            texts[name]=content
    assert len(texts)==len(OPS)==20
    for filename,body in OPS.items():
        path=root/'Ops'/filename
        name='Ops/'+filename
        texts[name]=body
        title,rest=body.split('. ',1)
        if path.suffix=='.pdf':
            lines=textwrap.wrap(body,75)
            stream='BT /F1 11 Tf 50 740 Td 16 TL '+' '.join('('+s+') Tj T*' for s in lines)+' ET'
            path.write_bytes(pdf(content=stream.encode('ascii')))
        elif path.suffix=='.docx':
            word(path,body)
        elif path.suffix=='.html':
            path.write_bytes(('<!doctype html><html><body><h1>'+escape(title)+'.</h1><p>'+escape(rest)+'</p></body></html>').encode())
        elif path.suffix=='.md':
            path.write_bytes(('# '+title+'.\n\n'+rest).encode())
        else:
            path.write_bytes(body.encode())
    return texts
