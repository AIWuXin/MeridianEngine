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
function write(root) {
  const get=file=>fs.readFileSync(path.join(root,'source',file),'utf8').replace(/\r/g,'');
  const pages={'README.md':get('tools/web/sdk.md')};
  for (const page of ['RUNTIME.md','TEMPORAL.md']) pages['api/'+page]=chapter(get('docs/'+page));
  for (const name of ['Rivergate/README.md','exact_windows/README.md'])
    pages[name]=fs.readFileSync(path.join(root,name),'utf8');
  for (const [name,body] of Object.entries(pages)) {
    for (const [,label,url] of body.matchAll(links)) {
      const file=path.posix.join(path.posix.dirname(name),url);
      assert.match(file,/^(README\.md$|api\/|sdk\/|Rivergate\/|exact_windows\/)/u,'outside SDK '+url);
      if (!Object.hasOwn(pages,file))
        assert.ok(fs.statSync(path.join(root,file)).isFile(),'missing link '+label+' in '+name);
    }
  }
  fs.mkdirSync(path.join(root,'api'));
  for (const [name,body] of Object.entries(pages)) if (!name.includes('/') || name.startsWith('api/'))
    fs.writeFileSync(path.join(root,name),body,{flag:'wx'});
}
if (require.main===module) write(process.argv[2]);
module.exports={chapter,write};
