#!/usr/bin/env node
'use strict';
// Diagnostic trials only. The extra clocks and processor restrictions
// change execution costs. Never feed these runs to the release tier test.
const assert=require('node:assert/strict');
const path=require('node:path');
const ss=require('./check-ss.cjs');
const folder=path.resolve(__dirname,'../docs/benchmarks/Temporal');
const reference=ss.parse(ss.readGroup(path.join(folder,'raw/v040-year.sslog'))[0].raw);
const num=x=>{
  const value=Number(x);
  assert.ok(x!=null && x!=='' && Number.isFinite(value) && value>=0,'invalid counter '+x);
  return value;
};
function close(x,y) {
  assert.ok(Math.abs(num(x)-num(y))<.002,x+' vs '+y);
}
const sum=(rows,key)=>rows.reduce((total,row)=>total+num(row[key]),0);
function analyze({info,raw}) {
  assert.equal(info.program,'combined');
  assert.equal(info.exit,0);
  assert.equal(info.dirty,true,'diagnostic build expected');
  const data=ss.parse(raw);
  const h=data.row('combined '),layout=data.row('diagnostic='),total=data.row('temporal_steps=');
  assert.equal(h.rows,'30000000');
  assert.equal(h.seed,'464384013');
  assert.equal(h.days,'360');
  assert.equal(h.reload,'1');
  assert.equal(layout.timed,'1');
  assert.ok(info.args.includes(' --tail-detail '));
  const mode=num(layout.lane_mode);
  assert.equal(info.args.includes(' --fixed-cores '+mode+' '),mode!==0);
  const masks=layout.masks.split(',').filter(Boolean).map(BigInt);
  assert.equal(masks.length,+h.lanes);
  for (const [i,mask] of masks.entries()) {
    assert.ok(mask>0n);
    if (mode&(i<+h.main_lanes?1:2)) assert.equal(mask&(mask-1n),0n);
  }
  assert.equal(total.result,'PASS');
  assert.equal(+total.temporal_steps,2160000);
  ss.equalRun(data,reference);
  const windows=data.all('temporal_day='),phases=data.all('cumulative_day=');
  const tails=raw.split(/^tail_day=/m).slice(1);
  assert.deepEqual([windows.length,phases.length,tails.length],[12,12,12]);
  const days=windows.map((win,i)=>{
    const phase=phases[i],log=ss.parse('tail_day='+tails[i]),row=log.row('tail_day=');
    const cores=log.all('tail_core=');
    for (const end of [win.temporal_day,phase.cumulative_day,row.tail_day]) assert.equal(+end,30*(i+1));
    assert.equal(+win.steps,180000);
    close(win.steps_per_s,180000000/num(win.wall_ms));
    const phaseDelta=k=>num(phase[k])-(i?num(phases[i-1][k]):0);
    const names=['primary','town','wait','people','city','region','jobs'];
    const delta=Object.fromEntries(names.map(k=>[k,phaseDelta(k)]));
    const span=['initial_ms','issuing_ms','drain_ms','join_ms'].map(k=>num(row[k]));
    close(row.span_ms,span.reduce((a,b)=>a+b));
    assert.ok(+row.span_ms<=delta.town+.002 && delta.primary+delta.wait<=+win.wall_ms+.002);
    assert.ok(+row.final_ms>=+row.drain_ms && +row.final_cycles>0 && +row.work_cycles>=+row.final_cycles);
    assert.equal(sum(cores,'blocks'),+row.blocks);
    assert.equal(sum(cores,'cycles'),+row.work_cycles);
    assert.ok(sum(cores,'last_blocks')<=+row.windows);
    close(sum(cores,'drain_ms'),row.drain_ms);
    const coreCount=new Set(cores.map(c=>c.tail_core));
    assert.equal(coreCount.size,cores.length);
    return {day:+win.temporal_day,wall:+win.wall_ms,cpu:+win.cpu_ms,hostPct:+win.other_pct,
      active:win.cpu_ms/win.wall_ms,...delta,windows:+row.windows,blocks:+row.blocks,migrated:+row.migrations,
      start:span[0],issue:span[1],drain:span[2],join:span[3],maxDrain:+row.peak_drain_ms,
      workCycles:+row.work_cycles,aggregate:+row.aggregate_ms,finalMs:+row.final_ms,finalCycles:+row.final_cycles,
      byCore:cores.map(c=>({core:+c.tail_core,blocks:+c.blocks,final:+c.last_blocks,drain:+c.drain_ms}))};
  });
  const timers=data.row('phase_totals_ms=');
  close(sum(days,'wall'),total.advance_wall_ms);
  close(sum(days,'cpu'),total.advance_cpu_ms);
  close(sum(days,'wait'),timers.tail_wait);
  close(sum(days,'town'),timers.town);
  close(sum(days,'primary'),timers.primary);
  const work=data.row('window_exec=');
  assert.equal(sum(days,'blocks'),+work.town_blocks);
  assert.equal(sum(days,'windows'),+work.ranges);
  return {label:info.name,args:info.args,mode,masks:layout.masks,days};
}
function aggregate(rows) {
  const n=k=>sum(rows,k);
  const costs=['wall','cpu','primary','town','wait','issue','drain','join','aggregate','finalMs'];
  return {from:rows[0].day-29,to:rows.at(-1).day,avgActive:n('cpu')/n('wall'),
    ...Object.fromEntries(costs.map(k=>[k,+(n(k)/1000).toFixed(4)])),
    workCycles:n('workCycles'),finalCycles:n('finalCycles'),blocks:n('blocks'),migrated:n('migrated')};
}
// Layout screening deliberately uses shorter intervals with no checkpoint.
// Compare both passes in acquisition order. Never assign a performance tier.
const screening=[["original",0],
  ["pinned",1],
  ["split",2],
  ["split-ideal",3],
  ["mask-ideal",4],
  ["ideal",5],
  ["spare-core",6,18],
  ["main-pinned",7],
  ["town-pinned",8],
  ["physical",2,14],
  ["less",2,18],
  ["grain4",0,20,4],
  ["grain16",0,20,16],
  ["w192",0,20,8,192]];
