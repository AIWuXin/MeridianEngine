#!/usr/bin/env node
// Verify a complete offline delivery. SHA256SUMS is an integrity check,
// not a signature. Runtime save files beside the viewer are not inputs.
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const {createHash} = require('node:crypto');
const assert = require('node:assert/strict');
const sums='SHA256SUMS.txt';
function files(dir,root=dir) {
  const list=[];
  for (const entry of fs.readdirSync(dir,{withFileTypes:true})) {
    const file=path.join(dir,entry.name);
    const rel=path.relative(root,file).replaceAll('\\','/');
    if (entry.isDirectory()) list.push(...files(file,root));
    else {
      assert(entry.isFile(),'unexpected directory entry '+rel);
      if (!/^viewer\/meridian-(sites|surface|world|workshops|settlements|basins|streets|capital)\.bin$/.test(rel) && rel!==sums)
        list.push(rel);
    }
  }
  return list.sort();
}
function digest(file) {
  const h=createHash('sha256'),fd=fs.openSync(file,'r');
  const buffer=Buffer.allocUnsafe(512*1024);
  let size=0;
  try {
    for (;;) {
      const n=fs.readSync(fd,buffer,0,buffer.length);
      if (!n) break;
      h.update(buffer.subarray(0,n));
      size+=n;
    }
  } finally {fs.closeSync(fd);}
  assert(size>0,'empty '+file);
  return h.digest('hex');
}
// Both the Runtime Review archive and the separate film edition use
// the same handbook. Check the final HTML including decoded fragments
// and exact filename case, not just the Markdown source filenames.
function navigation(list,read) {
  assert(list.includes('index.html') && list.some(f=>/^guide\/.+\.html$/.test(f)),'missing guide');
  const nav=new Map();
  for (const file of list.filter(n=>n==='index.html' || /^guide\/.+\.html$/.test(n))) {
    const html=read(file);
    // Check <script src> too. The tour validates its dynamic images and
    // traces as it generates the index. JS string literals are not markup.
    const source=html.replace(/(<script\b[^>]*>)[\s\S]*?<\/script>/gi,'$1</script>');
    // Only the landing page is a template. Markdown may describe literal
    // log delimiters such as @@run. Match the named tokens in guide.cjs.
    const unexpanded=file==='index.html' ? html.includes('@@') || html.includes('__PROOF_DATA__') : /@@[A-Z]+@@/.test(source);
    assert(!unexpanded && !html.includes('\uFFFD'),'template error or encoding '+file);
    const ids=new Set();
    for (const item of source.matchAll(/\bid="([^"]+)"/g)) {
      assert(!ids.has(item[1]),'duplicate ID in '+file+' '+item[1]);
      ids.add(item[1]);
    }
    nav.set(file,{source,ids});
  }
  const present=new Set(list);
  for (const item of list) {
    let parent=path.posix.dirname(item);
    while (parent!=='.') {present.add(parent);parent=path.posix.dirname(parent);}
  }
  let links=0;
  for (const [file,{source}] of nav) {
    for (const m of source.matchAll(/\b(?:href|src|poster)="([^"]+)"/g)) {
      const [to,anchor]=m[1].split('#');
      const decoded=decodeURIComponent(to);
      assert(!/^(?:\w+:|\/)|\\/.test(decoded),file+' nonlocal link '+to);
      const norm=to?path.posix.normalize(path.posix.join(path.posix.dirname(file),decoded)):file;
      const dest=norm.replace(/\/$/,'');
      assert(present.has(dest),file+' -> '+dest+' missing');
      if (anchor) assert(nav.get(dest)?.ids.has(decodeURIComponent(anchor)),file+' invalid anchor '+anchor);
      ++links;
    }
    for (const item of source.matchAll(/data-(?:img|late)="([\w-]+)"/g))
      assert(present.has('source/docs/figures/'+item[1]+'.png'),'missing gallery '+item[1]);
  }
  return {links,pages:nav.size};
}
function verifyNavigation(dir) {
  const root=path.resolve(dir);
  return navigation(files(root),file=>fs.readFileSync(path.join(root,file),'utf8'));
}
function verify(dir,seal=false) {
  const root=path.resolve(dir);
  const list=files(root);
  const names=new Set(list);
  const read=rel=>fs.readFileSync(path.join(root,rel),'utf8');
  const boundaries=require('./check-boundaries.cjs');
  boundaries.installation(path.join(root,'sdk'),boundaries.sources());
  for (const file of ['viewer/meridian_viewer.exe','viewer/coast.atlas','viewer/README.txt',
    'index.html','Meridian-Flight.mp4','Meridian-Flight.zh.srt','guide/results.html',
    'source/docs/benchmarks/Year/year-local.txt','source/docs/benchmarks/Year/year-capital.txt',
    'source/docs/benchmarks/Capital/capital-case.txt','source/docs/benchmarks/City/street-proof.txt',
    'guide/docs/METROPOLIS.html','source/CMakeLists.txt',
    'source/.gitattributes','source/tests/replay_restart.cmake',
    'guide/docs/SS-REPORT.html','guide/docs/SS-CONTRACT.html',
    'guide/docs/TEMPORAL.html','guide/docs/TEMPORAL-REPORT.html',
    'guide/docs/benchmarks/Temporal/README.html','guide/docs/benchmarks/Temporal/PROFILE.html',
    'guide/docs/benchmarks/Temporal/MEASUREMENTS.html','source/tools/temporal-charts.cjs',
    'source/docs/benchmarks/Temporal/year.svg','source/docs/benchmarks/Temporal/daily.svg',
    'source/docs/benchmarks/Temporal/manifest.json','source/docs/benchmarks/Temporal/summary.json',
    'guide/examples/exact_windows/README.html','source/examples/exact_windows/CMakeLists.txt',
    'source/examples/exact_windows/main.cpp','source/examples/exact_windows/streams.cpp','source/examples/exact_windows/host.cpp',
    'source/tools/check-temporal.cjs','source/tools/temporal-report.cjs','source/tools/temporal.ps1',
    'source/tools/temporal-difference.cjs','source/docs/benchmarks/Temporal/platform/divergence.json',
    'source/tools/temporal-all.ps1','source/tools/temporal-sdk.ps1','sdk/include/meridian/window_stream.hpp',
    'guide/docs/RUNTIME.html','guide/docs/RUNTIME-REPORT.html',
    'guide/examples/runtime_sandbox/README.html','guide/docs/benchmarks/Runtime/README.html',
    'source/examples/runtime_sandbox/CMakeLists.txt','source/examples/runtime_sandbox/rules.hpp',
    'source/examples/runtime_sandbox/inputs/A.txt','source/examples/runtime_sandbox/inputs/B.txt',
    'source/examples/runtime_sandbox/inputs/edited.txt','source/examples/runtime_sandbox/replay.cmake',
    'source/examples/runtime_sandbox/registration.cpp','source/examples/runtime_sandbox/window.cpp',
    'source/examples/runtime_sandbox/checks.cpp','source/examples/runtime_sandbox/main.cpp',
    'source/labs/registered_scenario.hpp','source/labs/entity_bench.cpp',
    'source/tools/runtime.ps1','source/tools/check-runtime.ps1','source/tools/runtime-bench.ps1',
    'source/tools/runtime-posix.sh','source/tools/runtime-diagnostics.cjs',
    'source/tools/check-runtime.cjs','source/tools/check-runtime.test.cjs','source/tools/package-runtime.ps1',
    'source/tools/source-files.ps1','source/tools/runtime-tables.cjs','source/tools/runtime-sanitizers.sh',
    'source/tools/verify-rule.ps1','source/tools/runtime-tour.cjs','source/tools/runtime-tour.html',
    'source/labs/worker_placement.hpp',
    'source/tools/runtime-probes.sh','source/docs/benchmarks/Runtime/trace-A.txt','source/docs/benchmarks/Runtime/trace-B.txt',
    'sdk/include/meridian/runtime.hpp','sdk/include/meridian/entities.hpp',
    'sdk/include/meridian/road_network.hpp','sdk/include/meridian/periodic_meters.hpp',
    'sdk/include/meridian/renewal_wheel.hpp',
    'source/docs/benchmarks/Runtime/raw/sdk-globe.sslog','source/docs/benchmarks/Runtime/raw/sdk-year.sslog',
    'guide/docs/benchmarks/SS/MEASUREMENTS.html','guide/docs/benchmarks/SS/README.html',
    'source/docs/benchmarks/SS/WINDOWS.svg','source/docs/benchmarks/SS/PACED.svg',
    'source/docs/benchmarks/SS/raw/final8.sslog','source/docs/benchmarks/SS/raw/gpu-month.sslog',
    'source/tools/ss.ps1','source/tools/ss-posix.sh','source/tools/ss-perf.sh',
    'source/tools/check-ss.cjs','source/tools/ss-tables.cjs',
    'guide/docs/CONNECTED.html','source/examples/consumer/crossings.cpp',
    'source/docs/benchmarks/City/linked-wide.txt','source/src/region_routes.cpp',
    'guide/docs/RANGES.html','source/docs/benchmarks/Ranges/port-burst-4t.txt',
    'source/docs/benchmarks/Recording/record-parallel.txt','sdk/include/meridian/command_log.hpp',
    'source/docs/benchmarks/Retention/detail-uhd.txt','source/labs/retained.cpp',
    'source/docs/benchmarks/Retention/detail-on-b.txt','sdk/include/meridian/d3d11.hpp',
    'source/examples/consumer/recording.cpp','source/labs/recording.cpp',
    'source/examples/consumer/flyover.cpp','source/examples/consumer/epochs.cpp',
    'source/tools/check-viewer.ps1','source/tools/check-figures.cjs','source/tools/check-sdk.ps1',
    'source/docs/benchmarks/Interop/1200k-raw.txt','source/docs/benchmarks/Interop/30000k-compact.txt',
    'source/tools/check-interop.cjs','source/tools/check-boundaries.cjs',
    'source/tools/check-restart.cjs','source/tools/restart.ps1','sdk/include/meridian/access_codec.hpp',
    'source/docs/benchmarks/Interop/service-1000k.txt',
    'source/tools/check-revisit.cjs','source/tools/revisit.ps1','source/labs/revisit.cpp',
    'source/docs/benchmarks/Revisit/year-local.txt','source/docs/benchmarks/Revisit/command.txt',
    'source/docs/benchmarks/Map/lookup-uhd.txt','sdk/include/meridian/block_store.hpp',
    'sdk/include/meridian/range_transit.hpp','source/examples/consumer/passengers.cpp',
    'sdk/lib/cmake/MeridianEngine/MeridianTargets-debug.cmake',
    'sdk/lib/cmake/MeridianEngine/MeridianTargets-release.cmake']) {
    assert(names.has(file),'missing '+file);
  }
  assert.equal(list.filter(file=>file.endsWith('.zip')).length,3);
  require('./temporal-charts.cjs').publish(path.join(root,'source/docs/benchmarks/Temporal'));
  const {links,pages}=navigation([...list,sums],read);
  const hashes=new Map(list.map(file=>[file,digest(path.join(root,file))]));
  const same=(a,b)=>assert(hashes.has(a) && hashes.get(a)===hashes.get(b),'content mismatch '+a+' vs '+b);
  same('viewer/coast.atlas','source/labs/fixtures/coast.atlas');
  same('Meridian-Flight.zh.srt','source/labs/film.srt');
  for (const file of list) {
    if (file.startsWith('sdk/include/')) same(file,'source/'+file.slice(4));
    if (file.startsWith('source/include/')) same(file,'sdk/'+file.slice(7));
    if (file.startsWith('source/')) {
      assert(!/(^|\/)(out|release|build|\.git|node_modules|\.vs)\//.test(file),'generated folder '+file);
      assert(!/\.(bin|exe|dll|lib|obj|pdb|zip|mp4)$/i.test(file),'generated binary '+file);
      if (/^source\/docs\/.+\.(txt|md|json|sslog|svg)$/i.test(file))
        assert(!/(?:[A-Z]:[\\/](?:Users|agent|Windows|Program Files)[\\/]|\/mnt\/[a-z]\/agent\/)/i.test(read(file)),
          'machine-specific path in '+file);
    }
  }
  const manifest=[...hashes].map(([file,hash])=>hash+'  '+file).join('\n')+'\n';
  if (seal) fs.writeFileSync(path.join(root,sums),manifest,{flag:'wx'});
  else {
    const stored=read(sums).replace(/\r/g,'');
    if (stored!==manifest) {
      const previous=new Set(stored.trimEnd().split('\n'));
      const changed=manifest.trimEnd().split('\n').filter(line=>!previous.delete(line));
      throw new Error('changed or missing: '+[...previous,...changed].slice(0,5)
        .map(line=>line.slice(66)).join(', '));
    }
  }
  return {files:list.length,links,pages};
}
if (require.main===module) {
  const [, ,root,flag,...other]=process.argv;
  assert(root && !other.length && (!flag || flag==='--seal'),
    'node tools/verify-package.cjs <release folder> [--seal]');
  const info=verify(root,flag==='--seal');
  console.log('files='+info.files+' web_links='+info.links+' pages='+info.pages+' result=PASS');
}
module.exports={verify,navigation,verifyNavigation};
