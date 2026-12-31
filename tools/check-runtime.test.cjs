'use strict';
const fs=require('node:fs');
const path=require('node:path');
const assert=require('node:assert/strict');
const test=require('node:test');
const {readBranch}=require('./check-runtime.cjs');
const {sources}=require('./check-boundaries.cjs');
const {readGroup,checkGroup}=require('./check-ss.cjs');
const root=path.join(__dirname,'..');
const proof=path.join(root,'docs/benchmarks/Runtime');
const branch=b=>fs.readFileSync(path.join(proof,'trace-'+b+'.txt'),'utf8').trimEnd().split(/\r?\n/).map(s=>JSON.parse(s));

test('the external app requires the installed Runtime capability',()=>{
  assert.throws(()=>sources(f=>fs.readFileSync(path.join(root,f),'utf8')
    .replace('get_target_property(runtime_api Meridian::Core MERIDIAN_RUNTIME_API)','set(runtime_api 1)')),
    /independent installed runtime/);
});
test('A and B account for each loaf, release and arrival',()=>{
  assert.throws(()=>readBranch(branch('A'),'A',4));
  const next=branch('A').map(r=>({...r,v:'0.5.0'}));
  assert.equal(readBranch(next,'A',4).completed,18);
  next.at(-1).v='0.4.0';
  assert.throws(()=>readBranch(next,'A',4));
  assert.equal(readBranch(branch('A'),'A',4,'0.4.0').completed,18);
  assert.equal(readBranch(branch('B'),'B',4,'0.4.0').completed,30);
  assert.throws(()=>readBranch(branch('B'),'A',4,'0.4.0'));
});
test('both v0.5 installed hosts match the v0.4 trace, including every digit in the 64-bit signals',()=>{
  const current=path.join(proof,'../Temporal');
  const summaries=['rivergate.json','rivergate-696ff5f.json'].map(name=>
    JSON.parse(fs.readFileSync(path.join(current,name),'utf8')));
  assert.deepEqual(summaries[0].default,summaries[1].default);
  assert.deepEqual(summaries[0].changed,summaries[1].changed);
  for(const key of ['A','B']) {
    const raw=folder=>fs.readFileSync(path.join(folder,'trace-'+key+'.txt'),'utf8')
      .trimEnd().split(/\r?\n/);
    const before=raw(proof),after=raw(current);
    // Compare text before parsing. Number rounds many values in the signal field.
    assert.deepEqual(after,before.map(s=>s.replace(/^\{"v":"0\.4\.0"/,'{"v":"0.5.0"')));
    const observed=readBranch(after.map(s=>JSON.parse(s)),key,4);
    const {sha256,...record}=summaries[0].default.branches.find(b=>b.branch===key);
    assert.match(sha256,/^[0-9a-f]{64}$/);
    assert.deepEqual(observed,record);
    for(const row of summaries) {
      assert.equal(row.windows[key].records,after.length);
      assert.equal(row.windows.restored.records,row.default.resumed_records);
      assert.equal(row.result,'PASS');
    }
  }
});
test('a correct terminal snapshot cannot hide an interrupted journey',()=>{
  for(const change of [
    rows=>rows.splice(rows.findIndex(r=>r.reason==='received' && r.object===5),1),
    rows=>rows.find(r=>r.reason==='admitted' && r.road===4).road=2,
    rows=>rows.find(r=>r.module==='world' && r.step===11).east_grain++,
    rows=>rows.find(r=>r.reason==='opened').step=9,
    rows=>rows.find(r=>r.module==='world' && r.step===3).seed=0,
    rows=>rows.find(r=>r.reason==='started' && r.object===5).at--,
    rows=>rows.splice(rows.findIndex(r=>r.module==='world' && r.step===24),1)
  ]) {
    const records=branch('B');
    change(records);
    assert.throws(()=>readBranch(records,'B',4,'0.4.0'));
  }
});
test('the registered full-day replay actually enters all five phases',()=>{
  const records=readGroup(path.join(proof,'raw/sdk-globe.sslog'));
  const rows=checkGroup(records,'sdk-globe');
  assert(rows.every(r=>r.runtime && !r.oracle));
  for(const text of ['joins=5999','system_50=5999','fallback_steps=1']) {
    const key=text.split('=')[0],entry=records[0];
    const altered=entry.raw.replace(new RegExp(key+'=\\d+'),text);
    assert.notEqual(altered,entry.raw);
    assert.throws(()=>checkGroup([{info:entry.info,raw:altered}],'tampered'));
  }
});
test('only the SS comparator uses the retained SS oracle',()=>{
  const records=readGroup(path.join(proof,'raw/ss-matrix.sslog'));
  const rows=checkGroup(records,'ss-matrix');
  assert(rows.length>=3 && rows.every(r=>r.runtime && r.oracle));
});

test('the standalone manual builds its project from the published code blocks',()=>{
  const {chapter,manualProject}=require('./sdk-manual.cjs');
  const read=f=>fs.readFileSync(path.join(root,f),'utf8');
  const link=read('tools/web/sdk.md'),window=chapter(read('docs/TEMPORAL.md')),alarm=read('examples/exact_windows/main.cpp');
  const {client,cmake}=manualProject(link,window,alarm);
  assert.match(cmake,/find_package\(MeridianEngine 0\.5\.0 EXACT CONFIG REQUIRED COMPONENTS Core\)/);
  assert.match(cmake,/target_link_libraries\(my_city PRIVATE Meridian::Core\)/);
  assert.match(client,/const auto image=live\.freeze\(\)/);
  assert.match(client,/restored\.restore\(image\)/);
  assert.equal(client.match(/int main\(/g).length,1);
  assert.doesNotMatch(client,/Output simulate|\.\.\/|#include "/);
  const changed=manualProject(link.replace('cxx_std_20','cxx_std_23'),
      window.replace('WindowCut::action','WindowCut::external'),alarm);
  assert.match(changed.cmake,/cxx_std_23/);
  assert.match(changed.client,/WindowCut::external/);
  assert.throws(()=>manualProject(link,'',alarm),/expected pump/);
  assert.throws(()=>manualProject('',window,alarm),/SDK link/);
  assert.throws(()=>manualProject(link,window,alarm.replace('if (optIn)','if (false)')),/alarm example changed/);
});

test('offline review resolves anchors, scripts and exact-case files after conversion',()=>{
  const {navigation}=require('./verify-package.cjs');
  const page='guide/docs/SDK.html';
  const routes={
    'index.html':'<a href="'+page+'#%E7%AA%97%E5%8F%A3">SDK</a><script>const example=\'<a href="\'+url+\'">\';</script>',
    [page]:'<script src="../site.js" defer></script><h2 id="窗口">SDK</h2><a href="../../index.html">Home</a>',
    'guide/site.js':''
  };
  const check=files=>navigation(Object.keys(files),name=>files[name]);
  assert.deepEqual(check(routes),{links:3,pages:2});
  for(const bad of [
    routes[page].replace('窗口','旧版'),
    routes[page]+'<div id="窗口"></div>',
    routes[page].replace('site.js','Site.js'),
    routes[page].replace('../site.js','https://example.org/a.js'),
    routes[page].replace('../site.js','%2Fsite.js'),
    routes[page].replace('../../index.html','../../../index.html')
  ]) assert.throws(()=>check({...routes,[page]:bad}));
  assert.throws(()=>check({...routes,'index.html':'<script>__PROOF_DATA__</script>'}));
});

test('Review SDK home opens the installed samples and converted API chapters offline',()=>{
  const {resolveLink}=require('./guide.cjs');
  const sdk='tools/web/sdk.md',report='docs/TEMPORAL-REPORT.md';
  const pages={[sdk]:'',[report]:'','docs/TEMPORAL.md':'','docs/RUNTIME.md':'',
    'examples/runtime_sandbox/README.md':'','examples/exact_windows/README.md':''};
  const target=part=>resolveLink(pages,sdk,part);
  assert.equal(resolveLink(pages,report,'../tools/web/sdk.md'),'SDK.html');
  assert.equal(resolveLink({},report,'../tools/web/sdk.md'),'../source/tools/web/sdk.md');
  assert.equal(resolveLink(pages,report,'TEMPORAL.md'),'docs/TEMPORAL.html');
  for (const name of ['TEMPORAL','RUNTIME']) assert.equal(target('api/'+name+'.md'),'docs/'+name+'.html');
  assert.equal(target('Rivergate/README.md'),'examples/runtime_sandbox/README.html');
  assert.equal(target('exact_windows/README.md'),'examples/exact_windows/README.html');
  for (const name of ['exact_windows/main.cpp','sdk/include/meridian/runtime.hpp','manual/client.cpp',
                       'manual/CMakeLists.txt','Rivergate/rules.hpp']) assert.equal(target(name),'../'+name);
  for (const bad of ['api/missing.md','/docs/a.md','../bin/a.cpp','..','C:\\Users\\sdk.md','https://example.org'])
    assert.throws(()=>target(bad));
});
