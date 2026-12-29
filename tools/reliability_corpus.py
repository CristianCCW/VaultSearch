"""300 invented, untidy files for docs/reliability-protocol.md. Deterministic. No real people or companies."""
import json
import random
import re
import textwrap
from html import escape
from mixed import pdf, word
from gate import ROOT

# Case NN/Notes.txt. Both accepted facts are here and nowhere else. The unanswered question stays unanswered.
CASES = [
 "Bags for the Orchid bins have to be sealed and on the dock 12 days before the truck comes. Nina Hale gives the go-ahead for Orchid shredding before anything is destroyed. Keep the seal numbers with the ticket.",
 "The panels on the Delta side are put up by Birch Ironworks. Walk the Delta fencing with them on April 12, 2028 and photograph any gaps wider than a hand.",
 "We paid an $850 deposit on the Harbor lighting, refundable when the poles come down. Questions go to Otis Pine, who looks after Harbor lighting day to day.",
 "Summit badges stop working on May 19, 2029. Reception may hold 14 spare Summit badges and must log each one that leaves the drawer.",
 "Sage Kitchens brings the food for Willow events. If a Willow catering order is late or wrong, tell Ivy Reed the same day so it can be credited.",
 "Opal calibration comes round every 8 weeks. Each Opal visit is billed at $430. Leave the bench clear and the covers off.",
 "Plain Transit runs the Cedar shuttle. A $32 surcharge applies to Cedar transport booked for late evening. Wait at the side gate.",
 "The Falcon nursery opens its doors again on June 8, 2028. Jake Moss arranges staffing and deliveries for the Falcon nursery until then.",
 "A Beacon radio kit holds 6 handsets, a charger and a spare clip. Beacon radios come from Amber Signals. Check the batteries before signing.",
 "River permits are $75 each. They become valid on March 1, 2030 and not a day sooner. Display the River permit on the windscreen.",
 "Fill 9 vials at the Lagoon outlet and keep them cold. May Chen goes through the Lagoon sampling results before anyone else sees them.",
 "Kite Storage looks after the Polar lockers. Every Polar locker changes over on July 22, 2029. Empty yours the evening before.",
 "Canvas training runs on August 3, 2028 in the long room. Tuition for Canvas training is $260, charged to your own department.",
 "Leo Lake audits Topaz payroll and pulls 3 cycles at random each time. Leave the Topaz payroll folders unlocked for the visit.",
 "Putting up the Nimbus antennas comes to $940 with the brackets. Oak Wireless ships the Nimbus hardware in two crates.",
 "Allow 7 hours to bring the Jasper servers back from cold. Tara Bloom runs the Jasper recovery call and decides when to stop.",
 "Blue Slate fixes leaks in the Mica roofing. The next look at the Mica roof is September 15, 2028, weather permitting.",
 "A $560 retainer holds our Lantern translation slot. Sam Lark reads every Lantern translation before it leaves the building.",
 "The Raven generator test is booked for October 9, 2029. Run 4 Raven generators together and never more, or the breaker trips.",
 "West Loop empties the Maple recycling containers. Eva Banks is in charge of Maple recycling and keeps the key to the cage.",
]
SUBJECTS = ["Orchid shredding","Delta fencing","Harbor lighting","Summit badges","Willow catering","Opal calibration",
 "Cedar transport","Falcon nursery","Beacon radios","River permits","Lagoon sampling","Polar lockers","Canvas training",
 "Topaz payroll","Nimbus antennas","Jasper servers","Mica roofing","Lantern translation","Raven generators","Maple recycling"]
OTHER = "Granite Velvet Copper Saffron Juniper Cobalt Hazel Indigo Walnut Pebble".split()
THINGS = ["parking","storage","printing","cleaning","insurance","signage","furniture","archive","laundry","heating"]
PEOPLE = ["Rosa Finch","Colin Marsh","Priya Dell","Hugo Stone","Anna Birk","Felix Ward","Greta Holm","Omar Vale"]
FIRMS = ["Northgate Supplies","Fern & Co","Redwing Services","Tallow Brothers","Quayside Works","Summerlin Group"]
DATES = ["January 14, 2027","February 2, 2031","November 23, 2027","December 5, 2030","April 27, 2031","June 30, 2027"]
SPANS = ["11 days","16 days","5 weeks","10 weeks","20 hours","18 months"]
COSTS = ["$45","$120","$310","$615","$1,150","$88"]
COUNTS = ["17","22","35","41","52","64"]
FACTS = [
 lambda s,r: f"{r.choice(PEOPLE)} signs off on {s}.",
 lambda s,r: f"{s.capitalize()} costs {r.choice(COSTS)} per unit.",
 lambda s,r: f"The next {s} date is {r.choice(DATES)}.",
 lambda s,r: f"{r.choice(FIRMS)} is the vendor for {s}.",
 lambda s,r: f"There are {r.choice(COUNTS)} items covered by {s}.",
 lambda s,r: f"Give {r.choice(SPANS)} of notice about {s}.",
]
FILLER = ["Keep the area tidy.","Note anything unusual in the shift log.","Nobody may prop the door open.","Use the shared calendar.",
 "Ask if you are unsure.","The old form is no longer used.","Label every box on two sides.","Return borrowed tools at the end of the day.",
 "Photographs help when there is a dispute.","This page was moved from the previous intranet.","Do not write on the envelopes.",
 "Lights switch off by themselves in the evening.","Deliveries go to the side entrance.","Copies are kept in the blue cabinet."]
