#!/usr/bin/env node
// Assemble the offline field guide from the same files we ship and verify.
'use strict';
const fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict');
const {verify}=require('./check-runtime.cjs');
function scaleEvidence(summary) {
  const benchmark=require('./temporal-charts.cjs').series(summary);
  // The two 8/6 controls have only one measurement each. Use the full
  // per-layout verdicts, not a union of individually successful windows.
  const layouts=[summary,summary.reserve,summary.pinned,summary.classes].filter(Boolean).map(group=>{
    const first=group.years[0];
    const label=first.classes?'核类型':first.pinned?'逐路绑定':first.physical?'主组分核':'默认调度';
    return {name:label+' '+first.lanes+'/'+first.side,
      min:Math.min(...group.years.flatMap(y=>y.windows)),
      windows:12*group.years.length,
      tiers:group.tiers.map(({target,sustained,requiredSpeedup})=>({target,sustained,requiredSpeedup}))};
  });
  return {benchmark,layouts};
}
function tour(root) {
  const evidence=path.join(root,'evidence');
  const proof=verify(evidence,{window:true,diagnostics:true,rule:true});
  const cases=[];
  for (const [i,folder] of ['relocated','changed'].entries()) {
    const recipe=i?proof.changed:proof.default;
    for (const run of recipe.branches) {
      const file='evidence/'+folder+'/evidence/'+run.branch+'.jsonl';
      const events=fs.readFileSync(path.join(root,file),'utf8').trimEnd().split(/\r?\n/).map(r=>JSON.parse(r));
      const states=events.filter(e=>e.module==='world').map(v=>[v.boundary,v.road??0,v.working_for,
        v.west_grain,v.east_grain,v.shipments,v.bread,v.bridge]);
      assert.equal(states.length,58);
      const received=events.find(e=>e.object===5 && e.reason==='received').at;
      cases.push({...run,states,received,file,recipe:recipe.work_ticks});
    }
  }
  const pics=[
    ['window-B/02-street','封桥','第 8 步 · 已进入北岸绕行，主桥通行量为 0。'],
    ['window-A/02-street','开桥','同一时刻，信使走主桥，等待交货。'],
    ['window-B/03-planet','行星','模拟停留在第 8 步，镜头跟随 5 号信使。'],
    ['window-B/04-return','返回','从行星回到双岸港，查看同一名信使。'],
    ['window-restored/02-restored','读档','独立进程加载 S1，仍在第 8 步的北岸路段。'],
    ['window-B/06-production','工坊','桥已重开，烘焙坊正在接收原料并加工。'],
    ['window-B/07-finish','终点','第 60 步，六份面包完成入库。'],
    ['window-B/09-reloaded','编辑','新增信使、道路与设施，再读回编辑后的存档。']
  ].map(([f,name,desc])=>({src:'evidence/'+f+'.png',name,desc}));
  const folder=path.join(root,'source/docs/benchmarks/Temporal');
  const summary=require('./temporal-report.cjs').report(path.join(folder,'manifest.json'));
  const {benchmark,layouts}=scaleEvidence(summary);
  const data={cases,pics,resumed:proof.default.resumed_records,fps:proof.windows.B.fps,benchmark,layouts};
  const html=fs.readFileSync(path.join(__dirname,'runtime-tour.html'),'utf8')
    .replace('__PROOF_DATA__',()=>JSON.stringify(data).replaceAll('<','\\u003c'));
  const links=[...html.split('<script>')[0].matchAll(/(?:src|href)="([^"#]+)"/g)].map(x=>x[1]);
  for (const f of [...pics.map(p=>p.src),...cases.map(c=>c.file),...links]) {
    assert(f && !f.includes('..') && !f.includes(':'),'invalid tour link');
    assert(fs.statSync(path.join(root,f)).isFile(),'missing tour asset '+f);
  }
  fs.writeFileSync(path.join(root,'index.html'),html,{flag:'wx'});
  return data;
}
if(require.main===module) {
  const data=tour(process.argv[2]);
  console.log('tour=offline frames='+data.pics.length+' cases='+data.cases.length+' snapshots='+
    data.cases.reduce((n,c)=>n+c.states.length,0)+' result=PASS');
}
module.exports={tour,scaleEvidence};
