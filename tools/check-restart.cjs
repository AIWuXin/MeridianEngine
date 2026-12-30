#!/usr/bin/env node
// Keep 64-bit audit values as strings. Physical compact sizes must match
// within a handoff. Only logical bytes have to match across different writers.
'use strict';
const fs=require('node:fs');
const path=require('node:path');
const assert=require('node:assert/strict');
const read=f=>fs.readFileSync(f,'utf8').replace(/^\uFEFF/,'').trim().replace(/\r/g,'');
function fields(line) {
  const result={};
  for (const pair of line.split(/\s+/)) {
    const [key,value,extra]=pair.split('=');
    assert.equal(extra,undefined);
    assert(value && !Object.hasOwn(result,key),'invalid or repeated field '+key);
    result[key]=value;
  }
  return result;
}
const integral=(r,key)=>{
  assert(/^\d+$/.test(r[key]) && Number.isSafeInteger(+r[key]),'bad '+key);
  return +r[key];
};
const keys=['resumed_tick','active','queued','checkpoint_crc','suffix_crc','mid_equal','final_equal',
  'compared','waited','walked','last','digest'];
function compare(a,b,labels) {
  for (const key of labels) {
    assert(a[key]!==undefined && /^\d+$/.test(a[key]),key);
    assert.equal(a[key],b[key],key);
  }
}
function report(text,records=[]) {
  const lines=text.trim().replace(/\r/g,'').split('\n');
  assert.equal(lines.length,13);
  assert.equal(lines.pop(),'writers=3 readers=3 branches=2 compared_per_branch=1000000 mismatched_pair_rejected=1 result=PASS');
  const rows=lines.map(fields),order=['msvc','gcc','clang'];
  const fixed=196+8*512*512+512*512/8;
  const source=rows.slice(0,2);
  for (let i=0;i<3;++i) for (const j of [0,1]) {
    const w=rows[4*i+j],r=rows[4*i+j+2];
    assert.equal(w.compiler,order[i]);
    assert.equal(r.compiler,order[(i+1)%3]);
    assert.equal(w.mode,'write');
    assert.equal(r.mode,'resume');
    assert.equal(w.expanded,String(j));
    assert.equal(r.restart,String(j));
    assert.equal(w.compared,'1000000');
    assert.equal(w.resumed_tick,'400');
    const active=integral(w,'active');
    assert(active>0 && active<=500000 && integral(w,'queued')<=active);
    assert.equal(integral(w,'mid_equal'),fixed+500000*32+21*active);
    assert.equal(integral(w,'final_equal'),fixed+1000000*32);
    assert(integral(w,'checkpoint_compact')>0 && +w.checkpoint_compact<+w.mid_equal);
    assert(integral(w,'suffix')>0);
    assert.equal(w.queue_area,w.waited);
    assert.equal(w.moving_area,w.walked);
    compare(w,r,[...keys,'suffix','checkpoint_compact']);
    compare(w,source[j],keys);
  }
  for (const key of ['checkpoint_crc','suffix_crc','digest'])
    assert.notEqual(source[0][key],source[1][key],key);
  for (const text of records) {
    const paired=text.trim().split(/\r?\n/).filter(s=>s.startsWith('expanded=')).map(fields);
    assert.equal(paired.length,2);
    for (const i of [0,1]) compare(source[i],paired[i],keys);
  }
  return source;
}
function checkRestart(root) {
  const rows=['record-solo','record-parallel'].map(name=>read(path.join(root,'Recording',name+'.txt')));
  return report(read(path.join(root,'Interop/service-1000k.txt')),rows);
}
if (require.main===module) {
  const [, ,p]=process.argv;
  assert(p,'node tools/check-restart.cjs <log or results directory>');
  const all=fs.statSync(p).isDirectory();
  if (all) checkRestart(p);
  else report(read(p));
  console.log('service_readers=3 comparisons=6000000 workloads='+(all?2:0)+' result=PASS');
}
module.exports={report,checkRestart};
