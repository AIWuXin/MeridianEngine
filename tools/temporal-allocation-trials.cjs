#!/usr/bin/env node
'use strict';
// Detached daily allocation experiments. Never part of a release tier.
const fs=require('node:fs');
const path=require('node:path');
const assert=require('node:assert/strict');
const ss=require('./check-ss.cjs');
const t=require('./check-temporal.cjs');
const {chronology}=require('./temporal-report.cjs');

function millis(values) {
  const {median,low,high}=t.describe(values.map(hz=>({hz})));
  return {values,median,low,high};
}
function inventory(entries,program) {
  chronology(entries);
  assert.equal(new Set(entries.map(e=>e.info.binary)).size,1);
  for (const {info} of entries) {
    assert.equal(info.program,program);
    assert.equal(info.dirty,true);
    assert.equal(info.revision,'ffd3723661164b0f0ede6685871d99fc7ce3fdaf');
    assert.match(info.binary,/^[0-9A-F]{64}$/);
    assert.ok(info.cpu>0 && info.peakBytes>0);
  }
}
function checkSeats(data) {
  assert.deepEqual(data.row('seats='),{seats:'27000000',proposals:'61677836',assigned:'27000000',
    unmatched:'3000000',displaced:'20827595',first_choice:'13136743',digest:'8532160628563337592'});
  assert.equal(data.all('seats=').length,1);
}
function compare(entries) {
  inventory(entries,'competition');
  assert.equal(entries.length,11);
  const rows=[];
  for (const [index,entry] of entries.entries()) {
    const data=t.checkRecord(entry);
    const round=Math.floor(index/2)+1;
    const staged=(index%2+round)%2===0;
    const method=index===10?6:staged?5:1;
    assert.equal(entry.info.name,index===10?'overlap-check':(staged?'overlap-':'sequential-')+round);
    assert.equal(entry.info.args,'30000000 4 '+method+' 1 131072 8');
    assert.deepEqual(data.row('competition '),{rows:'30000000',input_lanes:'4',method:String(method),
      scattered:'1',budget:'131072',order:'8',avx2:'1',sse2:'0',audit_pairs:'0',seed:'4242'});
    checkSeats(data);
    if (method===6) {
      assert.deepEqual(data.row('verified_slices='),{verified_slices:'471',verified_evictions:'20827595',verified_decisions:'61677836'});
      assert.deepEqual(data.row('compared_choices='),{compared_choices:'120000000',compared_offers:'61677836',final_rows:'30000000',differences:'0'});
      const audit=data.row('audit_lanes=');
      assert.equal(audit.audit_equal,'1');
      assert.equal(audit.audit_lanes,'4');
      assert.ok(+audit.worker_audit_ms>0);
      for (const prefix of ['verified_slices=','compared_choices=','audit_lanes=']) assert.equal(data.all(prefix).length,1);
      assert.equal(data.all('rejection_pair=').length,10);
      for (const [i,r] of data.all('rejection_pair=').entries()) {
        assert.equal(+r.rejection_pair,1+Math.floor(i/2));
        assert.equal(+r.extrema,(i+Math.floor(i/2))%2);
        assert.ok(+r.elapsed_ms>0);
        assert.equal(r.checked_rows,'30000000');
        assert.equal(r.checked_proposals,'61677836');
        assert.equal(r.checked_digest,'8532160628563337592');
      }
      continue;
    }
    assert.equal(data.all('setup_ms=').length,1);
    const l=data.row('setup_ms=');
    ss.samples(data.row('slices '),471);
    assert.equal(data.all('generation_ms=').length,Number(staged));
    const overlap=data.row('generation_ms=');
    const waiting=staged?+overlap.prefix_wait_ms:0;
    const generate=staged?+overlap.generation_ms:null;
    const combined=+l.setup_plus_solve_ms;
    assert.ok(Math.abs(+l.setup_ms+ +l.solve_ms-combined)<.000003);
    assert.ok(+l.setup_ms>0 && +l.solve_ms>0 && +l.allocation_audit_ms>0 && +l.reserved_bytes===595800580);
    assert.ok(!staged || (waiting>=0 && waiting<=+l.solve_ms && generate>0 && generate<=combined));
    rows.push({round,method,combined,generate,waiting,solve:+l.solve_ms,setup:+l.setup_ms,audit:+l.allocation_audit_ms,
      process:entry.info.wall,cpu:entry.info.cpu});
  }
  const summary=method=>millis(rows.filter(x=>x.method===method).map(x=>x.combined));
  return {rows,sequentialMs:summary(1),overlapMs:summary(5),differences:0};
}