PROCEDURES = ["Visitor parking","Key loans","Mail room hours","Laptop returns","Expense claims","Guest wireless","Fire drills","Desk moves",
 "Courier bookings","Water testing","Lift inspections","First aid boxes","Meeting rooms","Window cleaning","Plant watering","Bicycle sheds",
 "Lost property","Alarm codes","Paper orders","Holiday cover"]
VAGUE = ["scan{:04d}","New Document ({})","notes {}","untitled {}","DOC_{:05d}","misc-{}","Copy of file {}","temp {}"]
KINDS = [".txt",".md",".html",".docx",".pdf"]

def save(path, title, body, r):
    path.parent.mkdir(parents=True, exist_ok=True)
    kind = path.suffix
    if kind == ".pdf":
        lines = [l for part in (title + "\n" + body).split("\n") for l in (textwrap.wrap(part, 75) or [""])]
        path.write_bytes(pdf(content=("BT /F1 9 Tf 40 760 Td 11 TL " + " ".join("(" + l + ") Tj T*" for l in lines) + " ET").encode("ascii")))
    elif kind == ".docx":
        word(path, title + ". " + body.replace("\n", " "))
    elif kind == ".html":
        path.write_bytes(("<html><head><title>x</title></head><body><h2>" + escape(title) + "</h2>" +
            "".join("<p>" + escape(p) + "</p>" for p in body.split("\n") if p.strip()) + "</body></html>").encode())
    elif kind == ".md":
        path.write_bytes(("#" * r.randint(1, 4) + " " + title + "\n\n" + body).encode())
    else:
        text = r.choice([title.upper(), title, title + "\n" + "=" * len(title)]) + r.choice(["\n", "\r\n\r\n", "\n\n\n"]) + body
        path.write_bytes(text.encode())

def create(root):
    r = random.Random(7341)
    used = 0
    def vague(folder):
        nonlocal used
        used += 1
        return root / folder / (r.choice(VAGUE).format(used) + KINDS[used % 5])
    def chatter(n):
        out = [r.choice(FILLER) for _ in range(n)]
        return r.choice(["\n", " ", "\n\n"]).join(out)
    nist = [json.loads(l)["text"] for l in (ROOT / "data/nist/nist.jsonl").read_text(encoding="utf8").splitlines()]
    nist = [t for t in nist if 400 < len(t) < 4000 and t.isascii() and not re.search(r"[()\\]", t)]
    for i, body in enumerate(CASES):  # every other one is long, with the facts in the middle
        long = i % 2
        text = (chatter(70) + "\n\n" if long else "") + body + ("\n\n" + chatter(70) if long else " " + chatter(2))
        path = root / f"Case {i+1:02d}" / "Notes.txt"
        path.parent.mkdir(parents=True)
        path.write_bytes(text.encode())
        first, second = SUBJECTS[i].split()
        for k in range(6):  # similar but distinct scopes, each with several kinds of fact
            name = f"{first} {r.choice(THINGS)}" if k % 2 else f"{r.choice(OTHER)} {second}"
            facts = r.sample(FACTS, 4)
            save(vague(r.choice(["Shared", "Shared/Old", "Inbox", "Team/Drafts"])), name,
                 chatter(r.randint(0, 6)) + "\n" + " ".join(f(name, r) for f in facts) + "\n" + chatter(r.randint(0, 6)), r)
    for i, name in enumerate(PROCEDURES):  # near-identical revisions that disagree
        common = chatter(12)
        for k, tag in enumerate(["", " v2", " v3 FINAL", " (copy)"]):
            person, cost, span = PEOPLE[(i + k) % 8], COSTS[(i + k) % 6], SPANS[(i + k) % 6]
            save(root / "Procedures" / (name + tag + KINDS[i % 5]), name,
                 f"{person} is responsible for {name.lower()}. The charge is {cost}. Allow {span}.\n{common}", r)
    for i in range(40):  # long documents
        save(vague("Handbooks"), f"Handbook part {i+1}", "\n\n".join(r.sample(nist, 5)), r)
    for i in range(40):
        save(vague("Inbox"), r.choice(["Memo", "Reminder", "To do", "Minutes"]), chatter(r.randint(2, 9)), r)
    files = [p for p in root.rglob("*") if p.is_file()]
    assert len(files) == 300, len(files)
    return files

def name_of(i): return f"Case {i+1:02d}/Notes.txt"
