#!/usr/bin/env node
// Project-specific checks for literal includes and exported CMake targets.
// Also build examples/consumer against a relocated SDK. This check does
// not need a compiler, nor does it try to interpret arbitrary build code.
'use strict';
const fs=require('node:fs');
const path=require('node:path');
const assert=require('node:assert/strict');
const read=file=>fs.readFileSync(file,'utf8').replace(/\r/g,'');
const modules=['Core','Planet','Pixels','D3D11'];
const root=path.join(__dirname,'..');
function tree(dir,prefix) {
  const out=[];
  for (const ent of fs.readdirSync(path.join(dir,prefix),{withFileTypes:true})) {
    const file=prefix+ent.name;
    if (ent.isDirectory()) out.push(...tree(dir,file+'/'));
    else {assert(ent.isFile(),'unexpected link in '+file);out.push(file);}
  }
  return out.sort();
}
function sources(load=relative=>read(path.join(root,relative))) {
  const cmake=load('CMakeLists.txt');
  const owns=new Map();
  for (const [,id,files] of cmake.matchAll(
      /(?:meridian_headers|add_library|target_sources)\(meridian_(core|planet|pixels|d3d11)\b([^)]*)\)/g)) {
    const owner=modules.find(c=>c.toLowerCase()===id);
    for (const [name] of files.matchAll(/(?:include\/meridian|src)\/[\w/]+\.(?:cpp|hpp)/g)) {
      assert(!owns.has(name) || owns.get(name)===owner,'multiple owners for '+name);
      owns.set(name,owner);
    }
  }
  // This bridge is opt-in. Neither of the two libraries can include it.
  const bridge='include/meridian/access_codec.hpp';
  assert(owns.has(bridge),'missing service archive adapter');
  owns.set(bridge,'adapter');
  const allowed={Core:['Core'],Planet:['Planet'],Pixels:['Pixels'],
    D3D11:['Planet','Pixels','D3D11'],adapter:['Core','Planet','adapter'],
    application:[...modules,'adapter']};
  const list=['include/','src/','examples/consumer/','examples/runtime_sandbox/','examples/exact_windows/'].flatMap(prefix=>tree(root,prefix))
    .filter(file=>/\.(?:cpp|hpp)$/.test(file));
  const known=new Set(list),checked=new Set(),reached=new Set();
  for (const file of owns.keys()) assert(known.has(file),'missing input '+file);
  let edges=0;
  function visit(owner,file) {
    if (checked.has(owner+' '+file)) return;
    checked.add(owner+' '+file);
    reached.add(file);
    for (const [,source] of load(file).matchAll(/^\s*#\s*include\s+([^\n]+)/gm)) {
      const match=source.match(/^(?:<([^>]+)>|"([^"]+)")\s*(?:\/\/.*)?$/);
      assert(match,'expected a literal include in '+file);
      const [,system,relative]=match;
      if (system && !system.startsWith('meridian/')) {
        assert(/^[\w.]+$|^(?:wrl|sys)\/[\w.]+$/.test(system),'unexpected include '+system);
        continue;
      }
      if (file==='src/d3d11.cpp' && relative==='meridian_shaders.hpp') continue;
      const target=system?'include/'+system:path.posix.join(path.posix.dirname(file),relative);
      assert(known.has(target),file+' cannot include '+target);
      if (target.startsWith('examples/')) assert(owner==='application' &&
        file.split('/')[1]===target.split('/')[1],file+' depends on a different example');
      if (owner==='application' && relative) assert(target.startsWith('examples/') &&
        !relative.includes('..'),file+' includes outside the installed SDK');
      if (target.startsWith('src/')) assert(file.startsWith('src/'),file+' depends on private '+target);
      if (target.startsWith('include/') || owns.has(target))
        assert(allowed[owner].includes(owns.get(target)),owner+' forbidden dependency '+file+' -> '+target);
      ++edges;
      visit(owner,target); // Check shared private headers once per component.
    }
  }
  for (const file of list) {
    if (file.startsWith('examples/')) visit('application',file);
    else if (file.startsWith('include/') || file.endsWith('.cpp')) {
      assert(owns.has(file),'unassigned source '+file);
      visit(owns.get(file),file);
    }
  }
  for (const file of list) assert(reached.has(file),'unreachable private header '+file);
  for (const [,id,inputs] of cmake.matchAll(
      /target_link_libraries\(meridian_(core|planet|pixels|d3d11)\s+([^)]*)\)/g)) {
    for (const lib of inputs.trim().split(/\s+/)) {
      if (['PRIVATE','PUBLIC','INTERFACE','Threads::Threads'].includes(lib)) continue;
      assert(id==='d3d11' && ['Meridian::Pixels','Meridian::Planet','d3d11','dxgi','d3dcompiler'].includes(lib),
        'unexpected linked library '+id+' -> '+lib);
    }
  }
  for (const name of ['consumer','runtime_sandbox','exact_windows']) {
    const example=load('examples/'+name+'/CMakeLists.txt');
    assert(/find_package\(MeridianEngine /.test(example) &&
      !/add_subdirectory\s*\(|FetchContent|\.\.[\\/]|(?:target_)?link_directories\s*\(/i.test(example),
      name+' needs independent installed SDK');
    if (name==='runtime_sandbox' || name==='exact_windows') {
      assert(!/(?:target_)?include_directories\s*\(|[A-Za-z]:[\\/]|(?:^|[ "'(])\/(?:home|mnt|opt|usr|tmp)\/|(?:^|[ /\\])labs[\\/]|\.obj\b|\.lib\b|TARGET_OBJECTS:|ExternalProject_Add\s*\(/i.test(example),
        'sandbox may only use exported SDK targets');
      const components=name==='runtime_sandbox'?'Core Planet Pixels':'Core';
      assert(example.includes('find_package(MeridianEngine 0.5.0 EXACT CONFIG REQUIRED COMPONENTS '+components+')') &&
        example.includes('if(NOT runtime_api OR runtime_api LESS 2)') &&
        /get_target_property\(runtime_api Meridian::Core MERIDIAN_RUNTIME_API\)/.test(example),
        'sandbox needs an independent installed runtime');
    }
  }
  const headers=list.filter(f=>f.startsWith('include/'));
  return {headers,sources:list.filter(f=>f.startsWith('src/')).length,
    examples:list.filter(f=>f.startsWith('examples/consumer/')).length,
    sandbox:list.filter(f=>f.startsWith('examples/runtime_sandbox/')).length,edges};
}
function installation(sdk,source) {
  const dir=path.join(sdk,'lib/cmake/MeridianEngine');
  const targets=read(path.join(dir,'MeridianTargets.cmake'));
  const names=Array.from(targets.matchAll(/add_library\(Meridian::(\w+) STATIC IMPORTED\)/g),m=>m[1]);
  const graphics=names.includes('D3D11');
  assert.deepEqual(names,graphics?modules:modules.slice(0,3));
  const version=read(path.join(root,'CMakeLists.txt')).match(/^project\(MeridianEngine VERSION ([\d.]+) /m)[1];
  const template=read(path.join(root,'cmake/MeridianEngineConfig.cmake.in'))
    .replace('@PACKAGE_INIT@','').replaceAll('@PROJECT_VERSION@',version)
    .replaceAll('@meridian_export_components@',names.join(';')).trim();
  assert(read(path.join(dir,'MeridianEngineConfig.cmake')).trimEnd().endsWith(template),
    'installed package configuration differs from this build');
  assert(read(path.join(dir,'MeridianEngineConfigVersion.cmake')).includes('set(PACKAGE_VERSION "'+version+'")'),
    'installed package version differs from source');
  const expected=source.headers.filter(f=>graphics || f!=='include/meridian/d3d11.hpp');
  assert.deepEqual(tree(sdk,'include/'),expected,'unexpected SDK headers');
  for (const file of expected)
    assert(fs.readFileSync(path.join(root,file)).equals(fs.readFileSync(path.join(sdk,file))),
      'installed header drift '+file);
  for (const id of names) {
    const block=targets.split('set_target_properties(Meridian::'+id+' PROPERTIES')[1]?.split('\n)')[0];
    assert(block && /INTERFACE_INCLUDE_DIRECTORIES "\$\{_IMPORT_PREFIX\}\/include"/.test(block),
      'non-relocatable target '+id);
    const deps=Array.from(block.matchAll(/Meridian::(\w+)/g),m=>m[1]);
    assert.deepEqual(deps,id==='D3D11'?['Planet','Pixels']:[],'cross-component link from '+id);
  }
  return names;
}
if (require.main===module) {
  assert(process.argv.length<=3,'node tools/check-boundaries.cjs [installed SDK directory]');
  const result=sources();
  const names=process.argv[2]?installation(process.argv[2],result):[];
  console.log('implementation='+result.sources+' headers='+result.headers.length+
    ' examples='+result.examples+' sandbox='+result.sandbox+' local_includes='+result.edges+
    ' installed='+(names.join(',')||'unchecked')+' result=PASS');
}
module.exports={sources,installation};
