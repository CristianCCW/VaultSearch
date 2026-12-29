"""Development questions for the evidence check. Separate from every frozen test. Prints disagreements."""
import gate, os, secrets, tempfile
from pathlib import Path
DOCS = {
 'Greenhouse.txt': 'The Tamar greenhouse is watered by Rosewell Growers each morning. Ventilation opens at 24 degrees. Report cracked panes to the grounds team.',
 'Pool.md': '# Pool rules\nThe Kestrel pool closes for repainting on 2 March 2027. Lane hire is 18 euros. Children swim with an adult.',
 'Projector.txt': 'Borrow the Larkspur projector for up to three days. Martin Keller holds the key to the cupboard.',
 'Van.html': '<h2>Van hire</h2><p>Dunmore Motors supplies the Heron van. Collect it before seven in the morning and refuel it on return.</p>',
 'Choir.txt': 'The Linden choir rehearses every Thursday. There are 26 singers. Ask Paula Reyes about solos.',
 'Exit.txt': 'Upon separation, user credentials shall be disabled within four hours.',
 'Invoices.txt': 'Retain invoices for seven years to support tax calculations.',
 'Kitchen.txt': 'Clean the coffee machine nightly. The Aldgate kitchen seats a dozen people. Break glass costs $15 to replace.',
 'Boats.txt': 'All boats must be inspected before launch. The harbourmaster signs the log.',
 'Printers.txt': 'Marlow printer toner is ordered by the facilities team when the light turns amber.',
 'Parking.txt': 'Marlow parking costs $60 a month. Apply through the front desk.',
 'Remote.txt': 'Staff may work remotely with written approval from their manager. Equipment must be encrypted.',
}
YES = [('Which company waters the Tamar greenhouse?','Greenhouse.txt'),('When does the Kestrel pool close?','Pool.md'),('How much is lane hire?','Pool.md'),
 ('How long can I keep the Larkspur projector?','Projector.txt'),('Who has the key to the projector cupboard?','Projector.txt'),('Which vendor supplies the Heron van?','Van.html'),
 ('When do I collect the van?','Van.html'),('When does the Linden choir rehearse?','Choir.txt'),('How many singers are in the choir?','Choir.txt'),
 ('How long can former employees retain access?','Exit.txt'),('How long should we retain invoices?','Invoices.txt'),('How often is the coffee machine cleaned?','Kitchen.txt'),
 ('How many people fit in the Aldgate kitchen?','Kitchen.txt'),('When must boats be inspected?','Boats.txt'),('Who signs the boat log?','Boats.txt'),
 ('Who orders toner for the Marlow printer?','Printers.txt'),('How much does Marlow parking cost?','Parking.txt'),('Who approves remote work?','Remote.txt'),('Do laptops at home need encryption?','Remote.txt')]
NO = ['How much does the Tamar greenhouse cost to heat?','When was the Tamar greenhouse built?','Who runs the Kestrel pool?','Which vendor repaints the Kestrel pool?',
 'How much is a replacement bulb for the Larkspur projector?','Which company made the Larkspur projector?','How many seats does the Heron van have?','What is the daily price of the Heron van?',
 'How much does the Linden choir charge?','Which vendor services the coffee machine?','How many boats do we own?','How much does a boat inspection cost?',
 'How much does Marlow printer toner cost?','Which vendor supplies Marlow printer toner?','Who manages Marlow parking?','How many Marlow parking spaces are there?','How many days a week can staff work remotely?']
if __name__ == '__main__':
    base = Path(tempfile.mkdtemp(dir=gate.BUILD, prefix='dev-')); folder = base/'Dev'; folder.mkdir()
    for f, t in DOCS.items(): (folder/f).write_bytes(t.encode())
    env = dict(os.environ, VAULTSEARCH_STATE_DIR=str(base/'state'), VAULTSEARCH_PASSPHRASE=secrets.token_hex(24))
    with gate.server(base, folder, env) as req:
        assert len(req('/api/library', {'action': 'import'})['items']) == len(DOCS)
        good = bad = 0
        for q, want in YES + [(q, None) for q in NO]:
            r = req('/api/search', {'query': q, 'mode': 'hybrid'}); top = r['results'][0]['id'] if r['results'] else None
            ok = (r['state'] == 'strong' and top == want) if want else r['state'] != 'strong'
            good += ok
            if not ok: print('answerable  ' if want else 'unanswerable', q, '|', r['state'], top, r['reason'])
        print(good, 'of', len(YES) + len(NO), 'as intended')
