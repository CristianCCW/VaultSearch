// Records a short silent demo of the packaged program with its invented example files. Edge with an isolated profile.
// node --experimental-websocket tools/demo-video.mjs <unpacked package folder> <output folder>
import {spawn} from 'node:child_process';
import {once} from 'node:events';
import {randomBytes} from 'node:crypto';
import {createInterface} from 'node:readline';
import {mkdtempSync,mkdirSync,writeFileSync,readFileSync} from 'node:fs';
import {resolve,join} from 'node:path';
import {setTimeout as delay} from 'node:timers/promises';
const [pack,out]=process.argv.slice(2).map(p=>resolve(p));
mkdirSync(out,{recursive:true});
const base=mkdtempSync(join(resolve('build-direct'),'demo-')),profile=join(base,'browser');
const env={...process.env,TMP:base,TEMP:base,VAULTSEARCH_STATE_DIR:join(base,'state')};
const edge=join(process.env['ProgramFiles(x86)'],'Microsoft','Edge','Application','msedge.exe');
const browser=spawn(edge,['--headless=new','--user-data-dir='+profile,'--disable-background-networking','--disable-extensions','--no-first-run',
 '--no-default-browser-check','--disable-sync','--disable-component-update','--remote-debugging-port=0','--window-size=1280,800','about:blank'],{env,windowsHide:true,stdio:'ignore'});
let app,ws;
try{
 let port;
 for(let i=0;i<120&&!port;i++){await delay(150);try{port=Number(readFileSync(join(profile,'DevToolsActivePort'),'utf8').split('\n')[0])}catch{}}
 const tabs=await(await fetch('http://127.0.0.1:'+port+'/json/list')).json();
 ws=new WebSocket(tabs.find(t=>t.type==='page').webSocketDebuggerUrl);await once(ws,'open');
 const pending=new Map();let seq=0;
 const send=(method,params={})=>new Promise((ok,no)=>{const id=++seq;pending.set(id,m=>m.error?no(Error(m.error.message)):ok(m.result));ws.send(JSON.stringify({id,method,params}))});
 ws.onmessage=e=>{const m=JSON.parse(e.data);pending.get(m.id)?.(m);pending.delete(m.id)};
 const js=async(expression,awaitPromise=false)=>{const r=await send('Runtime.evaluate',{expression,returnByValue:true,awaitPromise});
  if(r.exceptionDetails)throw Error(r.exceptionDetails.exception?.description);return r.result.value};
 const wait=async c=>{for(let i=0;i<200;i++){if(await js('Boolean('+c+')'))return;await delay(80)}throw Error('no '+c)};
 const click=s=>js('document.querySelector('+JSON.stringify(s)+').click()');
 await send('Emulation.setDeviceMetricsOverride',{width:1280,height:720,deviceScaleFactor:1,mobile:false});
 const frames=[];
 const shot=async(ms,caption='')=>{await delay(60);frames.push({ms,caption,data:(await send('Page.captureScreenshot',{format:'png'})).data})};
 app=spawn(join(pack,'VaultSearch Desktop.exe'),['personal',join(pack,'Example files')],{cwd:base,env,stdio:['ignore','pipe','inherit']});
 const [url]=await once(createInterface({input:app.stdout}),'line');
 await send('Page.navigate',{url});
 await wait('document.querySelector("#setup-title")?.textContent');
 const pass='demo '+randomBytes(8).toString('hex');
 await js(`for(const i of ["passphrase","repeat"])document.getElementById(i).value=${JSON.stringify(pass)};document.getElementById("understood").checked=true`);
 await click('#setup-go');
 await wait('document.querySelector("#library-status").textContent.includes("Ready for manual")');
 await click('#import-files');
 await wait('document.querySelector("#file-count").textContent.startsWith("7 indexed")');
 const type=async(text,caption)=>{await js('document.querySelector("#query").value="";document.querySelector("#results").replaceChildren();document.querySelector("#status").textContent=document.querySelector("#related").textContent=""');
  for(let i=3;i<=text.length+2;i+=3){await js('document.querySelector("#query").value='+JSON.stringify(text.slice(0,i)));await shot(75,caption)}
  await click('#search-form button');await wait('document.querySelector("#results li")')};
 let c='Seven invented client files. One question, in your own words.';
 await shot(1800,c);
 await type('How long can former employees retain access?',c);
 await shot(4200,'The policy never says "former employees". It is found anyway.');
 await click('#results li button');await wait('document.querySelector("#original").textContent.includes("four hours")');
 await shot(4200,'Verify original reads the file on disk again and compares it.');
 await click('#doc-close');
 c='Two versions of a policy that disagree?';
 await type('How much is visitor parking?',c);
 await shot(4800,'Both are shown with their dates. You decide which one is in force.');
 c='And when the files do not have the answer?';
 await type('How much does a replacement laptop cost?',c);
 await shot(4800,'It says that something is missing. It can still be wrong, so check.');
 await shot(2600,'VaultSearch Desktop. Runs on your own Windows PC.');
 await send('Page.navigate',{url:'about:blank'});await delay(300);
 // Draws the frames with captions on a canvas and lets the browser encode them.
 await js('window.F=[]');
 for(const f of frames)await js('F.push('+JSON.stringify(f)+'),0');
 const result=await js(`(async()=>{
  const c=document.createElement('canvas');c.width=1280;c.height=800;const x=c.getContext('2d');
  const im=await Promise.all(F.map(async f=>createImageBitmap(await(await fetch('data:image/png;base64,'+f.data)).blob())));
  const kinds=['video/mp4;codecs=avc1.640028','video/mp4;codecs=avc1.42E01F','video/mp4','video/webm;codecs=vp9'];
  const mimeType=kinds.find(k=>MediaRecorder.isTypeSupported(k));
  const draw=i=>{x.drawImage(im[i],0,0);x.fillStyle='#0b5f4b';x.fillRect(0,720,1280,80);x.fillStyle='#fff';x.font='600 27px "Segoe UI"';x.textBaseline='middle';x.textAlign='center';x.fillText(F[i].caption,640,761)};
  draw(0);const rec=new MediaRecorder(c.captureStream(30),{mimeType,videoBitsPerSecond:3500000}),parts=[];rec.ondataavailable=e=>parts.push(e.data);
  const done=new Promise(r=>rec.onstop=r);rec.start();
  let t=performance.now();
  for(let i=0;i<F.length;i++){const end=t+F[i].ms;do{draw(i);await new Promise(r=>setTimeout(r,33))}while(performance.now()<end);t=end}
  rec.stop();await done;const b=new Uint8Array(await new Blob(parts).arrayBuffer());
  let s='';for(let i=0;i<b.length;i+=32768)s+=String.fromCharCode(...b.subarray(i,i+32768));
  return {mimeType,data:btoa(s)}})()`,true);
 const file=join(out,'demo.'+(result.mimeType.includes('mp4')?'mp4':'webm'));
 writeFileSync(file,Buffer.from(result.data,'base64'));
 const stills={asked:c=>c.startsWith('The policy'),verify:c=>c.startsWith('Verify'),versions:c=>c.startsWith('Both'),missing:c=>c.startsWith('It says')};
 for(const [n,t] of Object.entries(stills))writeFileSync(join(out,n+'.png'),Buffer.from(frames.find(f=>t(f.caption)).data,'base64'));
 console.log(file,result.mimeType,Math.round(frames.reduce((a,f)=>a+f.ms,0)/1000)+' s');
 await send('Browser.close').catch(()=>{});
}finally{app?.kill();ws?.close();if(browser.exitCode===null)browser.kill()}
