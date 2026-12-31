#!/usr/bin/env node
// Offline evidence checker. Reads Rivergate's own flat JSONL records and
// canonical binary archives. No engine installation or npm packages needed.
'use strict';
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const {createHash}=require('node:crypto');
const sha=data=>createHash('sha256').update(data).digest('hex');
const lines=data=>data.toString('utf8').trimEnd().split(/\r?\n/);
function readBranch(records,branch,work,version='0.5.0') {
  const closed=branch==='B';
  assert(closed || branch==='A');
  const states=records.filter(e=>e.module==='world');
  assert.deepEqual(states.map(e=>e.step),Array.from({length:58},(_,i)=>i+2),'missing boundary');
  let tick=2;
  for(const row of records) {
    assert.equal(row.v,version);
    assert.equal(row.scene,'rivergate');
    assert.equal(row.unit,'tick');
    assert.equal(row.seed,states[0].seed);
    assert.equal(row.step,tick,'event order');
    assert.equal(row.boundary,tick+1);
    assert(row.at===tick || row.at===tick+1);
    if(row.module==='world') {
      assert.equal(row.object,5);
      assert.equal(row.surface_revision,tick+1);
      assert.equal(row.bridge,!(closed && tick>=6 && tick<10));
      assert.equal(row.west_grain+row.east_grain+row.shipments+row.bread,64);
      assert.equal(row.wood+row.bread,64);
      tick++;
    }
  }
  const changes=records.filter(r=>r.module==='roads').map(e=>[e.object,e.reason,e.step,e.first]);
  assert.deepEqual(changes,closed?[[2,'closed',6,0],[2,'opened',10,1]]:[]);
  const tracked=records.filter(e=>e.object===5);
  const moments=reason=>tracked.filter(e=>e.reason===reason).map(e=>e.at);
  const route=tracked.filter(e=>e.reason==='admitted').map(e=>e.road);
  assert.deepEqual(route,closed?[1,4,5,6,3]:[1,2,3]);
  const arrived=closed?23:13,started=closed?Math.max(24,18+2*work):14;
  assert.deepEqual(moments('arrived'),[arrived]);
  assert.deepEqual(moments('received'),[arrived+1]);
  assert.deepEqual(moments('started'),[started]);
  assert.deepEqual(moments('completed'),[started+work]);
  const queued=records.filter(e=>e.reason==='queued').length;
  assert(queued>0);
  assert.equal(states.at(-1).bread,6);
  assert.equal(states.at(-1).shipments,0);
  assert.equal(states.at(-1).working_for,0);
  assert.equal(records.filter(e=>e.reason==='completed').length,6);
  return {branch,route,arrived,started,completed:started+work,queued,records:records.length};
}
function verify(dir,{window=false,rule=false,diagnostics=false}={}) {
  const read=file=>fs.readFileSync(path.join(dir,file));
  const json=file=>JSON.parse(read(file));
  const same=(x,y)=>assert(read(x).equals(read(y)),x+' != '+y);
  const stream=(file,at=0)=>lines(read(file)).filter(s=>JSON.parse(s).step>=at);
  const base='relocated/evidence/',variant='changed/evidence/';
  function branchPair(folder,ticks) {
    const branches=['A','B'].map(label=>{
      const summary=json(folder+label+'.json');
      assert.equal(summary.work_ticks,ticks);
      const events=stream(folder+label+'.jsonl').map(s=>JSON.parse(s));
      return {...readBranch(events,label,ticks),sha256:sha(read(folder+label+'.bin'))};
    });
    assert.notEqual(branches[0].sha256,branches[1].sha256);
    const s0=json(folder+'S0.json'),s1=json(folder+'S1.json');
    assert(s0.bridge && s0.boundary===2 && !s0.shipments);
    assert(!s1.bridge && s1.boundary===8 && s1.stage==='moving' && s1.road===4 && s1.shipments===6);
    for(const name of ['resumed','quiet','filtered'])same(folder+'B.bin',folder+name+'.bin');
    const resumed=stream(folder+'resumed.jsonl');
    assert.deepEqual(resumed,stream(folder+'B.jsonl',8));
    const fault=json(folder+'first-difference.json');
    for(const [file,absent] of [['missing','actual'],['extra','expected']]) {
      const gap=json(folder+file+'-prefix.json');
      assert.equal(gap.first_difference,2);
      assert.equal(gap[absent],null);
      assert.equal(gap.module,'world');
      assert.equal(gap.object,5);
      assert.equal(gap.recent_input,null);
      assert.equal(gap.recent_expected_input,null);
    }
    assert(!fault.equal && fault.first_difference===6 && fault.module==='roads' && fault.object===2);
    assert.equal(fault.recent_expected_input.input,'6 2 capacity 2 0');
    assert.equal(fault.recent_input.input,'6 2 capacity 2 2');
    return {work_ticks:ticks,branches,resumed_records:resumed.length};
  }
  const result={default:branchPair(base,4)};
  if(window) {
    result.windows={};
    for(const name of ['A','B','restored']) {
      const prefix='window-'+name+'/',restored=name==='restored',branch=name==='A'?'A':'B';
      const record=json(prefix+'window.json');
      assert.equal(record.version,'0.5.0');
      assert(record.result==='PASS' && record.resumed===restored && record.paused_round_trip && record.wheel_and_drag);
      assert(record.picked===5 && record.step===60 && record.fps>0 && record.input_handler_to_present.n>0);
      const frames=lines(read(prefix+'frames.csv')).slice(1).map(line=>line.split(',').map(Number));
      assert.equal(frames.length,record.render_present.n);
      assert.equal(frames.filter(f=>f[7]>0).length,record.input_handler_to_present.n);
      const trip=frames.filter(f=>f[1]===8 && f[4]===1);
      const high=trip.findIndex(f=>f[3]>17);
      assert(high>0 && trip.slice(high).some(f=>f[3]===0),'no continuous return');
      assert(trip.every(f=>f[2]===5 && Number.isFinite(f[3])));
      assert(new Set(trip.map(f=>f[3])).size>20,'missing zoom stages');
      assert(frames.every((f,i)=>f[0]===i && f[6]>=0 && (!i || (f[5]>0 && f[1]>=frames[i-1][1]))));
      for(const f of [restored?'02-restored':'02-street','03-planet','04-return','07-finish']) {
        const bytes=read(prefix+f+'.png');
        assert.equal(bytes.toString('ascii',1,4),'PNG');
        assert.deepEqual([bytes.readUInt32BE(16),bytes.readUInt32BE(20)],record.buffer);
      }
      same(base+branch+'.bin',prefix+'window.bin');
      if(branch==='B')same(base+'S1.bin',prefix+'S1.bin');
      if(!restored)same(prefix+'headless.bin',prefix+'window.bin');
      const visible=stream(prefix+'window.jsonl');
      assert.deepEqual(visible,stream(base+branch+'.jsonl',restored?8:2));
      result.windows[name]={...record,records:visible.length};
    }
    same('window-B/edit.bin','window-B/edit-replay.bin');
    const e=json('window-B/edit-replay.json');
    assert(e.object===11 && e.step===62 && e.stage==='moving' && e.shipments===1);
  }
  if(diagnostics) {
    const d=json('diagnostics/diagnostics.json');
    assert(d.pairs===5 && d.equal_archives===20 && d.result==='PASS');
    assert(d.samples.every(v=>v.elapsed_ms>0));
    result.diagnostics=d.stats;
  }
  if(rule) {
    result.changed=branchPair(variant,6);
    same('proof/sdk-before.txt','proof/sdk-after.txt');
    assert(lines(read('proof/sdk-after.txt')).length>50);
    assert.match(read('proof/incompatible.txt').toString(),/unsupported runtime archive or rules/);
    assert.notEqual(result.changed.branches[1].sha256,result.default.branches[1].sha256);
  }
  return {...result,result:'PASS'};
}
if(require.main===module) {
  assert(process.argv.length>=3,'node tools/check-runtime.cjs folder [--window] [--rule] [--diagnostics]');
  const flags=process.argv.slice(3);
  assert(flags.every(k=>['--window','--rule','--diagnostics'].includes(k)),'unknown flag');
  console.log(JSON.stringify(verify(process.argv[2],{window:flags.includes('--window'),rule:flags.includes('--rule'),
    diagnostics:flags.includes('--diagnostics')}),null,2));
}
module.exports={readBranch,verify};
