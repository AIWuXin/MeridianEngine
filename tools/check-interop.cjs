#!/usr/bin/env node
// Validate both directions of the Windows / Linux handoff. A relay has
// TWO CRCs and THREE byte comparisons. Never collapse repeated keys.
'use strict';
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const read=file=>fs.readFileSync(file,'utf8').replace(/^\uFEFF/,'').replace(/\r/g,'');
function line(text) {
  const fields=new Map();
  for (const pair of text.trim().split(/\s+/)) {
    const match=/^([a-z0-9_]+)=([\w.\-]+)$/.exec(pair);
    assert(match,'unrecognized field '+pair);
    const [,key,value]=match;
    if (!fields.has(key)) fields.set(key,[]);
    fields.get(key).push(value);
  }
  const all=key=>fields.get(key)||[];
  const get=key=>{
    const found=all(key);
    assert.equal(found.length,1,'expected a single '+key);
    return found[0];
  };
  assert.equal(get('result'),'PASS');
  return {all,get};
}
const natural=value=>{
  assert(/^\d+$/.test(value) && Number.isSafeInteger(+value),'bad count '+value);
  return +value;
};
function report(text,rows,compact) {
  const records=text.trim().split(/\r?\n/).map(line);
  assert.equal(records.length,6);
  const [initial,gcc,clang,relay,windows,end]=records;
  const modes=[compact?'write-compact':'write','relay','verify','relay','verify'];
  const names=['msvc','gcc','clang','clang','msvc'];
  const content=initial.get('content');
  assert(/^\d+$/.test(content));
  for (const [i,r] of records.slice(0,5).entries()) {
    const settings={compiler:names[i],mode:modes[i],rows,content,cities:4,seed:464384013,
      workshops:1,local:1,basins:1,capital:1,regions:rows===30000000?2:1};
    for (const [k,v] of Object.entries(settings)) assert.equal(r.get(k),String(v),k);
    assert(+r.get('elapsed_ms')>0 && Number.isFinite(+r.get('elapsed_ms')));
  }
  assert.equal(initial.get('emitted_tick'),'310');
  assert.equal(end.get('readers'),'4');
  const identical=natural(end.get('identical_physical'));
  assert(identical===0 || identical===1);
  const digest=end.get('digest');
  assert(/^\d+$/.test(digest));
  const bytes=natural(end.get('final_equal'));
  assert(bytes>0);
  const decode=[0,0],active=[0,0];
  for (const [a,b] of [[gcc,clang],[relay,windows]]) {
    assert.equal(a.get('emitted_tick'),'3150');
    assert.equal(a.all('crc32c').length,2);
    assert.equal(a.all('crc32c')[0],initial.get('crc32c'),'morning CRC');
    assert.equal(a.all('crc32c')[1],b.get('crc32c'),'return CRC');
    for (const [idx,r] of [a,b].entries()) {
      assert.equal(natural(r.get('return_leg')),idx);
      assert.equal(r.get('read_tick'),idx?'3150':'310');
      const physical=natural((idx?a:initial).get('bytes'));
      assert(physical>0);
      assert.equal(natural(r.get('compact')),+compact);
      if (compact) assert.equal(natural(r.get('physical_bytes')),physical);
      const checked=r.all('byte_equal').map(natural);
      assert.equal(checked.length,3);
      assert.equal(checked[0],checked[1],'read and re-encoded checkpoint');
      assert(checked[0]>0);
      if (!compact) assert.equal(checked[0],physical);
      assert.equal(checked[2],bytes,'day-end canonical bytes');
      assert.equal(natural(r.get('final_equal')),bytes);
      assert.equal(r.get('digest'),digest,'day-end audit');
      const travelers=natural(r.get('street_active'));
      assert(travelers>0 && travelers<=40000);
      if (decode[idx]) {
        assert.equal(checked[0],decode[idx],'canonical length across compilers');
        assert.equal(travelers,active[idx],'traveler count across compilers');
      }
      decode[idx]=checked[0];
      active[idx]=travelers;
    }
  }
  assert.equal(gcc.all('crc32c')[1],relay.all('crc32c')[1]);
  if (identical) assert.equal(gcc.get('bytes'),relay.get('bytes'));
  return {rows,compact,identical,digest,bytes,active,decode};
}
function checkInterop(root,meet=true) {
  const logs=[
    report(read(path.join(root,'Interop/1200k-raw.txt')),1200000,false),
    report(read(path.join(root,'Interop/30000k-compact.txt')),30000000,true)
  ];
  if (meet) for (const name of ['capital-view','capital-uhd']) {
    const run=read(path.join(root,'Capital',name+'.txt'));
    const lines=run.split('\n').filter(s=>s.startsWith('mode=paced '));
    assert.equal(lines.length,1);
    const digest=lines[0].match(/\bdigest=(\d+)\b/);
    assert(digest,'missing audit in '+name);
    assert.equal(digest[1],logs[1].digest,'world replay '+name);
    const last=run.match(/^reference_bytes tick_110=\d+ tick_6000=(\d+) result=PASS$/m);
    assert(last,'missing final reference '+name);
    assert.equal(natural(last[1]),logs[1].bytes);
  }
  return logs;
}
function checkFile(file) {
  const text=read(file);
  const initial=line(text.trim().split('\n',1)[0]);
  const rows=natural(initial.get('rows'));
  assert([1200000,30000000].includes(rows),'unexpected population');
  return report(text,rows,initial.get('mode')==='write-compact');
}
if (require.main===module) {
  const [, ,root,...extra]=process.argv;
  assert(root && !extra.length,'node tools/check-interop.cjs <log or results directory>');
  if (fs.statSync(root).isDirectory()) {
    const logs=checkInterop(root);
    console.log('cross_build_cases='+logs.length+' readers=8 paced_runs=2 result=PASS');
  } else {
    const {bytes,digest}=checkFile(root);
    console.log('readers=4 final_equal='+bytes+' digest='+digest+' result=PASS');
  }
}
module.exports={report,checkInterop,checkFile};
