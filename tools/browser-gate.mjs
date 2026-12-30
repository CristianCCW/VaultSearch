// Isolated local smoke test. Node 20 --experimental-websocket and installed Windows Edge.
import {renameSync} from 'node:fs';
import {spawn,execFileSync} from 'node:child_process';
import {once} from 'node:events';
import {randomBytes} from 'node:crypto';
import {createInterface} from 'node:readline';
import {mkdtempSync, mkdirSync, writeFileSync, readFileSync} from 'node:fs';
import {resolve,join} from 'node:path';
import {setTimeout as delay} from 'node:timers/promises';
import assert from 'node:assert/strict';
const build=resolve('build-direct');
const base=mkdtempSync(join(build,'ui-')), profile=join(base,'browser');
const edge=join(process.env['ProgramFiles(x86)'],'Microsoft','Edge','Application','msedge.exe');
const env={...process.env,TMP:base,TEMP:base};
const browser=spawn(edge,['--headless=new','--user-data-dir='+profile,'--disable-background-networking',
 '--disable-extensions','--no-first-run','--no-default-browser-check','--disable-sync','--disable-component-update',
 '--disable-gpu','--remote-debugging-port=0','--window-size=1280,920','about:blank'],
 {cwd:base,env,windowsHide:true,stdio:'ignore'});
