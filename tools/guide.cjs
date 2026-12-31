// Build the offline manual from Markdown converted by package.ps1.
// All assets and measurements stay local. No server or runtime packages.
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const {check,linkedTrace} = require('./check-results.cjs');
const {checkRevisit}=require('./check-revisit.cjs');
const {posix} = path;
const read = file => fs.readFileSync(file,'utf8').replace(/^\uFEFF/,'').replace(/\r/g,'');
const write = (file,body) => {
  fs.mkdirSync(path.dirname(file),{recursive:true});
  fs.writeFileSync(file,body.trimEnd()+'\n',{flag:'wx'});
};
const assert = (ok,msg) => {if (!ok) throw new Error(msg);};
const html = str => String(str).replaceAll('&','&amp;').replaceAll('<','&lt;')
  .replaceAll('>','&gt;').replaceAll('"','&quot;').replaceAll("'",'&#39;');
const title = input => input.replace(/<[^>]*>/g,'').trim();
const rel = (current,dest) => posix.relative(posix.dirname(current),dest);
const pad = n => String(n).padStart(2,'0');
const clock = t => pad(Math.floor(t/60))+':'+pad(Math.floor(t%60));
const names = {
  'README.html':'总览与快速开始',
  'docs/VIEWER.html':'查看器操作',
  'docs/BUILD.html':'构建与接入',
  'docs/TEMPORAL.html':'精确时间窗口 API',
  'examples/exact_windows/README.html':'命令截断与流式事件',
  'docs/TEMPORAL-REPORT.html':'0.5.0 三千万人验收',
  'docs/benchmarks/Temporal/README.html':'复现时间推进实验',
  'docs/benchmarks/Temporal/PROFILE.html':'成本剖析与基线',
  'docs/benchmarks/Temporal/EXPERIMENTS.html':'优化取舍与复原实验',
  'docs/benchmarks/Temporal/CHANGES.html':'0.5.0 源码差量',
  'docs/benchmarks/Temporal/MEASUREMENTS.html':'逐窗、逐日与分配数据',
  'docs/benchmarks/Temporal/CONFIRMATION.html':'交互窗口与全员分配复测',
  'docs/RUNTIME.html':'运行时与安装包接入',
  'examples/runtime_sandbox/README.html':'双岸粮运操作与改规则',
  'docs/RUNTIME-REPORT.html':'0.4.0 运行时验收与性能',
  'docs/benchmarks/Runtime/README.html':'复现运行时测量',
  'docs/benchmarks/Runtime/MEASUREMENTS.html':'运行时逐窗与逐日测量',
  'ARCHITECTURE.html':'架构与职责',
  'docs/SS-REPORT.html':'SS 确定性与吞吐实测',
  'docs/SS-CONTRACT.html':'模拟边界与回放契约',
  'docs/benchmarks/SS/README.html':'复现 SS 实验',
  'docs/benchmarks/SS/MEASUREMENTS.html':'SS 测量与逐日数据',
  'docs/PLANET.html':'星球与等距画面',
  'docs/METROPOLIS.html':'双岸城与十万人通勤',
  'docs/ACCESS_FLOW.html':'取水与服务队列',
  'docs/ROUTING.html':'路线与运输',
  'docs/RANGES.html':'成批出行与分区',
  'docs/CONNECTED.html':'跨城干线与共同排队',
  'docs/SERVICES.html':'班次与预测',
  'docs/SETTLEMENTS.html':'乡镇通勤',
  'docs/MATCHING.html':'人员与名额分配',
  'docs/METERS.html':'工序与连续计量',
  'docs/HISTORY.html':'因果记录',
  'docs/STATE.html':'状态与存读档',
  'docs/BENCHMARKS.html':'0.2.0 性能与边界',
  'results.html':'0.2.0 原始记录索引'
};
const groups = {Quick:'规则样例',Map:'球面与地理',Core:'调度与通行',
  Meters:'计量与预测',World:'综合模拟',Scale:'城市规模',Settlements:'乡镇通勤',Ranges:'成批出行',
  Paced:'绘制与定速',Recording:'带参数的重演',Retention:'静止街区复用',Year:'全年运行',Access:'局部服务队列',Basins:'人口疏密',City:'双岸大城',Capital:'全球联动'};
