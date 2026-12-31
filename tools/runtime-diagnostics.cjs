#!/usr/bin/env node
// Measure the same one-lane replay with and without diagnostic work.
// The low-cost timer surrounds the complete loop, including trace close.
// No output file or timing participates in the simulation.
'use strict';
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const {execFileSync}=require('node:child_process');
const {createHash}=require('node:crypto');

function run(executable,folder,steps=6000,pairs=5) {
  assert(Number.isSafeInteger(steps) && steps>=60 && Number.isSafeInteger(pairs) && pairs>=1);
  const cli=path.resolve(executable),cwd=path.resolve(folder);
  assert(!fs.existsSync(cwd),'choose a new directory');
  fs.mkdirSync(cwd,{recursive:true});
  const read=name=>fs.readFileSync(path.join(cwd,name));
  const json=name=>JSON.parse(read(name).toString('utf8'));
  const sha=bytes=>createHash('sha256').update(bytes).digest('hex');
  function invoke(args) {
    return JSON.parse(execFileSync(cli,args.map(String),{cwd,encoding:'utf8',windowsHide:true}));
  }
  const input=path.resolve(__dirname,'../examples/runtime_sandbox/inputs/B.txt');
  const args=['--lanes',1,'--load','S0.bin','--input',input,'--to',steps,'--batch',1,'--expect','B'];
  invoke(['--lanes',1,'--to',2,'--save','S0.bin']);
  const ref=invoke([...args,'--save','quiet.bin']);
  const canonical=read('quiet.bin'),samples=[],traces=new Map();
  for(let i=1;i<=pairs;++i) {
    const modes=['clock','timing','filtered','full'];
    if(i%2===0)modes.reverse();
    for(const mode of modes) {
      const prefix=mode+'-'+i;
      const flags=[mode==='timing'?'--timing':'--measure',prefix+'.json'];
      if(mode==='filtered')flags.push('--only',5,'--from',6);
      if(mode==='full' || mode==='filtered')flags.push('--trace',prefix+'.jsonl');
      const result=invoke([...args,...flags,'--save',prefix+'.bin']);
      assert.deepEqual(result,ref);
      assert(read(prefix+'.bin').equals(canonical),'diagnostics changed archive');
      const record=json(prefix+'.json');
      assert.equal(record.steps,steps-2);
      assert.equal(record.profiled,mode==='timing');
      assert(record.advance_with_diagnostics>0);
      const summary={pair:i,mode,elapsed_ms:record.advance_with_diagnostics};
      if(flags.includes('--trace')) {
        const bytes=read(prefix+'.jsonl'),hash=sha(bytes);
        if(traces.has(mode))assert.equal(traces.get(mode),hash);
        traces.set(mode,hash);
        summary.trace_bytes=bytes.length;
        summary.trace_records=bytes.toString('ascii').split('\n').length-1;
      }
      samples.push(summary);
    }
  }
  const stats={};
  for(const mode of ['clock','timing','filtered','full']) {
    const values=samples.filter(x=>x.mode===mode).map(x=>x.elapsed_ms).sort((a,b)=>a-b);
    const total=values.reduce((a,b)=>a+b,0);
    stats[mode]={ms:total,median_ms:(values[(pairs-1)>>1]+values[pairs>>1])/2,
      hz:pairs*(steps-2)*1000/total,elapsed_ratio:mode==='clock'?1:total/stats.clock.ms};
  }
  const report={version:ref.v,scene:ref.scene,seed:ref.seed,start:2,end:steps,lanes:1,batch:1,
    timings:'advance_with_diagnostics, wall milliseconds',pairs,canonical_sha256:sha(canonical),
    equal_archives:samples.length,stats,samples,result:'PASS'};
  fs.writeFileSync(path.join(cwd,'diagnostics.json'),JSON.stringify(report,null,2)+'\n',{flag:'wx'});
  return report;
}
if(require.main===module) {
  assert(process.argv.length>=4 && process.argv.length<=6,
    'node tools/runtime-diagnostics.cjs path/to/rivergate new-directory [end=6000] [pairs=5]');
  const [, ,cli,dest,n,count]=process.argv;
  const result=run(cli,dest,n===undefined?6000:Number(n),count===undefined?5:Number(count));
  console.table(result.stats);
  console.log('canonical_archives='+result.equal_archives+' result='+result.result);
}
module.exports={run};
