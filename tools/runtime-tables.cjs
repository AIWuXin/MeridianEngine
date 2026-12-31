#!/usr/bin/env node
// Build readable measurements directly from checked, archived .sslog files.
'use strict';
const fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict');
const {readGroup,checkGroup,parse}=require('./check-ss.cjs');
const root=path.join(__dirname,'../docs/benchmarks/Runtime');
const raw=name=>path.join(root,'raw',name+'.sslog');
const link=n=>'['+n+'](raw/'+n+'.sslog)';
function load(name) {
  const entries=readGroup(raw(name));
  const checked=checkGroup(entries,name);
  return entries.map(({raw,info},i)=>({info,d:parse(raw),r:checked[i]}));
}
function fmt(n,k=2) {
  assert(Number.isFinite(+n),'bad measurement '+n);
  return Number(n).toFixed(k);
}
const sum=a=>a.reduce((n,v)=>n+Number(v),0);
const minimum=values=>Math.min(...values.map(Number));
const mean=values=>sum(values)/values.length;
const rate=rows=>1000*sum(rows.map(x=>x.r.steps))/sum(rows.map(x=>x.d.row('advance_steps=').advance_wall_ms));
function chart(title,series,min,max,threshold) {
  const width=964,height=330,x=70,y=65,w=850,h=206,n=series[0].values.length;
  const project=v=>y+h*(1-(v-min)/(max-min));
  const xpos=i=>x+w*i/(n-1);
  const items=['<svg xmlns="http://www.w3.org/2000/svg" width="'+width+'" height="'+height+
    '" viewBox="0 0 964 330" font-family="Segoe UI, Microsoft YaHei, sans-serif" font-size="13">',
    '<title>'+title+'</title><rect width="100%" height="100%" fill="#faf8ef" rx="12"/>'];
  const add=(a,b,label,attr='')=>items.push('<text fill="#12344a" x="'+a+'" y="'+b+'" '+attr+'>'+label+'</text>');
  add(x,34,title,'font-size="19" font-weight="bold"');
  for(let j=0;j<=4;++j) {
    const v=min+(max-min)*j/4;
    items.push('<path stroke="#d5e0dc" d="M'+x+' '+project(v)+'h'+w+'"/>');
    add(x-10,project(v)+4,v,'text-anchor="end"');
  }
  if(threshold>=min && threshold<=max) {
    items.push('<path stroke="#922e34" stroke-width="1.6" stroke-dasharray="6 4" d="M'+x+' '+project(threshold)+'h'+w+'"/>');
  }
  for(let i=0;i<n;i++)add(xpos(i),y+h+21,(i+1)*(n===12?30:1),'text-anchor="middle"');
  for(const [j,line] of series.entries()) {
    assert(line.values.length===n && line.values.every(v=>v>=min && v<=max),'expand plot limits');
    const loc=i=>xpos(i)+','+project(line.values[i]);
    const dx=series.length>4?120:142;
    const legend=width-(series.length-j)*dx;
    items.push('<path fill="none" stroke="'+line.color+'" stroke-width="2.1" d="M'+line.values.map((_,i)=>loc(i)).join('L')+'"/>',
      '<rect x="'+legend+'" y="22" width="17" height="11" rx="2" fill="'+line.color+'"/>');
    add(legend+24,33,line.name);
    line.values.forEach((v,i)=>items.push('<circle r="3.6" fill="'+line.color+'" cx="'+xpos(i)+'" cy="'+project(v)+'"><title>'+
      line.name+' · '+(i+1)+' · '+fmt(v)+'</title></circle>'));
  }
  add(x,316,n===12?'横轴为每 30 天窗口的末日，纵轴为步/秒':'横轴为模拟日，纵轴为步/秒，虚线为 2000 步/秒');
  return items.join('\n')+'\n</svg>\n';
}
function summarize(labels) {
  const pairs=load('pairs');
  const ss=pairs.filter(x=>x.info.name.startsWith('ss-')),sdk=pairs.filter(x=>x.info.name.startsWith('runtime-'));
  assert(ss.length===5 && sdk.length===5);
  const diff=100*(rate(sdk)/rate(ss)-1);
  const years=['base-year','ss-year','sdk-year'].map(name=>{
    const [{d,r,info}]=load(name);
    const windows=d.all('ss_window_day=');
    assert(windows.length===12 && windows.every(w=>+w.steps===180000));
    return {name,d,r,info,windows};
  });
  assert(years.every(x=>x.r.digest===years[0].r.digest));
  const daily=labels.map(name=>{
    const [{d,r,info}]=load(name);
    const days=d.all('paced_day='),work=d.all('assignment_mode=');
    assert.equal(days.length,30);
    assert.equal(work.length,30);
    const rates=days.map(x=>+x.day_hz),commit=work.map(x=>+x.commit_ms);
    return {name,d,r,info,days,work,rates,pass:rates.filter(x=>x>=2000).length,
      min:minimum(rates),sum:sum(commit),peak:Math.max(...commit),unseen:work.filter(x=>+x.observed_ready_tick===0).length};
  });
  assert(daily.every(x=>x.r.digest===daily[0].r.digest));
  return {ss,sdk,diff,years,daily};
}
function generate(dir=root) {
  fs.mkdirSync(dir,{recursive:true});
  const labels=['base-separate','sdk-separate'];
  if(fs.existsSync(raw('sdk-detached')))labels.push('sdk-detached');
  if(fs.existsSync(raw('sdk-placed')))labels.push('sdk-placed');
  if(fs.existsSync(raw('sdk-owners')))labels.push('sdk-owners');
  const {ss,sdk,diff,years,daily}=summarize(labels);
  const md=[],line=s=>md.push(s||'');
  function table(headers,rows) {
    assert(rows.every(row=>row.length===headers.length));
    for (const row of [headers,headers.map((_,i)=>i?'---:':'---'),...rows]) line('| '+row.join(' | ')+' |');
    line();
  }
  line('# 运行时测量明细');
  line();
  line('由 [runtime-tables.cjs](../../../tools/runtime-tables.cjs) 从原始记录生成。时间为这台机器的实测值。持续吞吐统一用总步数除以总推进墙钟，表格四舍五入。');
  line();
  line('## 同构建的五对短测');
  line();
  line('每次 3000 万人、6000 步，交替先后顺序。原 SS 为 '+fmt(rate(ss))+'，公共运行时为 '+fmt(rate(sdk))+' 步/秒，相差 '+fmt(diff)+'%。[原始记录](raw/pairs.sslog)');
  line();
  table(['轮','先运行','原 SS 步/秒','公共运行时步/秒','原 SS 推进 ms','公共运行时推进 ms'],
    ss.map((v,i)=>[i+1,v.info.utc<sdk[i].info.utc?'原 SS':'运行时',fmt(v.r.hz),fmt(sdk[i].r.hz),
      fmt(v.d.row('advance_steps=').advance_wall_ms),fmt(sdk[i].d.row('advance_steps=').advance_wall_ms)]));
  line('## 360 天无画面');
  line();
  line('三次均为 3000 万人口，8 路含 6 路乡镇，grain 8，flags 37。base 是独立构建的 c294ee3，ss 与 sdk 属同一构建。整项时间包括初始化、存读档和终审。');
  line();
  table(['记录','初始化 ms','推进 s','保存 ms','恢复 ms','终审 ms','整项 s','峰值 MiB','步/秒','最慢窗口'],
    years.map(({name,d,r,info,windows})=>[link(name),fmt(d.row('initialize_ms=').initialize_ms),fmt(d.row('advance_steps=').advance_wall_ms/1000,3),
      fmt(d.row('save_ms=').save_ms),fmt(d.row('load_ms=').load_ms),fmt(d.row('audit_ms=').audit_ms),fmt(info.wall),
      fmt(info.peakBytes/1048576,1),fmt(r.hz),fmt(minimum(windows.map(x=>x.steps_per_s)))]));
  const colors=['#738598','#c85d30','#05776c','#4e46ab','#1456af'];
  fs.writeFileSync(path.join(dir,'year.svg'),chart('3000 万人口 · 连续 360 天',
    years.map((x,i)=>({name:['0.3.0','原 SS','公共运行时'][i],color:colors[i],values:x.windows.map(w=>+w.steps_per_s)})),2000,4000,2000));
  line('![三个年度的逐月推进吞吐](year.svg)');
  line();
  table(['末日','基线步/秒','原 SS 步/秒','SDK 步/秒','SDK 总墙钟 ms','SDK 峰值步长 ms','SDK 末尾积压 ms'],
    years[2].windows.map((w,i)=>[w.ss_window_day,...years.map(j=>fmt(j.windows[i].steps_per_s)),fmt(w.wall_ms),
      fmt(w.step_max_ms,3),fmt(w.backlog_end_ms,3)]));
  line('每阶段名保留原始输出拼写。primary_chain 为主链。settlement_span 与主链重叠，settlement_phase 为主链完成至汇合返回的时间，含调度收尾。阶段值不可重复相加。');
  line();
  const samples=(name,s)=>[name,s.n,...['mean_ms','p50_ms','p95_ms','p99_ms','max_ms'].map(k=>fmt(s[k],5))];
  const head=['阶段','样本','均值 ms','P50 ms','P95 ms','P99 ms','峰值 ms'];
  table(head,['all_ticks','roster_phase','cities_phase','regions_phase','workshop_phase','primary_chain','settlement_span','settlement_phase']
    .map(name=>samples(name,years[2].d.row(name+' '))));
  line('## D3D11 离屏与后台保存');
  line();
  const runs=['base-flight','sdk-flight',...labels].map(name=>({name,...load(name)[0]}));
  table(['记录','步/秒','含排空','帧','漏帧','重复帧','推进 s','整项 s','峰值 MiB'],runs.map(({name,d,r,info})=>{
    const p=d.row('paced_ticks=');
    return [link(name),fmt(r.hz),fmt(p.with_save_drain_hz),p.frames,r.missed,p.repeat_frames,fmt(p.advance_ms/1000,3),
      fmt(info.wall),fmt(info.peakBytes/1048576,1)];
  }));
  line('整项含独立单路参照与大档逐字节比较。输入延迟自请求到 GPU 等待返回。最后一次保存若在模拟结束前完成，排空仍包括显示线程收尾。');
  line();
  table(['记录','初始化 ms','冻结 ms','保存完成 ms','写入字节','恢复 ms','核对 ms','保存期间最长步 ms','最长帧 ms'],
    runs.map(({name,d})=>{
      const c=d.row('checkpoint_byte_equal='),r=d.row('recovery_ms=');
      return [link(name),fmt(d.row('paced_ticks=').initialize_ms),fmt(c.capture_ms),fmt(c.finish_seen_ms),c.physical_bytes,
        r.recovery_ms?fmt(r.recovery_ms):'未分列',r.validation_ms?fmt(r.validation_ms):'未分列',
        fmt(d.row('ticks_during_save ').max_ms,3),fmt(d.row('frames_during_save ').max_ms,3)];
    }));
  for(const {name,d} of runs.filter(x=>x.r.runtime)) {
    line('### '+name);line();
    table(head,['paced_engine','paced_publication','paced_record','paced_submit_to_wait','paced_frame','input_to_render','paced_deadline_lag']
      .map(key=>samples(key,d.row(key+' '))));
  }
  line('## 每日全员分配');
  line();
  line('每轮 30 个独立日界，每日重建 1.2 亿个志愿，完成 61,677,836 次申请。检查全部资源、优先级、分配与拒绝。最后一天终审单列。分配结果没有写回城市。');
  line();
  const max=Math.max(2500,Math.ceil(Math.max(...daily.flatMap(item=>item.rates))/500)*500);
  const low=Math.min(1500,Math.floor(Math.min(...daily.flatMap(item=>item.rates))/500)*500);
  fs.writeFileSync(path.join(dir,'daily.svg'),chart('每日 3000 万人重新竞争名额',
    daily.map((x,i)=>({name:{'base-separate':'0.3.0','sdk-separate':'SDK 原布局',
      'sdk-detached':'SDK 新布局','sdk-placed':'三方分核','sdk-owners':'双线程分核'}[x.name],color:colors[i],values:x.rates})),low,max,2000));
  line('![每日分配的实际速度](daily.svg)');
  line();
  table(['记录','平均步/秒','达标天','最慢步/秒','日界未观察到就绪','等待合计 ms','最长等待 ms','末日终审 ms','2400 目标末尾滞后 ms'],
    daily.map(x=>[link(x.name),fmt(x.r.hz),x.pass,fmt(x.min),x.unseen,fmt(x.sum),fmt(x.peak),
      fmt(x.d.last.final_allocation_audit_ms),fmt(x.days.at(-1).day_end_lag_ms)]));
  line('未观察到就绪指主线程到日界前没有读到就绪标记。等待为日界 commit 调用直至交付，含清空待办、等待工作线程和交接时间。所有申请在每个日界清空。日程滞后相对 2400 步/秒的目标计算，持续到结束时列出实际余量。');
  line();
  table(['记录','生成均值 ms','求解均值 ms','前 29 日核验均值 ms','并发工作均值 ms','模拟均值 ms','发布均值 ms','单日求解最大 ms'],
    daily.map(x=>[link(x.name),fmt(mean(x.work.map(y=>y.setup_ms))),fmt(mean(x.work.map(y=>y.compute_ms))),
      fmt(mean(x.work.slice(0,-1).map(y=>y.worker_audit_ms))),fmt(mean(x.work.map(y=>y.worker_ms))),
      fmt(mean(x.days.map(y=>y.day_engine_ms))),fmt(mean(x.days.map(y=>y.day_publication_ms))),
      fmt(Math.max(...x.work.map(y=>+y.compute_ms)))]));
  line('下表每种布局分别给出当天步/秒、交付等待和日程滞后，时间为毫秒。');
  line();
  for(let j=0;j<daily.length;j+=3) {
    const batch=daily.slice(j,j+3);
    table(['日',...batch.flatMap(x=>[x.name,'等待','滞后'])],batch[0].days.map((v,i)=>[i+1,
      ...batch.flatMap(x=>[fmt(x.rates[i]),fmt(x.work[i].commit_ms,3),fmt(x.days[i].day_end_lag_ms,1)])]));
  }
  if(fs.existsSync(raw('cutoffs'))) {
    const records=load('cutoffs').filter(r=>r.info.name.startsWith('cutoff'));
    line('## 名额分配隔离对照');
    line();
    line('两种布局交替运行，每次均使用四路生成、单路求解，以下为毫秒。[逐条对照和五对计时](raw/cutoffs.sslog)');
    line();
    table(['轮','布局','生成','求解','生成加求解','终审'],records.map(({info,d})=>[info.name.split('-')[1],
      info.name.startsWith('cutoff5')?'原':'新',...['setup_ms','solve_ms','setup_plus_solve_ms','allocation_audit_ms'].map(k=>fmt(d.last[k]))]));
  }
  fs.writeFileSync(path.join(dir,'MEASUREMENTS.md'),md.join('\n').trimEnd()+'\n');
}
if(require.main===module)generate(process.argv[2] || root);
module.exports={summarize,generate};