function docsPage(target,content,version,sourceLink='',labels=names) {
  const label=labels[target];
  assert(label,'unknown manual page '+target);
  const up=dest=>rel(target,dest);
  const menu=Object.entries(labels).map(([to,name])=>
    '<a href="'+up(to)+'"'+(target===to?' aria-current="page"':'')+'>'+name+'</a>').join('\n');
  const entries=[];
  const block=content.replace(/<(h[23]) id="([^"]+)">(.+?)<\/\1>/g,(s,tag,id,text)=>{
    if (tag==='h2') entries.push('<a href="#'+id+'">'+title(text)+'</a>');
    return '<'+tag+' id="'+id+'">'+text+'<a class="anchor" href="#'+id+'" aria-label="此节链接">#</a></'+tag+'>';
  }).replace(/<table>[\s\S]*?<\/table>/g,table=>
    '<div class="table-wrap" role="region" aria-label="数据表" tabindex="0">'+table+'</div>');
  const sections=entries.length>2?'<nav class="localnav" aria-label="本页章节">'+entries.join('')+'</nav>':'';
  const body=block.replace('</h1>','</h1>'+sections);
  return `<!doctype html>
<html lang="zh-CN">
<head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>${label} · Meridian Engine ${version}</title>
<link rel="stylesheet" href="${up('site.css')}"><script src="${up('site.js')}" defer></script>
</head><body id="top">
<a class="skip" href="#main">跳到正文</a>
<header class="mast"><div class="bar">
  <a class="brand" href="${up('../index.html')}"><i aria-hidden="true"></i>Meridian <span>Engine</span></a>
  <nav aria-label="主目录"><a href="${up('../index.html')}">离线导览</a><a href="${up('docs/VIEWER.html')}">查看器</a>
    <a href="${up(labels['SDK.html']?'SDK.html':'docs/BUILD.html')}">SDK</a><a href="${up('results.html')}">测试记录</a></nav>
</div></header>
<div class="book">
  <aside><details open><summary>手册目录　${version}</summary><nav aria-label="手册">${menu}</nav></details></aside>
  <main id="main"><div class="path"><span>Meridian　/　${label}</span>${sourceLink}</div>
  ${body}</main>
</div>
<footer><div class="bar"><a href="${up('../index.html')}">回到导览</a><a href="#top">返回顶部 ↑</a></div></footer>
</body></html>`;
}
// ConvertFrom-Markdown can turn every Chinese heading into "section-N",
// yet leave a Markdown fragment encoded as its Chinese title. Keep URLs
// stable when sections are reordered, including links inside a single file.
function localHeadings(input) {
  const pages={};
  for (const [file,body] of Object.entries(input)) {
    const reserved=new Set(Array.from(body.matchAll(/\bid="([^"]+)"/g),m=>m[1]));
    pages[file]=body.replace(/<h([1-6]) id="(section(?:-\d+)?)">(.+?)<\/h\1>/g,
      (original,level,id,content)=>{
        const text=title(content);
        if (!/^[\p{L}\p{N} ]+$/u.test(text) || !/\p{Script=Han}/u.test(text)) return original;
        const heading=text.toLowerCase().replaceAll(' ','-');
        let unique=heading,n=1;
        while (reserved.has(unique)) unique=heading+'-'+n++;
        reserved.add(unique);
        return original.replace('id="'+id+'"','id="'+unique+'"');
      });
  }
  return pages;
}
const sdkPage='tools/web/sdk.md';
const pageFor=file=>file===sdkPage?'SDK.html':file.replace(/\.md$/,'.html');
// SDK README paths are relative to the extracted kit. The standalone
// viewer edition has only the Markdown source, not a packaged SDK guide.
function resolveLink(input,file,part) {
  assert(part && !/^(?:[\w+.-]+:|\/|\\)/.test(part) && !part.includes('\\'),'nonlocal link '+part);
  const sdk=file===sdkPage;
  let to=posix.normalize(posix.join(sdk?'.':posix.dirname(file),part));
  assert(to!=='..' && !to.startsWith('../'),'outside documentation '+to);
  if (sdk) {
    if (!to.endsWith('.md')) return '../'+to;
    to=to.replace(/^api\//,'docs/').replace(/^Rivergate\//,'examples/runtime_sandbox/')
      .replace(/^exact_windows\//,'examples/exact_windows/');
    assert(Object.hasOwn(input,to),'missing SDK chapter '+to);
  }
  return Object.hasOwn(input,to)?pageFor(to):'../source/'+to;
}
function manual(input,dir,version,labels) {
  const links = [];
  for (const [file,source] of Object.entries(localHeadings(input))) {
    const page=pageFor(file);
    // The manual mirrors source/. Markdown references point to the
    // corresponding HTML pages. Source files and figures stay in source/.
    const body=source.replace(/(href|src)="([^"]+)"/g,(text,kind,url)=>{
      if (url.startsWith('#')) return text;
      const [part,anchor]=url.split('#');
      const resolved=resolveLink(input,file,part);
      links.push([file,resolved]);
      return kind+'="'+rel(page,resolved)+(anchor?'#'+anchor:'')+'"';
    });
    const md='<a href="'+rel(page,file===sdkPage?'../README.md':'../source/'+file)+'">Markdown 源文</a>';
    write(path.join(dir,page),docsPage(page,body,version,md,labels));
  }
  for (const [from,to] of links)
    assert(fs.existsSync(path.resolve(dir,to)),from+' missing '+to);
  for (const page of Object.keys(labels))
    if (page!=='results.html') assert(fs.existsSync(path.join(dir,page)),'missing page '+page);
}
function media(meta,srt) {
  const chapters=meta.split('[CHAPTER]').slice(1).map(row=>{
    const rec=Object.fromEntries(row.trim().split('\n').map(line=>line.split('=')));
    assert(rec.TIMEBASE==='1/1000','unsupported time scale');
    return {start:Number(rec.START)/1000,end:Number(rec.END)/1000,text:rec.title};
  });
  chapters.forEach((c,i)=>{
    assert(c.start===(i?chapters[i-1].end:0) && c.end>c.start && c.text,'chapter '+i);
  });
  assert(chapters.length,'missing chapters');
  const duration=chapters.at(-1).end;
  const stamp=t=>{
    const parts=t.split(/[:,]/).map(Number);
    assert(parts.length===4,'invalid timestamp');
    return parts[0]*3600+parts[1]*60+parts[2]+parts[3]/1000;
  };
  const cues=srt.trim().split(/\n\s*\n/).map((block,i)=>{
    const [n,times,...lines]=block.split('\n');
    assert(+n===i+1 && lines.length,'cue order');
    const [start,end]=times.split(' --> ').map(stamp);
    assert(start>=0 && end>start && end<=duration,'cue time '+n);
    return {start,end,text:lines.join('\n')};
  });
  cues.forEach((c,i)=>assert(!i || cues[i-1].end<=c.start,'overlapping cues '+i));
  return {duration,chapters,cues};
}
// Only expose the integer observations used by the comparison panel.
// Pin the addresses and the sampled moments to the recorded stills.
function commute(log) {
  const lines=log.split(/\r?\n/).filter(line=>line.startsWith('case_closed='));
  assert(lines.length===2,'expected two bridge policies');
  return lines.map((line,i)=>{
    const raw=Object.fromEntries(line.trim().split(/\s+/).map(field=>field.split('=')));
    const value=key=>{
      assert(/^\d+$/.test(raw[key]) && Number.isSafeInteger(+raw[key]),'invalid '+key);
      return +raw[key];
    };
    const data={};
    for (const key of ['leaves','admitted','first_wait','bridge_wait','arrival','target','complete','deadline'])
      data[key]=value(key);
    data.members=[0,1,2,3].map(n=>value('member_'+n));
    assert(value('case_closed')===i && value('global_row')===34232 && value('team_id')===8558 &&
      value('house')===1618 && value('job')===1697 && data.target===2146 && data.deadline===800,
      'case and recorded images differ');
    assert(data.members.every(t=>t===data.arrival) && data.arrival===(i?402:243) &&
      data.arrival+1+Math.ceil(data.target/4)===data.complete,'case work progress differs');
    assert(data.leaves===171 && data.admitted===(i?325:230) && data.first_wait===(i?294:0) &&
      data.bridge_wait===(i?31:0),'case road times differ');
    return data;
  });
}
function yearTables(results) {
  const labels=['地区与运输','增加工序','再加乡镇通勤','通勤 · 人口疏密','双岸街道与返程'];
  const data=['year','year-jobs','year-local','year-basins','year-capital'].map(name=>{
    const job=results.reports.find(t=>t.name===name);
    const step=job.stats.find(s=>s.label==='all_ticks');
    assert(step && step.n===2160000,'incorrect year '+name);
    return {job,...step};
  });
  const cap=Math.max(12.5,...data.map(d=>d.max))*1.05;
  const pct=value=>(value/cap*100).toFixed(4)+'%';
  const table=data.map(({job,mean,p99,max},i)=>{
    const href='source/docs/benchmarks/Year/'+job.name+'.txt';
    return '<tr><td><a href="'+href+'">'+labels[i]+'</a></td>'+
      [mean,p99,max].map(v=>'<td>'+v.toFixed(3)+'</td>').join('')+
      '</tr><tr aria-hidden="true"><td class="bars" colspan="4"><div>'+
      '<span style="width:'+pct(max)+'"></span><i style="width:'+pct(p99)+
      '"></i><b style="left:'+pct(12.5)+'"></b></div></td></tr>';
  }).join('\n');
  const message=data.slice(2).map(({job},i)=>{
    const m=job.metrics;
    return ['均匀分布实验','人口疏密实验','双岸联动实验'][i]+'有 '+m['over_12.5_ms'].toLocaleString('en-US')+
      ' 步超过单步预算，年末模拟积压为 '+m.final_synthetic_backlog_ms.toFixed(3)+' 毫秒。';
  }).join('');
  const timeline=data.map(({job},i)=>{
    assert(job.timeline?.length===12 && job.timeline.every(w=>w.working && w.private && w.peak),
      'missing monthly memory samples '+job.name);
    return {name:job.name,label:labels[i],months:job.timeline};
  });
  return {table,message,timeline};
}
function pacedTable(results) {
  const trials=[
    ['capital-view','1080p 基准'],['capital-uhd','4K 基准'],
    ['detail-off-a','4K 关闭 A'],['detail-on-a','4K 开启 A'],
    ['detail-on-b','4K 开启 B'],['detail-off-b','4K 关闭 B']
  ];
  const cell=(value,over)=>'<td'+(over?' class="overtime"':'')+'>'+value+'</td>';
  const body=trials.map(([key,label])=>{
    const entry=results.reports.find(row=>row.name===key);
    assert(entry,'missing paced result '+key);
    const step=entry.stats.find(s=>s.label==='sim_plus_extract');
    const frame=entry.stats.find(s=>s.label==='paced_frame');
    const m=entry.metrics;
    assert(step && step.n===6000 && frame && m.frame_slots===4500 &&
      frame.n+m.missed_frame_slots===4500,'incomplete pacing record '+key);
    const href='source/docs/benchmarks/'+entry.suite+'/'+key+'.txt';
    return '<tr><th scope="row"><a href="'+href+'">'+label+'</a></th>'+
      cell(step.p99.toFixed(3),step.p99>12.5)+cell(m.late_sim_completions,m.late_sim_completions>0)+
      cell(frame.p50.toFixed(3))+cell(frame.p99.toFixed(3),frame.p99>1000/60)+
      cell(frame.max.toFixed(3),frame.max>1000/60)+cell(m.missed_frame_slots,m.missed_frame_slots>0)+
      cell(m.reused_frames===undefined?'—':m.reused_frames)+'</tr>';
  }).join('');
  return '<div tabindex="0" role="region" aria-label="八倍速飞行的帧与模拟步耗时"><table>'+
    '<thead><tr><th>场景与原始数据</th><th>步 P99</th><th>延迟完成步</th><th>帧 P50</th>'+
    '<th>帧 P99</th><th>最慢帧</th><th>错过刷新</th><th>复用帧</th></tr></thead>'+
    '<tbody>'+body+'</tbody></table></div>';
}
function replayTable(replay) {
  const points=[...replay.points].sort((a,b)=>b.original-a.original || a.tick-b.tick);
  const slow=points[0],repeated=points.filter(p=>p.elapsed.every(ms=>ms>12.5)).length;
  const millisecond=ms=>'<td'+(ms>12.5?' class="overtime"':'')+'>'+ms.toFixed(4)+'</td>';
  const body=points.map(p=>'<tr><th scope="row">'+(1+Math.floor(p.tick/6000))+' 天 · '+
    p.tick%6000+' 步</th>'+[p.original,...p.elapsed].map(millisecond).join('')+'</tr>').join('');
  return '<p>均匀乡镇组最慢的一步用时 '+slow.original.toFixed(4)+' 毫秒。重新建立同一世界后，这一步用时 '+
    slow.elapsed.map(x=>x.toFixed(4)).join('、')+' 毫秒。原记录中最慢的 '+points.length+
    ' 步里，三次复测均超过 12.5 毫秒的有 '+repeated+' 步。</p>'+
    '<p class="note">按原耗时降序排列，单位为毫秒。橙色表示超过单步预算。复测先连续推进到年末，再分别用 '+
    replay.trials[1].lanes+' 路和 '+replay.trials[2].lanes+' 路从第 '+replay.start/6000+
    ' 天结束时恢复。两次读档逐步核对交通计数，年末各有 '+replay.bytes.toLocaleString('en-US')+
    ' 个规范字节与连续运行相同。原年度记录另用审计值核对。</p>'+
    '<div tabindex="0" role="region" aria-label="乡镇通勤的重复计时"><table>'+
    '<thead><tr><th>日期 · 日内步号</th><th>原记录</th><th>连续 '+replay.trials[0].lanes+' 路</th>'+
    '<th>恢复 '+replay.trials[1].lanes+' 路</th><th>恢复 '+replay.trials[2].lanes+' 路</th></tr></thead><tbody>'+
    body+'</tbody></table></div>';
}
function records(r) {
  const options=r.suites.map(id=>'<option value="'+id+'">'+id+' · '+(groups[id]||id)+'</option>').join('');
  const list=r.reports.map(item=>{
    const log='../source/docs/benchmarks/'+item.suite+'/'+item.name+'.txt';
    const rows=item.stats.map(m=>'<tr><td>'+html(m.label)+'</td><td>'+m.n+'</td>'+
      [m.mean,m.p50,m.p95,m.p99,m.max].map(v=>'<td>'+v.toFixed(5)+'</td>').join('')+'</tr>');
    const table=rows.length?
      '<table><thead><tr><th>采样</th><th>次数</th><th>平均</th><th>P50</th><th>P95</th><th>P99</th><th>最慢</th></tr></thead><tbody>'+
        rows.join('')+'</tbody></table>':'<p>此项记录总量或正确性，请查看原始日志。</p>';
    return '<details data-suite="'+item.suite+'"><summary><span>'+item.suite+' / '+
        item.name+'</span><small>'+html(groups[item.suite]||item.suite)+'</small></summary>'+
        '<div class="measure"><p><a href="'+log+'">原始日志</a><code>'+html(item.command)+
        '</code></p>'+table+'</div></details>';
  }).join('\n');
  return `<h1>0.2.0 原始记录索引</h1><p>0.3.0 的 <a href="docs/SS-REPORT.html">SS 实测报告</a>与<a href="docs/benchmarks/SS/MEASUREMENTS.html">逐项测量</a>单独收录。</p>
<p>${r.suites.length} 组、${r.cases} 项负载通过一致性检查，另有 ${r.comparisons} 项跨记录比对。展开条目查看命令和采样值。单位为毫秒，耗时没有参与正确性判定。</p>
<p>各程序的采样范围不同。请先看<a href="docs/BENCHMARKS.html">测量说明</a>，再比较相同负载。</p>
<div class="records">
<div class="filters">
<label>实验组<select id="suite"><option value="">全部</option>${options}</select></label>
<label>搜索命令或采样<input type="search" id="query" placeholder="如 local-view 或 all_ticks"></label>
<output id="shown" for="query suite" aria-live="polite"></output></div>
${list}</div>`;
}
function book(root,input,version,results) {
  const dir=path.join(root,'guide');
  const assets=path.join(__dirname,'web');
  for (const name of ['site.js','site.css']) write(path.join(dir,name),read(path.join(assets,name)));
  const labels=Object.hasOwn(input,sdkPage)?{'SDK.html':'Windows SDK 快速接入',...names}:names;
  manual(input,dir,version,labels);
  write(path.join(dir,'results.html'),docsPage('results.html',records(results),version,'',labels));
  return Object.keys(labels).length;
}
function build(root,input,version,runtime=false) {
  const src=path.join(root,'source');
  const assets=path.join(__dirname,'web');
  const results=check(path.join(src,'docs/benchmarks'));
  assert(Object.hasOwn(input,sdkPage)===runtime,'SDK homepage and package type disagree');
  const pages=book(root,input,version,results);
  if (runtime) {
    console.log('pages='+pages+' mode=runtime');
    return;
  }
  const file=media(read(path.join(src,'labs/film.ffmeta')),read(path.join(src,'labs/film.srt')));
  const frontend=yearTables(results);
  const traces=Object.fromEntries(['open','trunk','local','shut'].map(key=>[key,
    linkedTrace(read(path.join(src,'docs/benchmarks/City/linked-'+key+'.txt')))]));
  const values={
    REVISIT:replayTable(checkRevisit(path.join(src,'docs/benchmarks'))),
    PACED:pacedTable(results),
    CROSSINGS:JSON.stringify(traces),
    VERSION:version,DURATION:clock(file.duration),CASES:results.cases,
    PROOF:JSON.stringify(commute(read(path.join(src,'docs/benchmarks/Capital/capital-case.txt')))),
    VIEWER:'Meridian-Viewer-'+version+'-Win64.zip',
    SDK:'Meridian-SDK-'+version+'-MSVC-x64.zip',SOURCE:'Meridian-Source-'+version+'.zip',
    CHAPTERS:'<div>'+file.chapters.map(c=>
      '<button data-at="'+c.start+'"><span>'+clock(c.start)+'</span>'+html(c.text)+'</button>').join('')+'</div>',
    CUES:JSON.stringify(file.cues).replaceAll('<','\\u003c'),
    TIMINGS:frontend.table,OUTLIERS:frontend.message,WINDOWS:JSON.stringify(frontend.timeline)
  };
  const home=read(path.join(assets,'home.html')).replace(/@@([A-Z]+)@@/g,(_,key)=>{
    assert(values[key]!==undefined,'missing field '+key);
    return values[key];
  });
  write(path.join(root,'index.html'),home);
  console.log('pages='+pages+' cases='+results.cases+
    ' chapters='+file.chapters.length+' captions='+file.cues.length+' duration='+file.duration);
}
if (require.main===module) {
  const [, ,folder,version,mode]=process.argv;
  const runtime=mode==='--runtime';
  assert(folder && (runtime?version==='0.5.0':!mode && /^\d+\.\d+\.\d+$/.test(version)),
    'usage: guide.cjs output version [--runtime] < html.json');
  build(path.resolve(folder),JSON.parse(read(0)),version,runtime);
}
module.exports={media,records,yearTables,docsPage,commute,replayTable,pacedTable,localHeadings,resolveLink};