function publications(entries) {
  inventory(entries,'competition');
  assert.equal(entries.length,27);
  const rows=[],proof=[];
  for (const [index,entry] of entries.entries()) {
    const round=Math.floor(index/4)+1;
    const check=index>=24;
    const order=check?9+index-24:round%2?8+index%4:11-index%4;
    assert.equal(entry.info.name,check?'check'+order:'order'+order+'-'+round);
    assert.equal(entry.info.args,'30000000 4 '+(check?4:1)+' 1 131072 '+order);
    const data=ss.parse(entry.raw);
    t.check(entry);
    checkSeats(data);
    const h=data.row('competition ');
    assert.equal(h.avx2,'1');
    if (check) {
      t.rejectionPairs(data);
      const p=data.row('pending_checks=');
      assert.equal(data.all('pending_checks=').length,1);
      assert.equal(p.deferred_enabled,order===10?'0':'1');
      assert.ok(Number.isInteger(+p.pending_checks) && +p.pending_checks>0 && +p.pending_checks<=470*32);
      assert.equal(+p.eager_updates,61677836+20827595);
      assert.equal(+p.deferred_updates,30000000+20827595+ +p.pending_checks);
      const {deferred_enabled,...counters}=p;
      if (proof.length) assert.deepEqual(counters,proof[0]);
      proof.push(counters);
    } else {
      const l=data.row('setup_ms=');
      assert.ok(+l.setup_ms>0 && +l.solve_ms>0 && +l.allocation_audit_ms>0 && +l.reserved_bytes===595800580);
      rows.push({round,order,combined:+l.setup_plus_solve_ms,solve:+l.solve_ms,setup:+l.setup_ms,
        audit:+l.allocation_audit_ms,process:entry.info.wall,cpu:entry.info.cpu});
    }
  }
  const methods=[8,9,10,11].map(order=>{
    const set=rows.filter(r=>r.order===order);
    return {order,solveMs:millis(set.map(x=>x.solve)),combinedMs:millis(set.map(x=>x.combined))};
  });
  return {methods,updates:proof[0],differences:0};
}

function controls(text,feed) {
  const expected=feed?[
    [4000,2,6,1,1],[80000,4,6,1,131072],[528000,4,6,0,257],
    [800000,4,6,1,3333],[800000,4,6,1,131072]
  ].map(args=>[...args,8]):[9,10,11].flatMap(order=>[
    [4000,2,4,1,1],[4000,2,4,0,31],[80000,4,4,1,32],[80000,4,4,1,33],
    [80000,4,4,1,127],[80000,4,4,0,3333],[528000,4,4,1,131072],
    [80000,4,2,1,1],[80000,4,3,1,1]
  ].map(args=>[...args,order]));
  const entries=text.trim().split(/\r?\n(?=competition )/);
  assert.equal(entries.length,expected.length);
  const oracle=new Map();
  for(const [i,raw] of entries.entries()) {
    const [n,lanes,method,scatter,budget,order]=expected[i],data=ss.parse(raw),h=data.row('competition ');
    assert.deepEqual(raw.match(/\bresult=\S+/g),['result=PASS']);
    assert.equal(data.lines.at(-1),'result=PASS');
    assert.deepEqual([+h.rows,+h.input_lanes,+h.method,+h.scattered,+h.budget,+h.order],expected[i]);
    assert.equal(h.seed,'4242');
    assert.equal(h.avx2,'1');
    const total=data.row('seats=');
    assert.equal(+total.assigned+ +total.unmatched,n);
    assert.ok(+total.proposals>=n && +total.proposals<=4*n && +total.displaced>0);
    const key=n+'/'+scatter;
    if (oracle.has(key)) assert.deepEqual(oracle.get(key),total);
    oracle.set(key,total);
    assert.deepEqual(data.row('compared_choices='),{compared_choices:String(4*n),compared_offers:total.proposals,
      final_rows:String(n),differences:'0'});
    if (method===3) assert.deepEqual(data.row('regenerated='),{regenerated:String(n),incomplete_rejected:'1'});
    if (method===4 || method===6) {
      const slices=Math.ceil(total.proposals/budget);
      assert.deepEqual(data.row('verified_slices='),{verified_slices:String(slices),verified_evictions:total.displaced,
        verified_decisions:total.proposals});
      if (method===4) {
        const p=data.row('pending_checks=');
        assert.ok(+p.pending_checks>=0 && +p.pending_checks<=(slices-1)*32);
        assert.equal(+p.eager_updates,+total.proposals+ +total.displaced);
        assert.equal(+p.deferred_updates,n+ +total.displaced+ +p.pending_checks);
        assert.equal(+p.deferred_enabled,Number(order!==10));
        if (budget===1) assert.ok(+p.deferred_updates>+p.eager_updates);
      }
    }
  }
  return entries.length;
}

