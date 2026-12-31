'use strict';
// Produce just the two developer chapters from the same pages as the
// review kit. Resolve links inside the standalone SDK before archiving it.
const assert=require('node:assert/strict');
const path=require('node:path');
const fs=require('node:fs');
const links=/\[([^\]\n]+)\]\(([^()\s]+)\)/gu;
const inSourceOnly=new Set(['SS-CONTRACT.md','RUNTIME-REPORT.md','TEMPORAL-REPORT.md',
  'benchmarks/Temporal/README.md','benchmarks/Runtime/README.md','SERVICES.md','../labs/registered_scenario.hpp']);
function chapter(body) {
  const plain=body.replace(/^.*\]\(TEMPORAL-REPORT\.md\).*$/mu,'[SDK 首页](../README.md) · [运行时](RUNTIME.md) · [时间窗口](TEMPORAL.md) · [双岸示例](../Rivergate/README.md) · [精确窗口示例](../exact_windows/README.md)');
  return plain.replace(links,(_,label,url)=>{
    if (inSourceOnly.has(url)) return label+'（见源码包）';
    const dest=url.replace('../examples/runtime_sandbox/','../Rivergate/')
      .replace('../examples/exact_windows/','../exact_windows/').replace('../include/','../sdk/include/');
    return '['+label+']('+dest+')';
  });
}
// Build the runnable chapter from the exact CMake and C++ fences shipped
// to the user. Keep the alarm definition and codecs in the original client.
function manualProject(readme,guide,alarm) {
  const code=(text,lang)=>Array.from(text.replace(/\r/g,'').matchAll(/^```(\w+)\n([\s\S]*?)\n```[ \t]*$/gm))
    .filter(m=>m[1]===lang).map(m=>m[2]);
  const project=code(readme,'cmake'),fragments=code(guide,'cpp');
  assert.equal(project.length,1,'expected the SDK link instructions');
  assert.equal(fragments.length,3,'expected pump, declaration and counters');
  const [pump,declaration,counters]=fragments;
  assert.match(pump,/void pump\(Runtime&/);
  assert.match(declaration,/sim\.declare_window\(10,/);
  assert.match(counters,/WindowUse usage\(/);
  const source=alarm.replace(/\r/g,'');
  const cutoff=source.indexOf('struct Output {');
  const start=source.indexOf('    sim.resource(1,Alarm{}');
  const end=source.indexOf('    if (optIn) {',start);
  assert.ok(cutoff>0 && start>cutoff && end>start,'alarm example changed');
  const client=[
    '// Standalone SDK manual example. Edit this copy freely.',
    source.slice(0,cutoff).trimEnd(),pump,counters,
    'void configure(Runtime& sim, bool fast) {',
    source.slice(start,end).trimEnd(),
    '    if (fast) {',declaration.split('\n').map(l=>'        '+l).join('\n'),
    '    }','    sim.start();','}',driver,''
  ].join('\n');
  const cmake=['cmake_minimum_required(VERSION 3.22)','project(Manual LANGUAGES CXX)',
    'add_executable(my_city client.cpp)',project[0],
    'if(MSVC)','    target_compile_options(my_city PRIVATE /utf-8 /W4 /WX /permissive-)',
    'else()','    target_compile_options(my_city PRIVATE -Wall -Wextra -Wpedantic -Werror)','endif()',
    'enable_testing()','add_test(NAME SDK.manual COMMAND my_city)',''].join('\n');
  return {client,cmake};
}
const driver=String.raw`int main() try {
    Runtime live,restored,stepwise;
    configure(live,true);
    configure(restored,true);
    configure(stepwise,false);
    const std::array<std::uint32_t,1> at{50};
    const std::array<Command,1> commands{{{{37,0,1,0,8},at}}};
    ensure(live.submit(commands) && stepwise.submit(commands));
    std::vector<Event> first,second,reference;
    // Pausing must not consume either the time budget or the command.
    live.pause();
    pump(live,250,37,first);
    ensure(live.now()==0 && usage(live).commits==0 && usage(live).fallback_fraction==0.);
    live.pause(false);
    pump(live,250,37,first);
    ensure(live.now()==37 && first.empty());
    // A save at boundary 37 must retain the input for step 37.
    live.inspect<Alarm>(1,[](const Alarm& alarm) { ensure(alarm.due==90 && alarm.rings==0); });
    const auto image=live.freeze();
    restored.restore(image);
    pump(live,250,250,first);
    pump(restored,250,250,second);
    pump(stepwise,250,250,reference);
    ensure(first==second && second==reference && first.size()==4);
    ensure(first[0].tick==37 && first[1].tick==50 && first[2].tick==140 && first[3].tick==230);
    // No declaration forces one-step commits. Keep the same command keys.
    const auto serial=usage(stepwise);
    ensure(usage(live).commits==9 && usage(live).steps==250 && usage(live).fallback_fraction==0. && usage(restored).steps==213);
    ensure(serial.steps==250 && serial.commits==250 && serial.fallback_fraction==247./250.);
    const auto stops=stepwise.stats().windows;
    ensure(stops.cuts_for(WindowCut::command)==2 && stops.cuts_for(WindowCut::request)==1);
    ensure(stops.cuts_for(WindowCut::missing)==247);
    restored.inspect<Alarm>(1,[](const Alarm& alarm) { ensure(alarm.due==320 && alarm.rings==3); });
    ensure(live.events().empty() && restored.events().empty());
    restored.request_stop();
    pump(restored,300,300,second);
    ensure(restored.now()==250 && first==second);
    std::cout<<"checkpoint=37 restored_steps="<<usage(restored).steps<<" events="<<first.size()
             <<" fallback="<<serial.fallback_fraction<<" commits="<<usage(live).commits<<" result=PASS\n";
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}`;
function write(root) {
  const get=file=>fs.readFileSync(path.join(root,'source',file),'utf8').replace(/\r/g,'');
  const pages={'README.md':get('tools/web/sdk.md')};
  for (const page of ['RUNTIME.md','TEMPORAL.md']) pages['api/'+page]=chapter(get('docs/'+page));
  for (const name of ['Rivergate/README.md','exact_windows/README.md'])
    pages[name]=fs.readFileSync(path.join(root,name),'utf8');
  const example=manualProject(pages['README.md'],pages['api/TEMPORAL.md'],
      fs.readFileSync(path.join(root,'exact_windows/main.cpp'),'utf8'));
  fs.mkdirSync(path.join(root,'manual'));
  fs.writeFileSync(path.join(root,'manual/client.cpp'),example.client,{flag:'wx'});
  fs.writeFileSync(path.join(root,'manual/CMakeLists.txt'),example.cmake,{flag:'wx'});
  for (const [name,body] of Object.entries(pages)) {
    for (const [,label,url] of body.matchAll(links)) {
      const file=path.posix.join(path.posix.dirname(name),url);
      assert.match(file,/^(README\.md$|api\/|sdk\/|Rivergate\/|exact_windows\/|manual\/)/u,'outside SDK '+url);
      if (!Object.hasOwn(pages,file))
        assert.ok(fs.statSync(path.join(root,file)).isFile(),'missing link '+label+' in '+name);
    }
  }
  fs.mkdirSync(path.join(root,'api'));
  for (const [name,body] of Object.entries(pages)) if (!name.includes('/') || name.startsWith('api/'))
    fs.writeFileSync(path.join(root,name),body,{flag:'wx'});
}
if (require.main===module) write(process.argv[2]);
module.exports={chapter,manualProject,write};
