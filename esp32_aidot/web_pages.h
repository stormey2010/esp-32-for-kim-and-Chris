// The web UI. Everything is inline so the ESP32 serves it with no filesystem.
#pragma once

#include <Arduino.h>

static const char PAGE_STYLE[] PROGMEM = R"CSS(
:root{--bg:#f4f4f1;--card:#fff;--ink:#1d1d1b;--mute:#76766f;--line:#e2e2dc;--accent:#f2a93b;--accent-ink:#3b2a0c;--bad:#c2412d}
@media (prefers-color-scheme:dark){:root{--bg:#141413;--card:#1f1f1d;--ink:#ecebe6;--mute:#9a9992;--line:#2f2f2c;--accent:#f2b24f;--accent-ink:#2a1d06;--bad:#ef7a66}}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--ink);font:16px/1.4 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
main{max-width:520px;margin:0 auto;padding:20px 16px 40px}
h1{font-size:22px;margin:4px 0 16px}
.card{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:14px 16px;margin-bottom:12px}
.row{display:flex;align-items:center;gap:12px}
.name{flex:1;font-weight:600;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.dot{width:10px;height:10px;border-radius:50%;background:var(--line);flex:none}
.lit .dot{background:var(--accent);box-shadow:0 0 10px var(--accent)}
.off{opacity:.55}
button,.btn{font:inherit;border:1px solid var(--line);background:var(--card);color:var(--ink);border-radius:10px;padding:9px 14px;cursor:pointer;text-decoration:none;display:inline-block}
button:disabled{cursor:default;opacity:.6}
.tgl{min-width:84px;font-weight:600}
.lit .tgl{background:var(--accent);border-color:var(--accent);color:var(--accent-ink)}
input[type=range]{flex:1;accent-color:var(--accent);height:28px;margin:10px 0 0}
.pct{width:44px;text-align:right;color:var(--mute);margin-top:10px;font-variant-numeric:tabular-nums}
.bar{display:flex;gap:8px;margin-bottom:14px}.bar button{flex:1}
.msg{background:var(--card);border:1px solid var(--bad);color:var(--bad);border-radius:10px;padding:10px 12px;margin-bottom:12px}
.empty{color:var(--mute)}
footer{display:flex;gap:8px;flex-wrap:wrap;margin-top:22px}
label{display:block;font-size:14px;color:var(--mute);margin:14px 0 4px}
input[type=text],input[type=email],input[type=password],select{width:100%;font:inherit;padding:10px 12px;border-radius:10px;border:1px solid var(--line);background:var(--card);color:var(--ink)}
.primary{background:var(--accent);border-color:var(--accent);color:var(--accent-ink);font-weight:600;width:100%;margin-top:20px;padding:12px}
.hint{font-size:13px;color:var(--mute);margin:4px 0 0}
.danger{color:var(--bad)}
.boxes{display:flex;gap:8px;flex-wrap:wrap;margin:-6px 0 14px}.boxes .here{background:var(--accent);border-color:var(--accent);color:var(--accent-ink);font-weight:600;cursor:default}
h2.grp{font-size:15px;color:var(--mute);margin:18px 0 8px}
)CSS";

static const char PAGE_MAIN[] PROGMEM = R"HTML(<!doctype html><html><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>AiDot Lights</title><link rel="stylesheet" href="/style.css"></head><body><main>
<h1>Lights</h1>
<nav class="boxes" id="bx" hidden></nav>
<div id="msg" class="msg" hidden></div>
<div class="bar"><button onclick="all(1)">All on</button><button onclick="all(0)">All off</button></div>
<div id="list"><p class="empty">Loading…</p></div>
<p class="hint" id="kn"></p>
<footer><button id="rf" onclick="refresh()">Re-sync bulbs from AiDot</button><a class="btn" href="/knob">Knob</a><a class="btn" href="/remote" id="rm" hidden>Remote</a><a class="btn" href="/setup">Settings</a></footer>
</main><script>
// Every box on the same Wi-Fi shares this page: one section per AiDot account.
const $=s=>document.querySelector(s),list=$('#list');let groups=[],sig='',peers=[];const ps={},pend={},busy={};
const api=(base,p)=>fetch(base+p,{method:'POST'}).then(r=>r.json()).catch(()=>({ok:false}));
const getj=u=>fetch(u,{signal:AbortSignal.timeout?AbortSignal.timeout(3000):undefined}).then(r=>{if(!r.ok)throw 0;return r.json()});
const esc=t=>String(t).replace(/[&<>"']/g,c=>'&#'+c.charCodeAt(0)+';');
async function poll(){let s;try{s=await getj('/api/state')}catch(e){show('Lost connection to the ESP32…');return}
 show(s.status);$('#rm').hidden=!s.remote;peers=s.peers||[];
 const bx=$('#bx');bx.hidden=!peers.length;
 bx.innerHTML=peers.length?'<span class="btn here">'+esc(s.box)+'</span>'+peers.map(p=>`<a class="btn" href="http://${esc(p.ip)}/">${esc(p.name)}</a>`).join(''):'';
 // One section per AiDot account, named after the boxes on it ("Kim & Chris", "Emily").
 const boxes=[{name:s.box,base:'',st:s}].concat(peers.filter(p=>ps[p.ip]).map(p=>({name:p.name,base:'http://'+p.ip,st:ps[p.ip]})));
 const acc=new Map();for(const b of boxes){const k=b.st.acct||'box:'+b.name;if(!acc.has(k))acc.set(k,[]);acc.get(k).push(b)}
 // Each light goes through a box that can reach it right now (boxes on one account share lights).
 // Lights disabled on this box stay hidden here, even if another box still has them.
 const off=new Set(s.off||[]);
 const gs=[...acc.values()].map(bs=>{const m=new Map();for(const b of bs)(b.st.bulbs||[]).forEach((x,i)=>{if(off.has(x.id))return;const c=m.get(x.id);if(!c||(!c.online&&x.online))m.set(x.id,{...x,i,base:b.base})});
  return{base:bs[0].base,title:bs.map(b=>b.name).join(' & '),bulbs:[...m.values()]}}).filter((g,gi)=>!gi||g.bulbs.length);
 if(gs.length<2)gs.forEach(g=>g.title='');
 const kn=boxes.filter(b=>b.st.knob&&b.st.bulbs.length).map(b=>(boxes.length>1?b.name+"'s knob: ":'Knob controls: ')+b.st.knob);
 $('#kn').textContent=kn.join(' · ');render(gs)}
async function pollPeers(){await Promise.all(peers.map(async p=>{try{ps[p.ip]=await getj('http://'+p.ip+'/api/state')}catch(e){delete ps[p.ip]}}))}
function show(t){$('#msg').textContent=t||'';$('#msg').hidden=!t}
function render(gs){groups=gs;if(!gs.some(g=>g.bulbs.length)){list.innerHTML='<p class="empty">No bulbs yet. Check Settings, or press “Re-sync bulbs”.</p>';sig='';return}
 const n=gs.map(g=>g.base+':'+g.bulbs.map(b=>b.id).join()).join('|');if(n!==sig){sig=n;build(gs)}
 gs.forEach((g,gi)=>g.bulbs.forEach((b,j)=>update(b,gi+'_'+j)))}
function build(gs){list.innerHTML=gs.map((g,gi)=>(g.title?`<h2 class="grp">${esc(g.title)}</h2>`:'')+g.bulbs.map((b,j)=>`<div class="card" id="c${gi}_${j}"><div class="row"><span class="dot"></span><span class="name"></span><button class="tgl" onclick="toggle(${gi},${j})"></button></div><div class="row"><input type="range" min="1" max="100" oninput="slide(${gi},${j},this.value)"><span class="pct"></span></div></div>`).join('')).join('')}
function update(b,k){const c=$('#c'+k);c.querySelector('.name').textContent=b.name;c.classList.toggle('off',!b.online);c.classList.toggle('lit',b.online&&b.on);
 const t=c.querySelector('.tgl');t.textContent=b.online?(b.on?'On':'Off'):'Offline';t.disabled=!b.online;
 const r=c.querySelector('input');r.disabled=!b.online;if(!busy[k]){r.value=b.bri;c.querySelector('.pct').textContent=b.bri+'%'}}
function toggle(gi,j){const b=groups[gi].bulbs[j],on=b.on?0:1;b.on=!!on;update(b,gi+'_'+j);api(b.base,`/api/set?i=${b.i}&on=${on}`).then(again)}
function all(on){Promise.all(groups.flatMap(g=>g.bulbs.filter(b=>b.online).map(b=>api(b.base,`/api/set?i=${b.i}&on=${on}`)))).then(again)}
function slide(gi,j,v){const k=gi+'_'+j;$('#c'+k+' .pct').textContent=v+'%';pend[k]=v;if(!busy[k])flush(gi,j)}
function flush(gi,j){const k=gi+'_'+j;if(pend[k]==null){busy[k]=0;return}const v=pend[k],b=groups[gi].bulbs[j];pend[k]=null;busy[k]=1;api(b.base,`/api/set?i=${b.i}&bri=${v}`);setTimeout(()=>flush(gi,j),250)}
async function again(){await pollPeers();poll()}
async function refresh(){const b=$('#rf');b.disabled=true;b.textContent='Syncing…';await api('','/api/refresh');b.disabled=false;b.textContent='Re-sync bulbs from AiDot';sig='';poll()}
async function loop(){if(!document.hidden)await again();setTimeout(loop,2000)}
poll().then(loop);document.addEventListener('visibilitychange',()=>{if(!document.hidden)poll()});
</script></body></html>)HTML";

static String htmlEscape(const String& s) {
  String o;
  o.reserve(s.length() + 8);
  for (char c : s) {
    switch (c) {
      case '&': o += F("&amp;"); break;
      case '<': o += F("&lt;"); break;
      case '>': o += F("&gt;"); break;
      case '"': o += F("&quot;"); break;
      case '\'': o += F("&#39;"); break;
      default: o += c;
    }
  }
  return o;
}

static String pageHead(const char* title) {
  String h = F("<!doctype html><html><head><meta charset=\"utf-8\">"
               "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>");
  h += title;
  h += F("</title><link rel=\"stylesheet\" href=\"/style.css\"></head><body><main>");
  return h;
}
