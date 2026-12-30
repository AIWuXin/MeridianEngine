#!/usr/bin/env node
// Reconcile the selected slow ticks with the independent suffix replays.
// A timing difference alone never fails this test.
'use strict';
const fs=require('node:fs');
const path=require('node:path');
const assert=require('node:assert/strict');
const {verify,matrix}=require('./check-results.cjs');
const read=f=>fs.readFileSync(f,'utf8').replace(/^\uFEFF/,'').replace(/\r/g,'');
function num(s) {
  assert(/^\d+$/.test(s) && Number.isSafeInteger(+s),'invalid integer '+s);
  return +s;
}
function rows(data) {
  return data.trim().split(/\r?\n/).map(line=>{
    const row=Object.create(null);
    for (const item of line.matchAll(/(?:^|\s)(\w+)=([^\s]+)/g)) {
      assert(!Object.hasOwn(row,item[1]),'duplicate '+item[1]);
      row[item[1]]=item[2];
    }
    row.label=line.split(' ')[0];
    return row;
  });
}
function report(annual,replay) {
  const src=rows(annual),all=rows(replay);
  const header=all[0],end=all.at(-1);
  assert.equal(header.label,'revisit');
  assert.equal(end.result,'PASS');
  const layout=num(header.layout);
  assert(layout<=2);
  const which=['year-local','year-basins','year-capital'][layout];
  const job=matrix(path.join(__dirname,'bench.ps1')).get('Year').find(j=>j.name===which);
  const records=new Map();
  verify(job,annual.replace(/\r/g,''),records);
  const audit=records.get(which).marks.world;
  for (const key of ['seed','lanes','rows','days']) assert.equal(header[key],src[0][key],key);
  assert.equal(header.seed,'464384013');
  const start=num(header.start),finish=num(header.end),n=finish-start;
  assert.equal(start,num(header.prefix)*6000);
  assert.equal(finish,num(header.days)*6000);
  assert(start>0 && n>0);
  assert(num(header.alternate)>0 && +header.alternate<=32 && header.alternate!==header.lanes);
  const selected=src.filter(r=>r.slow_tick && +r.slow_tick>=start)
    .sort((a,b)=>+a.slow_tick- +b.slow_tick);
  assert.equal(num(header.probes),selected.length);
  assert(selected.length);
  const one=f=>{
    const selected=all.filter(f);
    assert.equal(selected.length,1);
    return selected[0];
  };
  const checkpoint=one(r=>r.checkpoint!==undefined);
  assert.equal(num(checkpoint.checkpoint),start);
  assert(num(checkpoint.bytes)>0 && num(end.final_bytes)>0);
  assert.equal(num(one(r=>r.label==='prefix').n),start);
  assert.equal(end.trials,'3');
  assert.equal(num(end.compared_steps),2*n);
  assert.equal(end.digest,audit);
  assert.equal(all.filter(r=>r.probe!==undefined).length,selected.length*3);
  const points=selected.map(r=>({tick:+r.slow_tick,original:+r.elapsed_ms,elapsed:[]}));
  const loads=['rural_queued','rural_moving','regional_active','urban_queued','urban_moving'];
  const trials=[];
  for (const id of ['0','1','2']) {
    const sample=one(r=>r.label==='window_'+id);
    const summary=one(r=>r.trial===id);
    const worst=one(r=>r.worst===id);
    const probes=all.filter(r=>r.probe===id);
    assert.equal(summary.lanes,id==='2'?header.alternate:header.lanes);
    assert.equal(num(summary.compared_steps),id==='0'?0:n);
    assert.equal(num(sample.n),n);
    assert.equal(summary.digest,audit);
    assert.equal(num(sample.worst_index)+start,num(worst.tick));
    assert.equal(worst.elapsed_ms,sample.max_ms);
    assert(num(summary.over)<=num(summary.late) && +summary.late<=n);
    assert(num(summary.overlap_with_first)<=Math.min(num(summary.over),trials[0]?.over||0));
    assert(num(summary.wakeups)>0 && Number.isFinite(+summary.peak_ms) &&
      +summary.final_ms>=0 && +summary.peak_ms>=+summary.final_ms);
    const quantiles=['p50_ms','p95_ms','p99_ms','max_ms'].map(k=>+sample[k]);
    assert(quantiles.every((v,i)=>Number.isFinite(v) && v>=(i?quantiles[i-1]:0)));
    assert(+sample.mean_ms>=0 && +sample.mean_ms<=+sample.max_ms);
    assert.equal(probes.length,selected.length);
    for (const p of [...probes,worst]) {
      const phases=['roster','cities','regional','work','settlement'].map(k=>+p[k]);
      assert(+p.elapsed_ms<=+sample.max_ms && phases.every(v=>v>=0) &&
        phases.reduce((a,b)=>a+b,0)<=+p.elapsed_ms+0.000006);
      num(p.main_work);
      for (const key of loads) num(p[key]);
    }
    for (const [i,p] of probes.entries()) {
      const point=points[i];
      assert.equal(num(p.tick),point.tick);
      const counts=loads.map(k=>num(p[k]));
      if (id==='0') point.counts=counts;
      else assert.deepEqual(counts,point.counts,'activity differs at '+p.tick);
      point.elapsed.push(+p.elapsed_ms);
    }
    assert.equal(num(summary.probe_over),probes.filter(p=>+p.elapsed_ms>12.5).length);
    if (id!=='0') {
      assert.equal(one(r=>r.match_start===id).byte_equal,checkpoint.bytes);
      assert.equal(one(r=>r.match_end===id).byte_equal,end.final_bytes);
    }
    trials.push({lanes:+summary.lanes,over:+summary.over,repeat:+summary.overlap_with_first,
      probeOver:+summary.probe_over,p99:+sample.p99_ms,max:+sample.max_ms});
  }
  return {which,start,finish,points,trials,digest:audit,bytes:+end.final_bytes};
}
function checkRevisit(root) {
  const replay=read(path.join(root,'Revisit/year-local.txt'));
  const data=report(read(path.join(root,'Year/year-local.txt')),replay);
  const h=rows(replay)[0];
  const expected=['meridian_revisit',h.rows,h.layout,h.days,h.prefix,h.lanes,h.alternate,
    ...data.points.map(p=>p.tick)].join(' ');
  assert.equal(read(path.join(root,'Revisit/command.txt')).trim(),expected,'repeat command');
  assert.equal(data.which,'year-local');
  return data;
}
if (require.main===module) {
  const [, ,p,q,...extra]=process.argv;
  assert(p && !extra.length,'node tools/check-revisit.cjs <root> | <annual log> <replay log>');
  const data=q?report(read(p),read(q)):checkRevisit(p);
  const worst=data.points.reduce((a,b)=>a.original>b.original?a:b);
  console.log('profile='+data.which+' probes='+data.points.length+' compared_steps='+
    2*(data.finish-data.start)+' worst_tick='+worst.tick+' source_ms='+worst.original+
    ' repeat_ms='+worst.elapsed.join(',')+' final_bytes='+data.bytes+' result=PASS');
}
module.exports={report,checkRevisit};
