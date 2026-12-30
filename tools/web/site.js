'use strict';
const byId = id => document.getElementById(id);
function gallery() {
  const buttons = document.querySelectorAll('#scale button');
  for (const button of buttons) {
    button.addEventListener('click', () => {
      const img = byId('still');
      img.src = 'source/docs/figures/' + button.dataset.img + '.png';
      img.alt = byId('description').textContent = button.dataset.alt;
      for (const other of buttons) other.setAttribute('aria-pressed', String(button === other));
    });
  }
}
function progressAt(row,tick) {
  const arrived=row.members.filter(t=>t<tick).length;
  const amount=Math.min(row.target,row.members.reduce((n,t)=>n+Math.max(0,tick-t-1),0));
  let status;
  if (tick<=row.leaves) status='在家 · 尚未出发';
  else if (tick<=row.admitted) {
    status=row.bridge_wait && tick>row.first_wait
      ? '北桥排队 · 已等 '+(tick-row.first_wait)+' 步' : '从住宅出发 · 步行前往桥头';
  } else if (tick<=row.admitted+4) status='正在过桥';
  else if (tick<=row.arrival) status='已过河 · 步行前往工坊';
  else if (tick<row.complete) status='已到岗 · '+arrived+' 人工作中'+(tick>=row.deadline?' · 已到期限':'');
  else status='第 '+row.complete+' 步完成 · '+(row.complete>row.deadline
    ? '迟交 '+(row.complete-row.deadline)+' 步' : '提前 '+(row.deadline-row.complete)+' 步');
  return {status,amount,arrived};
}
function comparison() {
  const source=byId('case-data');
  if (!source) return;
  const rows=JSON.parse(source.textContent);
  const stops=[...document.querySelectorAll('[data-stop]')];
  const policies=[...document.querySelectorAll('[data-policy]')];
  const marks=[...document.querySelectorAll('[data-moment]')];
  const lanes=[...document.querySelectorAll('[data-road]')];
  const format=new Intl.NumberFormat('en-US');
  const slider=byId('case-time');
  let stop=310,policy=1;
  function still() {
    for (const b of stops) b.setAttribute('aria-pressed',String(+b.dataset.stop===stop));
    for (const b of policies) b.setAttribute('aria-pressed',String(+b.dataset.policy===policy));
    const b=policies.find(b=>+b.dataset.policy===policy);
    const src='source/docs/figures/'+(stop===310?b.dataset.img:b.dataset.late)+'.png';
    const img=byId('case-image');
    img.src=src;
    img.alt='第 '+stop+' 步，'+b.textContent+'，第 34,233 号居民，'+progressAt(rows[policy],stop).status;
    byId('case-link').href=src;
  }
  function seek(tick) {
    slider.value=tick;
    byId('case-value').textContent='第 '+format.format(tick)+' 步';
    slider.setAttribute('aria-valuetext',byId('case-value').textContent);
    for (const mark of marks) mark.setAttribute('aria-pressed',String(+mark.dataset.moment===tick));
    for (const lane of lanes) {
      const row=rows[+lane.dataset.road];
      const state=progressAt(row,tick);
      lane.querySelector('span').textContent=format.format(state.amount)+' / '+format.format(row.target);
      lane.querySelector('progress').value=state.amount;
      lane.querySelector('p').textContent=state.status;
    }
    if (tick===310 || tick===800) {stop=tick;still();}
  }
  for (const b of stops) b.addEventListener('click',()=>seek(+b.dataset.stop));
  for (const b of policies) b.addEventListener('click',()=>{policy=+b.dataset.policy;still();});
  for (const b of marks) b.addEventListener('click',()=>seek(+b.dataset.moment));
  slider.addEventListener('input',()=>seek(+slider.value));
  seek(310);
}
function player() {
  const film = byId('film');
  if (!film) return;
  const chapters = byId('chapters');
  const buttons = Array.from(chapters.querySelectorAll('button'));
  let active = null;
  const select = () => {
    const current = buttons.filter(button => Number(button.dataset.at) <= film.currentTime + .001).pop();
    if (!current || current === active) return;
    if (active) active.removeAttribute('aria-current');
    current.setAttribute('aria-current', 'true');
    active = current;
    if (!chapters.matches(':focus-within,:hover')) {
      const hi = current.offsetTop, lo = hi + current.offsetHeight;
      if (hi < chapters.scrollTop || lo > chapters.scrollTop + chapters.clientHeight)
        chapters.scrollTop = hi - chapters.clientHeight * .35;
    }
  };
  for (const button of buttons) button.addEventListener('click', () => {
    const time = Number(button.dataset.at);
    film.currentTime = time;
    film.play().catch(() => film.focus());
  });
  select();
  for (const name of ['timeupdate','seeked','loadedmetadata']) film.addEventListener(name,select);
  if (window.VTTCue && typeof film.addTextTrack === 'function') {
    const cues = JSON.parse(byId('cues').textContent);
    const track = film.addTextTrack('captions','简体中文','zh-CN');
    for (const c of cues) track.addCue(new VTTCue(c.start,c.end,c.text));
    track.mode = 'showing';
  }
}
function records() {
  const group = byId('suite'), query = byId('query');
  if (!group || !query) return;
  const rows = Array.from(document.querySelectorAll('details[data-suite]'));
  const filter = () => {
    const text = query.value.trim().toLowerCase();
    let visible = 0;
    for (const row of rows) {
      row.hidden = !(row.dataset.suite === group.value || !group.value) ||
        !row.textContent.toLowerCase().includes(text);
      if (!row.hidden) ++visible;
    }
    byId('shown').textContent = '显示 ' + visible + ' / ' + rows.length + ' 项';
  };
  group.addEventListener('change',filter);
  query.addEventListener('input',filter);
  filter();
}
// Read exact samples, including on the final arrival tick. Past the
// end of the shorter run the graph is empty and all passengers have arrived.
function queueAt(row,tick) {
  const idx=Math.min(tick,row.arrived.length-1);
  const {moving,waiting,fast,bypass,arrived}=row;
  return {moving:moving[idx],waiting:waiting[idx],fast:fast[idx],bypass:bypass[idx],
    street:waiting[idx]-fast[idx]-bypass[idx],arrived:arrived[idx]};
}
function crossingStats(row) {
  const total=values=>values.reduce((sum,x)=>sum+x,0);
  const people=row.arrived.at(-1),wait=total(row.waiting),move=total(row.moving);
  return {people,wait:wait/people,move:move/people,total:(wait+move)/people};
}
function crossings() {
  const data=byId('cross-data');
  if (!data) return;
  const rows=JSON.parse(data.textContent);
  const num=new Intl.NumberFormat('en-US');
  const n=x=>num.format(x);
  const by=x=>byId('cross-'+x);
  const slider=by('time'),plot=by('plot');
  const buttons=[...document.querySelectorAll('[data-cross]')];
  const base=crossingStats(rows.open);
  const maxTick=Math.ceil(Math.max(...Object.values(rows).map(row=>row.arrived.length-1))/100)*100;
  const limit=Math.ceil(Math.max(...Object.values(rows).map(row=>Math.max(...row.waiting)))/5000)*5000;
  const x=t=>900*t/maxTick;
  const y=k=>280*(1-k/limit);
  const path=values=>values.map((v,t)=>(t?'L':'M')+x(t).toFixed(2)+' '+y(v).toFixed(2)).join('');
  const area=values=>path(values)+'L'+x(values.length-1)+' 280L0 280Z';
  let selected='trunk';
  slider.max=maxTick;
  by('top').textContent=n(limit);
  by('mid').textContent=n(maxTick/2);
  by('end').textContent=n(maxTick)+' 步';
  const open=rows.open.waiting.slice();
  while (open.length<=maxTick) open.push(0);
  by('normal').setAttribute('d',path(open));
  function move() {
    const t=Number(slider.value),s=queueAt(rows[selected],t);
    const px=x(t);
    by('cursor').setAttribute('x1',px);
    by('cursor').setAttribute('x2',px);
    by('tick').textContent='第 '+n(t)+' 步';
    byId('fast-count').textContent=n(s.fast);
    byId('slow-count').textContent=n(s.bypass);
    byId('street-count').textContent=n(s.street);
    by('readout').textContent='等待 '+n(s.waiting)+' 人　移动 '+n(s.moving)+' 人　抵达 '+n(s.arrived)+' 人';
  }
  function choose(key) {
    selected=key;
    const row=rows[key];
    const stats=crossingStats(row);
    for (const button of buttons) button.setAttribute('aria-pressed',String(button.dataset.cross===key));
    by('log').href='source/docs/benchmarks/City/linked-'+key+'.txt';
    by('street').setAttribute('d',area(row.waiting));
    by('slow').setAttribute('d',area(row.fast.map((v,t)=>v+row.bypass[t])));
    by('quick').setAttribute('d',area(row.fast));
    for (const field of ['wait','move','total']) {
      const d=stats[field]-base[field];
      const label=document.createElement('small');
      label.textContent=key==='open'?'常开基准':(d>0?'多 ':d<0?'少 ':'')+Math.abs(d).toFixed(2)+' 步';
      by(field).replaceChildren(stats[field].toFixed(2)+' 步',label);
    }
    const d=row.arrived.length-rows.open.arrived.length;
    by('effect').textContent='最后一人在第 '+n(row.arrived.length-1)+' 步抵达'+
      (d?'，比常开'+(d<0?'早 ':'晚 ')+n(Math.abs(d))+' 步。':'。');
    move();
  }
  for (const button of buttons) button.addEventListener('click',()=>choose(button.dataset.cross));
  slider.addEventListener('input',move);
  function pick(event) {
    const r=plot.getBoundingClientRect();
    slider.value=Math.round((event.clientX-r.left)*maxTick/r.width);
    move();
  }
  plot.addEventListener('pointerdown',e=>{
    if (e.button!==0) return;
    plot.setPointerCapture(e.pointerId);
    pick(e);
  });
  plot.addEventListener('pointermove',e=>{if (plot.hasPointerCapture(e.pointerId)) pick(e);});
  choose(selected);
}
// A selected month can legitimately have no retained trace. Its measured
// maximum still appears in the plot, but we cannot infer a tick or stage.
function monthInfo(month) {
  const range='第 '+(month.end-29)+' 至 '+month.end+' 天';
  if (!month.worst) return {range,event:'本月最慢一步没有进入全年最慢的 24 步，未保留分阶段记录。'};
  const {index,stages}=month.worst;
  const day=Math.floor(index/6000)+1;
  const labels=['日历和名册','最后完成城市启动前的等待','该城交通','该城结算',
    '等待各城同步','地区运输','工序计量','乡镇通勤'];
  const longest=Math.max(...stages);
  const phase=labels[stages.indexOf(longest)];
  const part=month.max>0?(100*longest/month.max).toFixed(1):'0.0';
  const event='最慢时刻在第 '+day+' 天，日内步号 '+(index%6000)+'。'+phase+'用时 '+
    longest.toFixed(3)+' 毫秒，占该步的 '+part+'%。';
  return {range,event,day,phase,longest};
}
function yearStudy() {
  const by=k=>byId('year-'+k);
  if (!by('data')) return;
  const experiments=JSON.parse(by('data').textContent);
  const select=by('case'),bars=by('bars');
  for (const {name,label} of experiments) select.add(new Option(label,name));
  const peak=Math.max(12.5,...experiments.flatMap(x=>x.months.map(m=>m.max)));
  const scale=Math.ceil((peak*1.08)/2.5)*2.5;
  by('peak').textContent=scale.toFixed(1);
  by('rule').style.bottom=100*12.5/scale+'%';
  const buttons=[];
  let dataset,slowest;
  function inspect(i) {
    const month=dataset.months[i];
    for (const [j,b] of buttons.entries()) {
      b.setAttribute('aria-pressed',String(i===j));
      b.tabIndex=i===j?0:-1;
    }
    const {range,event}=monthInfo(month);
    by('days').textContent=range;
    by('mean').textContent=month.mean.toFixed(4)+' 毫秒';
    by('max').textContent=month.max.toFixed(4)+' 毫秒';
    by('over').textContent=month.over.toLocaleString('en-US')+' 步';
    by('working').textContent=(month.working/2**30).toFixed(3)+' GiB';
    by('event').textContent=event;
  }
  for (let i=0;i<12;++i) {
    const button=document.createElement('button');
    button.type='button';
    const bar=document.createElement('i'),number=document.createElement('span');
    number.textContent=String(i+1);
    button.append(bar,number);
    button.addEventListener('click',()=>inspect(i));
    button.addEventListener('keydown',e=>{
      const target={ArrowLeft:(i+11)%12,ArrowRight:(i+1)%12,Home:0,End:11}[e.key];
      if (typeof target!=='number') return;
      e.preventDefault();
      inspect(target);
      buttons[target].focus();
    });
    buttons.push(button);
    bars.append(button);
  }
  function choose() {
    dataset=experiments[select.selectedIndex];
    const worst=Math.max(...dataset.months.map(m=>m.max));
    slowest=dataset.months.findIndex(m=>m.max===worst);
    for (const [i,month] of dataset.months.entries()) {
      const b=buttons[i];
      b.title='第 '+(i+1)+' 月，最慢 '+month.max.toFixed(4)+' 毫秒，超预算 '+month.over+' 步';
      b.setAttribute('aria-label',b.title);
      b.firstElementChild.style.height=(100*month.max/scale)+'%';
      b.classList.toggle('late',month.over>0);
    }
    by('link').href='source/docs/benchmarks/Year/'+dataset.name+'.txt';
    inspect(slowest);
  }
  by('worst').addEventListener('click',()=>inspect(slowest));
  select.addEventListener('change',choose);
  select.selectedIndex=experiments.length-1;
  choose();
}
if (typeof document!=='undefined') {
  // Start with the article in view. Keep the reader's choice on resize.
  const contents=document.querySelector('.book aside details');
  if (contents && window.matchMedia('(max-width: 800px)').matches) contents.open=false;
  gallery();
  comparison();
  crossings();
  yearStudy();
  player();
  records();
}
if (typeof module!=='undefined') module.exports={progressAt,queueAt,crossingStats,monthInfo};