let app,ws;
try {
 let port;
 for(let i=0;i<120&&!port;i++){
   await delay(150);
   try{port=Number(readFileSync(join(profile,'DevToolsActivePort'),'utf8').split('\n')[0])}catch{}
 }
 assert(port,'No local Edge test profile');
 const tabs=await (await fetch('http://127.0.0.1:'+port+'/json/list')).json();
 ws=new WebSocket(tabs.find(t=>t.type==='page' && t.url==='about:blank').webSocketDebuggerUrl);
 await once(ws,'open');
 const pending=new Map();
 let seq=0;
 function send(method,params={}){
  const id=++seq;
  return new Promise((ok,no)=>{
   const timer=setTimeout(()=>no(Error('timeout '+method)),15000);
   pending.set(id,x=>{clearTimeout(timer);x.error?no(Error(x.error.message)):ok(x.result)});
   ws.send(JSON.stringify({id,method,params}));
  });
 }
 ws.onmessage=e=>{
  const m=JSON.parse(e.data);
  if(m.method==='Page.javascriptDialogOpening' && m.params.type==='confirm' && m.params.message.startsWith('Remove this indexed copy?'))
      send('Page.handleJavaScriptDialog',{accept:true});
  if(m.id){pending.get(m.id)?.(m);pending.delete(m.id)}
 };
 await send('Page.enable');
 const js=async expression=>{
  let r=await send('Runtime.evaluate',{expression,returnByValue:true});
  if(r.exceptionDetails)throw Error(r.exceptionDetails.exception?.description||r.exceptionDetails.text);
  return r.result.value;
 };
 async function wait(condition){
   for(let i=0;i<150;i++){
    await delay(100);
    if(await js('Boolean('+condition+')'))return;
   }
   throw Error(condition+' failed: '+await js('document.body.innerText.slice(0,700)'));
 }
 const click=sel=>js('document.querySelector('+JSON.stringify(sel)+').click()');
 const screens=process.argv.includes('--screens');
 const out=join(build,'screens');
 async function capture(name) {
   mkdirSync(out,{recursive:true});
   const {data}=await send('Page.captureScreenshot',{format:'png'});
   writeFileSync(join(out,name+'.png'),Buffer.from(data,'base64'));
   console.log('Captured '+name);
 }
 if(screens) await send('Emulation.setDeviceMetricsOverride',{width:1180,height:1050,deviceScaleFactor:1,mobile:false});
 // First run of the windowless program: setup page, wrong entries, evidence and version notes, lock, unlock, quit.
 async function setup(){
   const run=join(base,'setup'),folder=join(run,'Client files');
   mkdirSync(join(folder,'Old'),{recursive:true});
   const rest=' Visitors sign the register at the east gate. Badges are returned on leaving. Escorts stay with their guests at all times.';
   writeFileSync(join(folder,'Visitors v2.txt'),'Parking for Kestrel House visitors costs $12 per day.'+rest);
   writeFileSync(join(folder,'Old','Visitors v1.txt'),'Parking for Kestrel House visitors costs $10 per day.'+rest);
   writeFileSync(join(folder,"Note' onmouseover='window.hit=1 &lt;b&gt;.txt"),'<script>window.hit=1</script><img src=x onerror="window.hit=1"> Marigold <b>bold</b>');
   writeFileSync(join(folder,'Travel.txt'),'Obtain written authorization from the security director before carrying a laptop abroad.');
   app=spawn(resolve(process.env.VS_DESKTOP_EXE||join(build,'VaultSearch Desktop.exe')),['personal',folder,'--threads','3'],{cwd:run,
     env:{SystemRoot:process.env.SystemRoot,PATH:join(process.env.SystemRoot,'System32'),TMP:base,TEMP:base,VAULTSEARCH_STATE_DIR:join(run,'state')},stdio:['ignore','pipe','inherit']});
   const [url]=await once(createInterface({input:app.stdout}),'line');
   const text=sel=>js('document.querySelector('+JSON.stringify(sel)+').textContent');
   const fill=(id,v)=>js('document.getElementById('+JSON.stringify(id)+').value='+JSON.stringify(v));
   const shot=async name=>{if(screens)await capture(name)};
   await send('Page.navigate',{url});
   await wait('!document.querySelector("#setup").hidden && document.querySelector("#setup-title").textContent');
   assert.equal(await text('#setup-title'),'Protect your new library');
   assert(!(await js('location.href')).includes('personal='));
   await shot('16-setup');
   const pass='five fictional words '+randomBytes(6).toString('hex');
   await fill('passphrase',pass);await fill('repeat','something else');await js('document.getElementById("understood").checked=true');
   await click('#setup-go');
   await wait('document.querySelector("#setup-error").textContent.includes("differ")');
   await fill('repeat',pass);
   await click('#setup-go');
   await wait('!document.querySelector("#search").hidden && document.querySelector("#library-status").textContent.includes("Ready for manual")');
   assert(!(await js('location.href')).includes(encodeURIComponent('fictional')));
   assert.equal(await js('document.getElementById("passphrase").value'),'');
   await click('#import-files');
   await wait('document.querySelector("#file-count").textContent.startsWith("4 indexed")');
   const ask=async q=>{await fill('query',q);await js('document.querySelector("#results").replaceChildren()');await click('#search-form button');await wait('document.querySelector("#results li")')};
   await ask('How much is parking for Kestrel House visitors?');
   assert.match(await text('#status'),/^Versions of this file differ: \$1[02] per day in .*Visitors v[12].*, \$1[02] per day in .*Visitors v[12].*Check which one/);
   assert.equal(await js('document.querySelector("#results li mark.answer").textContent.length>0'),true);
   assert.match(await text('#results .versions'),/Visitors v[12]\.txt · dated .* · text differs.*cannot tell which one is in force/);
   await shot('17-versions');
   await ask('How much does a replacement travel laptop cost?');
   assert.match(await text('#status'),/^Related, but may not answer this/);
   await shot('18-related');
   await ask('Marigold');
   await click('#results li button');
   await wait('document.querySelector("#original").textContent.includes("<script>")');
   assert.equal(await js('window.hit===undefined && !document.querySelector("#original *") && !document.querySelector("#doc-text img")'),true);
   await shot('19-text-stays-text');
   await click('#doc-close');
   await click('#logout');
   await wait('document.querySelector("#setup-title").textContent==="Unlock your library"');
   assert.equal(await js('document.querySelector("#results").children.length+document.querySelector("#files").children.length'),0);
   await fill('passphrase','not the right passphrase');await click('#setup-go');
   await wait('document.querySelector("#setup-error").textContent.includes("does not open")');
   await shot('20-locked');
   await fill('passphrase',pass);await click('#setup-go');
   await wait('document.querySelector("#file-count").textContent.startsWith("4 indexed")');
   const closed=once(app,'exit');
   await click('#quit');
   await wait('document.querySelector("#setup-title").textContent==="VaultSearch has stopped"');
   const [status]=await closed;
   app=null;
   assert.equal(status,0);
   console.log('PASS windowless setup, passphrase checks, evidence and version notes, text stays text, lock, unlock and quit');
 }
 if(process.argv.includes('--setup')) await setup();
 else for(let round=1;round<=2;round++){
   const run=join(base,'run'+round),folder=join(run,'Example Ridge'),doc=join(folder,'Identity.txt');
   mkdirSync(folder,{recursive:true});
   const original="Example Ridge • Section 4.2\nUpon separation, user credentials shall be disabled within four hours.";
   writeFileSync(doc,original);
   writeFileSync(join(folder,'Backup.txt'),'Pinecone workshop. Backup restoration every 90 days.');
   writeFileSync(join(folder,'Travel.txt'),'Paper receipts go to the fictional accounts office.');
   const pass=randomBytes(24).toString('hex');
   async function launch(){
     app=spawn(join(build,'vaultsearch.exe'),['personal',folder,'--threads','3'],{cwd:run,windowsHide:true,
        env:{...env,VAULTSEARCH_STATE_DIR:join(run,'state'),VAULTSEARCH_PASSPHRASE:pass},stdio:['ignore','pipe','inherit']});
     const [url]=await once(createInterface({input:app.stdout}),'line');
     assert(url.startsWith('http://127.0.0.1:'));
     await send('Page.navigate',{url});
     await wait('document.getElementById("library-status")?.textContent.includes("Ready for manual")');
   }
   const stop=async()=>{const closed=once(app,'exit');app.kill();await closed;app=null};
   if(screens) {
     await launch();
     await capture('01-welcome');
     for(const f of ['Identity.txt','Backup.txt','Travel.txt'])renameSync(join(folder,f),join(run,f));
     await click('#import-files');
     await wait('document.querySelector("#library-status").textContent.includes("No files found")');
     await capture('02-empty');
     renameSync(folder,join(run,'Empty'));
     execFileSync('python',['tools/mixed.py',folder],{env,windowsHide:true});
     for(let i=0;i<10;i++) writeFileSync(join(folder,'Controls','Review '+i+'.txt'),'Example Ridge annual training checklist. '.repeat(1600));
     await click('#import-files');
     await wait('document.querySelector("#library-status").textContent.includes("Reading ·")');
     await capture('03-loading');
     await click('#cancel');
     await wait('document.querySelector("#library-status").textContent.includes("Cancelled")');
     await capture('04-cancelled');
     for(let i=0;i<10;i++) renameSync(join(folder,'Controls','Review '+i+'.txt'),join(run,'Review '+i+'.txt'));
     await click('#import-files');
     await wait('document.querySelector("#file-count").textContent.startsWith("20 indexed")');
     assert.equal(await js('document.querySelectorAll("#issues li").length'),27);
     assert.equal(await js('document.querySelector("#library-body").hidden'),true);
     assert(await js('document.querySelector("#query").getBoundingClientRect().top < document.querySelector("#library-toggle").getBoundingClientRect().top'));
     await capture('05-search');
     await click('#library-toggle');
     await js('document.querySelector("#issues").scrollTop=0');
     await capture('05-report');
     await click('#report-title');
     await click('#file-count');
     await capture('06-library');
     await click('#file-count');
     await click('#library details:last-child summary');
     await capture('07-storage');
     await click('#library details:last-child summary');
     await js('document.querySelector("#query").value="How long can former employees retain access?"');
     await click('#search-form button');
     await wait('document.querySelector("#results li")');
     assert.equal(await js('document.querySelector("#results h2").textContent'),"Offboarding");
     assert.equal(await js('document.querySelector("#results button").textContent'),"Verify original");
     assert(await js('document.querySelector("#results .meta").textContent.includes("Access")'));
     await capture('08-results');
     await click('#results li button');
     await wait('document.querySelector("#original").textContent.includes("four hours")');
     assert.equal(await js('document.querySelector("#original").textContent.includes("# Identity")'),false);
     assert.equal(await js('document.querySelector("#source-state").textContent.includes("Z")'),false);
     await capture('09-verified');
     const policy=join(folder,'Access','Offboarding.md');
     writeFileSync(policy,original.replace('four','eight'));
     await click('#check-source');
     await wait('document.querySelector("#source-state").textContent.includes("Source changed")');
     await capture('10-changed');
     await click('#doc-close');
     await click('#library-toggle');
     await click('#file-count');
     const openFile=name=>js('Array.from(document.querySelectorAll("#files button")).find(b=>b.dataset.path.startsWith('+JSON.stringify(name)+')).click()');
     await openFile('Evidence.pdf');
     await wait('document.querySelector("#original").textContent.includes("Quasar")');
     assert.equal(await js('[...document.querySelectorAll("#original .page-mark")].map(p=>p.textContent).join()'),'Page 1,Page 2,Page 3');
     await capture('11-pdf');
     await click('#doc-close');
     await openFile('Suppliers.xlsx');
     await wait('document.querySelector("#original").textContent.includes("Clearwater: Notice period: 6 months, Owner: Joel Park.")');
     assert.equal(await js('[...document.querySelectorAll("#original .page-mark")].map(p=>p.textContent).join()'),'Sheet 1,Sheet 2');
     await capture('20-sheet');
     await click('#doc-close');
     renameSync(join(folder,'East','Policy.txt'),join(run,'Moved.txt'));
     await openFile('East/Policy.txt');
     await wait('document.querySelector("#source-state").textContent.includes("Source missing")');
     await capture('12-missing');
     await click('#doc-close');
     writeFileSync(join(folder,'Access','Checklist.txt'),'Fictional induction checklist.');
     await click('#refresh');
     await wait('!document.querySelector("#apply").hidden');
     assert.match(await js('document.querySelector("#library-status").textContent'),/1 changed · 1 new · 1 missing · 7 skipped · 18 unchanged/);
     await capture('13-preview');
     await click('#apply');
     await wait('document.querySelector("#file-count").textContent.startsWith("21 indexed")');
     await click('#library-toggle');
     await capture('14-applied');
     renameSync(folder,join(run,'Disconnected'));
     await click('#refresh');
     await wait('document.querySelector("#library-status").textContent.includes("disconnected")');
     await capture('15-disconnected');
     await stop();
     console.log('PASS mixed UI and screenshots');
     break;
   }
   await launch();
   await click('#import-files');
   await wait('document.querySelector("#file-count").innerText.startsWith("3 indexed")');
   await js('document.querySelector("#query").value="How long can former employees retain access?"');
   await click('#search-form button');
   await wait('document.querySelector("#results li")');
   await wait('document.querySelector("#results li").innerText.includes("four hours")');
   await click('#results li button');
   await wait('document.querySelector("#source-state").innerText.includes("Same as the file on disk")');
   assert.equal(await js('document.querySelector("#original").textContent'),original);
   writeFileSync(doc,original.replace('four','eight'));
   assert.equal(await js('document.querySelector("#difference").hidden && document.querySelector("#reindex").hidden'),true);
   await click('#check-source');
   await wait('document.querySelector("#source-state").innerText.includes("Source changed")');
   assert.equal(await js('document.querySelector("#difference").hidden || document.querySelector("#reindex").hidden'),false);
   assert.equal(await js('document.querySelector("#open-original").hidden'),true);
   await click('#reindex');
   await wait('document.querySelector("#results li")?.innerText.includes("eight hours")');
   await click('#results li button');
   await wait('document.querySelector("#original").innerText.includes("eight hours")');
   await click('#remove');
   await wait('document.querySelector("#file-count").innerText.startsWith("2 indexed")');
   await send('Page.navigate',{url:'about:blank'});
   await delay(200);
   await stop();
   await launch();
   assert.equal(await js('document.querySelectorAll("#files button").length'),2);
   assert.equal(await js('Array.from(document.querySelectorAll("#files button")).some(b=>b.dataset.path==="Identity.txt")'),false);
   assert.equal(readFileSync(doc,'utf8'),original.replace('four','eight'));
   await send('Page.navigate',{url:'about:blank'});
   await delay(200);
   await stop();
   console.log('Edge UI run '+round+' PASS: import, search, rank 1, disk verification, edit, changed warning, reindex, remove and reopen');
 }
 await send('Browser.close').catch(()=>{});
}finally{
 if(app)app.kill();
 ws?.close();
 if(browser.exitCode===null)browser.kill();
}
