// node tools/check_page.mjs: runs the page's own ranking for every word of the hidden documents and compares with the truth.
import {readFileSync} from 'node:fs';
const html=readFileSync(new URL('../docs/index.html',import.meta.url),'utf8');
const [,json]=html.match(/id="docs">([\s\S]*?)<\/script>/),[,code]=html.match(/<\/script>\s*<script>([\s\S]*?)<\/script>/);
const {tokens,count}=new Function(code+';return {tokens,count}')();
const docs=JSON.parse(json).map(d=>({title:d[0],words:tokens(d[0]+' '+d[1]),open:d[2]===1}));
let words=new Set(docs.flatMap(d=>d.words)),wrong=0,leaks=0,secret=0;
for(const w of words){const truth=docs.filter(d=>!d.open&&d.words.includes(w)).length;secret+=truth>0;
 wrong+=count(docs,false,w)!==truth;leaks+=count(docs,true,w)!==0}
console.log(`${words.size} words, ${secret} of them in hidden documents. Shared index: ${wrong} wrong. Separate statistics: ${leaks} leaks.`);
process.exit(wrong||leaks?1:0);