function screen(entries) {
  assert.equal(entries.length,2*screening.length);
  const seen=new Set(),records=[],original=ss.parse(entries[0].raw);
  const plan=[...screening,...screening.slice().reverse()];
  for (const [i,entry] of entries.entries()) {
    const [name,mode,lanes=20,grain=8,width=256]=plan[i];
    const pass=1+Number(i>=screening.length),primary=mode===6?5:6,town=lanes-primary;
    const {info,raw}=entry,data=ss.parse(raw);
    assert.equal(info.program,'combined');
    assert.equal(info.dirty,true);
    assert.equal(info.exit,0);
    assert.equal(info.name,name+'-'+pass);
    const args='30000000 4 '+lanes+' 15 0 2 2 1 0 1 1 1 '+grain+' 37 '+town+
      (mode?' --cluster '+mode:' --physical-primary')+' --temporal 515815 '+width+' --runtime';
    assert.equal(info.args,args);
    assert.equal(info.revision,entries[0].info.revision);
    assert.equal(info.binary,entries[0].info.binary);
    const time=Date.parse(info.utc);
    assert.ok(Number.isFinite(time) && !seen.has(time) && (!i || time>Date.parse(entries[i-1].info.utc)));
    seen.add(time);
    const h=data.row('combined ');
    for (const [key,value] of Object.entries({seed:464384013,rows:30000000,cities:4,lanes,days:15,reload:0,
        grain,flags:37,main_lanes:primary,town_lanes:town,warmup_ticks:0})) assert.equal(h[key],String(value));
    const opt=data.row('temporal_mask=');
    assert.equal(opt.temporal_mask,'515815');
    assert.equal(+opt.max_width,width);
    if (mode) {
      const m=data.row('experiment=');
      assert.equal(+m.experiment,mode);
      const masks=m.masks.split(',').map(BigInt),ideal=m.ideal.split(',').map(BigInt);
      assert.equal(masks.length,lanes);
      assert.equal(ideal.length,lanes);
      assert.equal(+m.soft,Number([3,4,5].includes(mode)));
      if (+m.soft) assert.equal(new Set(ideal).size,lanes,'duplicate preferred processor');
      assert.ok(masks.every((v,k)=>v && (+m.soft?
        ideal[k]>0n && !(ideal[k]&(ideal[k]-1n)) && (ideal[k]&v)===ideal[k]:ideal[k]===0n)));
    } else assert.equal(data.row('layout=').layout,'1');
    ss.equalRun(data,original);
    const clocks=data.all('temporal_day='),phase=data.row('phase_totals_ms='),total=data.row('temporal_steps=');
    assert.equal(clocks.length,1);
    const [clock]=clocks;
    assert.equal(+clock.temporal_day,15);
    assert.equal(+clock.steps,90000);
    assert.equal(+total.temporal_steps,90000);
    assert.equal(total.result,'PASS');
    assert.equal(+total.checkpoint_excluded_ms,0);
    assert.equal(+data.last.visits,450000000);
    close(total.advance_wall_ms,clock.wall_ms);
    close(total.advance_cpu_ms,clock.cpu_ms);
    close(clock.steps_per_s,90000000/num(clock.wall_ms));
    close(total.advance_steps_per_s,clock.steps_per_s);
    const hz=+clock.steps_per_s;
    assert.ok(num(phase.primary)+num(phase.tail_wait)<=+clock.wall_ms+.002);
    records.push({name,pass,hz,cpu:+clock.cpu_ms,other:num(clock.other_pct),wait:num(phase.tail_wait),digest:data.row('audit_ms=').digest});
  }
  return screening.map(([name])=>{
    const rows=records.filter(x=>x.name===name);
    return {name,rates:rows.map(r=>r.hz),min:Math.min(...rows.map(r=>r.hz)),mean:sum(rows,'hz')/2,
      avgWait:sum(rows,'wait')/2,avgCPU:sum(rows,'cpu')/2,avgOther:sum(rows,'other')/2,digest:rows[0].digest};
  });
}
if (require.main===module) {
  const inputs=process.argv.slice(2);
  for (const file of inputs.length?inputs:['tail','cluster'].map(name=>path.join(folder,'experiments/'+name+'.txt'))) {
    const rows=ss.readGroup(file);
    if (!rows[0]?.info.args.includes(' --tail-detail ')) {
      for (const row of screen(rows)) console.log(JSON.stringify({diagnostic:'screen',...row}));
      continue;
    }
    for (const entry of rows) {
      const {label,mode,days}=analyze(entry);
      console.log(JSON.stringify({diagnostic:label,mode,seconds:[aggregate(days.slice(0,6)),aggregate(days.slice(6))]}));
    }
  }
}
module.exports={aggregate,analyze,screen};