function testGraphics(entries,days=3) {
  const full=days===30, width=48;
  assert.ok(full || days===3);
  inventory(entries,'observe');
  assert.equal(entries.length,full?4:10);
  const rows=[];
  const args=(mode,days=3,width=48,uncapped=false)=>'30000000 4 3 2 1 1 '+mode+' 1 1 1 1920 1 0 1 2400 11 7 8 37 '+days+' 60 4 131072 1 4 1 5 --serve-selection --temporal 515815 '+width+(uncapped?' --uncapped':'')+' --runtime';
  const median=values=>t.describe(values.map(hz=>({hz}))).median;
  let reference;
  for (const [index,entry] of entries.entries()) {
    const result=t.check(entry);
    const data=ss.parse(entry.raw);
    const round=Math.floor(index/2)+1,staged=(index%2+round)%2===0,method=staged?14:13;
    const uncapped=full && round===2;
    const suffix=full?(uncapped?'uncapped':'limited'):round;
    assert.equal(entry.info.name,(staged?'overlap-':'sequential-')+suffix);
    assert.equal(entry.info.args,args(method,days,width,uncapped));
    assert.equal(result.uncapped,uncapped);
    assert.equal(result.days,days);
    assert.equal(result.mask,515815);
    assert.equal(result.width,width);
    assert.ok(result.owners && result.steps===days*6000);
    assert.equal(result.digest,full?'16451950978913723183':'6004355870408743395');
    assert.equal(result.commits,135*days);
    const archive=data.row('reference_bytes ');
    assert.equal(archive.tick_110,full?'2373744391':'2373743403');
    assert.equal(archive['tick_'+result.steps],full?'2362106551':'2361957699');
    assert.equal(+data.row('limiter=').compared_boundaries,result.steps);
    const p=data.row('mode=paced ');
    assert.equal(data.row('observe ').placement,'5');
    assert.equal(p.target_ticks_hz,uncapped?'0':'2400');
    const state=[result.digest,data.row('reference_bytes '),data.row('display_commits='),data.row('observe ')];
    if (reference) assert.deepEqual(state,reference,'changed the simulated world or daily schedule');
    reference=state;
    const jobs=data.all('assignment_mode=');
    for (const line of jobs) {
      assert.equal(line.reserved_bytes,'595800580');
      assert.equal(line.proposed,'61677836');
      assert.equal(line.evicted,'20827595');
      assert.equal(line.slices,'471');
      assert.equal(line.block_avx2,'1');
      assert.equal(line.input_lanes,'4');
      assert.equal(line.assignment_mode,String(method));
      const g=+line.generation_ms,w=+line.prefix_wait_ms;
      assert.ok(w>=0 && g>=0 && g<+line.worker_ms && w<=+line.permit_and_overhead_ms+.00001);
      assert.ok(staged?g>0:g===0 && w===0);
    }
    const first=jobs[0],start=data.row('paced_day=');
    const average=k=>jobs.reduce((s,j)=>s+ +j[k],0)/days;
    rows.push({round,method,uncapped,firstDay:+start.day_wall_ms,rate:result.rate,min:result.min,
      start:+first.setup_ms,firstSolve:+first.compute_ms,firstAudit:+first.worker_audit_ms,
      generated:+first.generation_ms,blocked:+first.prefix_wait_ms,worker:+first.worker_ms,
      wait:result.waitMs,passed:result.at2000,p99:result.inputP99,dayEnd:result.committedP99,
      missed:result.dropped,reused:result.reused,frames:result.frames,tail:result.drainMs,
      finalAudit:result.finalAuditMs,worstWait:result.worstWaitMs,meanWorker:result.workerMs,
      meanGeneration:average('generation_ms'),meanBlocked:average('prefix_wait_ms'),
      meanSetup:average('setup_ms'),meanCompute:average('compute_ms'),meanAudit:average('worker_audit_ms'),
      held:result.held,pending:result.pending,misses:result.misses,p95:result.inputP95,
      load:result.loadMs,audit:result.auditMs,sim:result.simMs,publish:result.publishMs,
      process:entry.info.wall,cpu:entry.info.cpu});
  }
  if (full) return {days,width,rows,differences:0};
  const describe=method=>{
    const runs=rows.filter(r=>r.method===method);
    return {firstDays:runs.map(x=>x.firstDay),medianFirstMs:median(runs.map(x=>x.firstDay)),
        medianWorker:median(runs.map(x=>x.worker)),medianRate:median(runs.map(x=>x.rate)),
        medianWait:median(runs.map(x=>x.wait)),medianDailyWorker:median(runs.map(x=>x.meanWorker)),
        medianP99:median(runs.map(x=>x.p99)),passedDays:runs.reduce((s,x)=>s+x.passed,0),
        passingFirst:runs.filter(x=>x.firstDay<=3000).length,passingAll:runs.filter(x=>x.passed===days).length};
  };
  return {days,width,uncapped:false,rows,sequential:describe(13),overlap:describe(14),differences:0};
}

function validate(directory) {
  const read=key=>ss.readGroup(path.join(directory,key+'.txt'));
  const feed=read('prefix-seats'),pending=read('state-seats');
  const prefix=compare(feed),state=publications(pending);
  const fixture=key=>fs.readFileSync(path.join(directory,key+'-small.txt'),'utf8');
  const small={prefix:controls(fixture('prefix'),true),state:controls(fixture('state'),false)};
  const experiments=read('prefix-graphics');
  const graphics=testGraphics(experiments);
  const complete=read('prefix-daily');
  const daily=testGraphics(complete,30);
  chronology([...feed,...pending,...experiments,...complete]);
  assert.equal(complete[0].info.binary,experiments[0].info.binary);
  return {prefix,state,small,graphics,daily,result:'PASS'};
}
if (require.main===module)
  console.log(JSON.stringify(validate(process.argv[2]||path.resolve(__dirname,'../docs/benchmarks/Temporal/experiments'))));
module.exports={compare,publications,controls,testGraphics,validate};
