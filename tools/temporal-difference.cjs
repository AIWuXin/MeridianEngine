#!/usr/bin/env node
'use strict';
// Run an injected omission against both independent references. Treat
// diagnostics as data. Never execute text read back from a failed process.
const fs=require('node:fs');
const path=require('node:path');
const assert=require('node:assert/strict');
const ss=require('./check-ss.cjs');
const {replayRun}=require('./check-temporal.cjs');
const modes=['--runtime','--runtime-ss'];
const command=(mode,end,drop)=>['600000','4','1','3',String(end),'8','37','2',
  ...(drop?['--drop-event']:[]),'--temporal','515815','128',mode];
function capture(exe,destination) {
  const file=path.resolve(exe),out=path.resolve(destination);
  assert.ok(!fs.existsSync(out),'use a fresh output file');
  const binary=require('node:crypto').createHash('sha256').update(fs.readFileSync(file)).digest('hex').toUpperCase();
  const run=args=>{
    const p=require('node:child_process').spawnSync(file,args,{cwd:path.dirname(out),encoding:'utf8',windowsHide:true});
    if (p.error) throw p.error;
    assert.equal(p.signal,null);
    return {args,status:p.status,stdout:p.stdout.replace(/\r/g,''),stderr:p.stderr.replace(/\r/g,'')};
  };
  const runs=modes.flatMap(m=>[run(command(m,120,true)),run(command(m,1,true)),run(command(m,1,false))]);
  const data={binary,runs};
  fs.writeFileSync(out,JSON.stringify(data,null,2)+'\n',{flag:'wx'});
  return data;
}
function validate({binary,runs},expected) {
  assert.match(binary,/^[A-F0-9]{64}$/);
  if (expected) assert.equal(binary,expected.binary);
  assert.equal(runs.length,6);
  let commit,difference,checkpoint;
  for (const [i,{args,status,stdout,stderr}] of runs.entries()) {
    const mode=modes[Math.floor(i/3)],end=i%3?1:120,drop=i%3!==2;
    assert.deepEqual(args,command(mode,end,drop));
    assert.equal(status,drop?1:0);
    const data=ss.parse(stdout);
    assert.deepEqual(data.all('ss_replay '),[{version:'1',seed:'464384013',rows:'600000',cities:'4',
      days:'1',until:String(end),reference_lanes:mode==='--runtime'?'1':'4',lanes:'4',camera:'3',grain:'8',
      flags:'37',town_lanes:'2',exhaustive:'0',input:'bridge_cycle_v1'}]);
    assert.deepEqual(data.all('temporal_mask='),[{temporal_mask:'515815',max_width:'128'}]);
    assert.deepEqual(data.row('checkpoint=0 '),{checkpoint:'0',crc:'2370554819',byte_equal:'54499227'});
    if (!drop) {
      assert.equal(stderr,'');
      const positive=replayRun(data,{args:args.join(' ')},515815,128);
      assert.equal(positive.steps,1);
      assert.equal(positive.admissions,'816');
      assert.deepEqual(data.all('steps='),[{steps:'1',batches:'1',pauses:'0',publications:'0',snapshots:'2',
        compared_bytes:'109145078',reads:'0',departures:'816',admissions:'816',arrivals:'0',
        settlements:'1632',moves:'256',completions:'28',differences:'0',result:'PASS'}]);
      const last=data.row('checkpoint=1 ');
      assert.deepEqual(last,{checkpoint:'1',crc:'1569573271',byte_equal:'54645851'});
      if (checkpoint) assert.deepEqual(last,checkpoint);
      checkpoint=last;
      continue;
    }
    assert.doesNotMatch(stdout,/result=PASS/);
    assert.equal(data.all('checkpoint=').length,1);
    assert.equal(data.lines.length,3);
    const lines=stderr.trimEnd().split('\n');
    assert.equal(lines.length,3);
    const header=lines[0].match(/^commit=([a-f0-9]{40}|source-\d+\.\d+\.\d+) scene=bridge_cycle_v1 seed=464384013 expected_boundary=1 actual_boundary=1 replay tick=0 last_equal_snapshot=0 recent_input=(\S+) rows=600000 lanes=4 days=1 camera=3 until=(\d+) grain=8 flags=37 town_lanes=2$/);
    assert.ok(header,'expected the first divergence at boundary 1');
    if (expected) assert.equal(header[1],expected.revision);
    if (commit) assert.equal(header[1],commit);
    commit=header[1];
    assert.equal(+header[3],end);
    assert.equal(lines[1],'reproduce=meridian_replay '+command(mode,1,true).join(' '));
    const signal=lines[2].match(/^version=1 seed=464384013 divergence_tick=0 checkpoint=0 phase=admission_size object=0 index=(\d+) field=0 expected=(\d+) actual=(\d+) recent_input=(\S+) subject=(\d+)$/);
    assert.ok(signal,'missing object or event index');
    assert.deepEqual(signal.slice(1),['199','200','199','initial','199']);
    assert.equal(signal[4],header[2]);
    if (difference) assert.equal(lines[2],difference,'different first divergence');
    difference=lines[2];
  }
  return {commit,negative:4,positive:2,difference,checkpoint,result:'PASS'};
}
if (require.main===module) {
  const [, ,option,file,out]=process.argv;
  assert.ok(!option || (option==='--capture' && file && out),'expected --capture <meridian_replay> <new JSON file>');
  const data=option?capture(file,out):JSON.parse(fs.readFileSync(path.join(__dirname,'../docs/benchmarks/Temporal/platform/divergence.json'),'utf8'));
  console.log(JSON.stringify(validate(data)));
}
module.exports={validate};
