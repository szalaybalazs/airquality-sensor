#pragma once
#include <Arduino.h>

const char INDEX_HTML[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<link rel="icon" href="data:,">
<title>SEN66 live</title>
<style>
:root{color-scheme:light;--page:#f5f5f4;--card:#fff;--ink:#191919;--muted:#666;--grid:#e6e6e6;--bad:#b3261e;
--s1:#257de0;--s2:#f47230;--s3:#00b894;--s4:#f2a600}
@media(prefers-color-scheme:dark){:root{color-scheme:dark;--page:#101010;--card:#191919;--ink:#efefef;--muted:#9c9c9c;--grid:#303030;--bad:#ff9a90;
--s1:#338ced;--s2:#e76624;--s3:#00a888;--s4:#d28e05}}
*{box-sizing:border-box}
body{margin:0;padding:20px;background:var(--page);color:var(--ink);font:15px/1.4 system-ui,sans-serif}
header{display:flex;flex-wrap:wrap;gap:8px 20px;align-items:center;max-width:1200px;margin:0 auto 16px}
h1{font-size:20px;margin:0}
#status{color:var(--muted);flex:1;min-width:180px}
#status.bad{color:var(--bad);font-weight:600}
select{font:inherit;padding:4px 8px}
main{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,340px),1fr));gap:14px;max-width:1200px;margin:auto}
section{background:var(--card);border-radius:10px;padding:14px 16px;min-width:0}
section.wide{grid-column:1/-1}
h2{font-size:14px;font-weight:500;color:var(--muted);margin:0 0 4px}
.now{display:flex;flex-wrap:wrap;gap:2px 22px;min-height:32px;align-items:baseline}
.now b{font-size:22px;font-weight:600;font-variant-numeric:tabular-nums}
.now span{color:var(--muted);font-size:13px}
.key{display:inline-block;width:14px;height:3px;border-radius:2px;margin-right:6px;vertical-align:middle}
canvas{display:block;width:100%;height:170px;margin-top:8px;touch-action:pan-y}
</style>
</head>
<body>
<header>
<h1>SEN66 live</h1>
<div id="status" role="status">Connecting…</div>
<label>Show last <select id="range"><option value="60">1 min</option><option value="300" selected>5 min</option><option value="900">15 min</option><option value="3600">1 hour</option></select></label>
</header>
<main id="charts"></main>
<script>
const CHARTS=[
{title:'Particulate matter (µg/m³)',wide:1,span:5,dec:1,zero:1,lines:[['pm1','PM1'],['pm25','PM2.5'],['pm4','PM4'],['pm10','PM10']]},
{title:'CO₂ (ppm)',span:50,dec:0,lines:[['co2','']]},
{title:'Temperature (°C)',span:1,dec:2,lines:[['temp','']]},
{title:'Relative humidity (%)',span:2,dec:1,lines:[['rh','']]},
{title:'VOC index',span:20,dec:0,zero:1,lines:[['voc','']]},
{title:'NOx index',span:5,dec:0,zero:1,lines:[['nox','']]}];
const KEEP_MS=3600e3,GAP_MS=5000;
const $=id=>document.getElementById(id);
const el=(tag,parent,text)=>{const e=document.createElement(tag);if(text!=null)e.textContent=text;parent.append(e);return e};
let points=[],lastN=-1,hoverT=null;

for(const c of CHARTS){
  const s=el('section',$('charts'));
  if(c.wide)s.className='wide';
  el('h2',s,c.title);
  const now=el('div',s);now.className='now';
  c.out=c.lines.map(([,name],i)=>{
    const d=el('div',now);
    if(name){const k=el('i',d);k.className='key';k.style.background=`var(--s${i+1})`}
    const b=el('b',d,'–');
    if(name)el('span',d,' '+name);
    return b;
  });
  c.cv=el('canvas',s);
  c.cv.setAttribute('role','img');
  c.cv.setAttribute('aria-label',c.title+' over time');
  c.cv.addEventListener('pointermove',e=>{
    const r=c.cv.getBoundingClientRect(),w=r.width-c.left-8;
    const f=Math.min(1,Math.max(0,(e.clientX-r.left-c.left)/w));
    hoverT=c.t0+f*(c.t1-c.t0);draw();
  });
  c.cv.addEventListener('pointerleave',()=>{hoverT=null;draw()});
}

function step(range){
  const p=10**Math.floor(Math.log10(range/4)),m=range/4/p;
  return (m<=1?1:m<=2?2:m<=5?5:10)*p;
}
const ago=s=>s===0?'now':s<60?`-${s} s`:`-${+(s/60).toFixed(2)} min`;

function draw(){
  const range=+$('range').value*1000,t1=points.length?points[points.length-1].t:Date.now(),t0=t1-range;
  const vis=points.filter(p=>p.t>=t0);
  let hp=null;
  if(hoverT!=null)for(const p of vis)if(!hp||Math.abs(p.t-hoverT)<Math.abs(hp.t-hoverT))hp=p;
  const css=getComputedStyle(document.documentElement),col=n=>css.getPropertyValue(n).trim();
  const shown=hp||points[points.length-1];

  for(const c of CHARTS){
    c.lines.forEach(([k],i)=>{const v=shown&&shown[k];c.out[i].textContent=v==null?'–':v.toFixed(c.dec)});
    const W=c.cv.clientWidth,H=c.cv.clientHeight,dpr=devicePixelRatio||1;
    if(c.cv.width!==Math.round(W*dpr)||c.cv.height!==Math.round(H*dpr)){c.cv.width=Math.round(W*dpr);c.cv.height=Math.round(H*dpr)}
    const g=c.cv.getContext('2d');
    g.setTransform(dpr,0,0,dpr,0,0);g.clearRect(0,0,W,H);
    g.font='12px system-ui,sans-serif';

    let lo=Infinity,hi=-Infinity;
    for(const p of vis)for(const [k] of c.lines)if(p[k]!=null){lo=Math.min(lo,p[k]);hi=Math.max(hi,p[k])}
    const empty=lo===Infinity;
    if(empty){lo=0;hi=c.span}
    if(c.zero)lo=Math.min(0,lo);
    if(hi-lo<c.span){if(c.zero)hi=lo+c.span;else{const m=(hi+lo)/2;lo=m-c.span/2;hi=m+c.span/2}}
    const st=step(hi-lo);
    lo=Math.floor(lo/st+1e-9)*st;hi=Math.ceil(hi/st-1e-9)*st;
    const dec=Math.max(0,-Math.floor(Math.log10(st)+1e-9)),ticks=[];
    for(let i=0;lo+i*st<=hi+st/2;i++)ticks.push(lo+i*st);
    const L=Math.max(...ticks.map(v=>g.measureText(v.toFixed(dec)).width))+10,T=8,B=22,R=8;
    c.left=L;c.t0=t0;c.t1=t1;
    const x=t=>L+(t-t0)/range*(W-L-R),y=v=>T+(hi-v)/(hi-lo)*(H-T-B);

    g.lineWidth=1;g.strokeStyle=col('--grid');g.fillStyle=col('--muted');
    g.textAlign='right';g.textBaseline='middle';
    for(const v of ticks){
      const Y=Math.round(y(v))+.5;
      g.beginPath();g.moveTo(L,Y);g.lineTo(W-R,Y);g.stroke();
      g.fillText(v.toFixed(dec),L-7,Y);
    }
    g.textBaseline='bottom';
    [[t0,'left'],[(t0+t1)/2,'center'],[t1,'right']].forEach(([t,a])=>{g.textAlign=a;g.fillText(ago((t1-t)/1000),x(t),H)});
    if(empty){g.textAlign='center';g.textBaseline='middle';g.fillText('Waiting for data…',L+(W-L-R)/2,T+(H-T-B)/2);continue}

    g.lineWidth=2;g.lineJoin=g.lineCap='round';
    c.lines.forEach(([k],i)=>{
      g.strokeStyle=col('--s'+(i+1));g.beginPath();
      let prev=null;
      for(const p of vis){
        if(p[k]==null){prev=null;continue}
        if(prev!=null&&p.t-prev<GAP_MS)g.lineTo(x(p.t),y(p[k]));
        else{g.moveTo(x(p.t),y(p[k]));g.lineTo(x(p.t),y(p[k]))}
        prev=p.t;
      }
      g.stroke();
    });
    if(hp){
      const X=Math.round(x(hp.t))+.5;
      g.lineWidth=1;g.strokeStyle=col('--muted');
      g.beginPath();g.moveTo(X,T);g.lineTo(X,H-B);g.stroke();
      c.lines.forEach(([k],i)=>{
        if(hp[k]==null)return;
        g.beginPath();g.arc(X,y(hp[k]),4,0,7);g.fillStyle=col('--s'+(i+1));g.fill();
        g.lineWidth=2;g.strokeStyle=col('--card');g.stroke();
      });
    }
  }
  if(hp)say('Showing '+new Date(hp.t).toLocaleTimeString());
  else say(liveText,liveBad);
}
let liveText='Connecting…',liveBad=false;
function say(t,bad){$('status').textContent=t;$('status').className=bad?'bad':''}

async function poll(){
  const began=Date.now(),abort=new AbortController(),timer=setTimeout(()=>abort.abort(),4000);
  try{
    const r=await fetch('/data',{cache:'no-store',signal:abort.signal});
    if(!r.ok)throw 0;
    const d=await r.json();
    if(d.n!==lastN&&d.n>0){lastN=d.n;d.t=Date.now();points.push(d)}
    while(points.length&&points[0].t<Date.now()-KEEP_MS)points.shift();
    liveBad=!!d.error;
    liveText=d.error?'Sensor problem: '+d.error:'Live, updated '+new Date().toLocaleTimeString();
  }catch(e){liveBad=true;liveText='No connection to the board, retrying…'}
  clearTimeout(timer);
  draw();
  setTimeout(poll,Math.max(100,1000-(Date.now()-began)));
}
$('range').onchange=draw;
addEventListener('resize',draw);
draw();poll();
</script>
</body>
</html>
)rawliteral";
