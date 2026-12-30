#!/usr/bin/env node
// Reproduce the 1280x720 reference stills with the native render path.
// Compare RGB before video encoding. Ignore alpha in the swap target.
'use strict';
const fs=require('node:fs');
const path=require('node:path');
const {spawnSync}=require('node:child_process');
const assert=require('node:assert/strict');
const art=path.join(__dirname,'../docs/figures');
const W=1280,H=720;
const aliases={
  bridge:'zoom-crossing--3',convoy:'zoom-convoy',district:'zoom-site-152',ferry:'zoom-ferry',
  harbor:'zoom--33',inspection:'zoom-reasons',orbit:'zoom-1770',planner:'zoom-walk-after',
  population:'zoom-census-1590',tide:'zoom-exchange',town:'zoom-235',worker:'zoom-work-141'
};
const series=['world','city','streets','capital','shifts','visits'];
function bmp(name) {
  if (Object.hasOwn(aliases,name)) return aliases[name]+'.bmp';
  const group=name.split('-')[0];
  assert(series.slice(1).includes(group),'unmapped still '+name);
  return (group==='shifts' || group==='visits'?'zoom-':'')+name+'.bmp';
}
function capture(dir,exe) {
  const bin=path.resolve(exe);
  assert(fs.statSync(bin).isFile() && /^(meridian_gpu|meridian_gpu\.exe)$/i.test(path.basename(bin)));
  assert(fs.readFileSync(path.join(path.dirname(bin),'coast.atlas')).equals(
    fs.readFileSync(path.join(__dirname,'../labs/fixtures/coast.atlas'))),'wrong lab atlas');
  fs.mkdirSync(dir); // Require a new destination, never replace the baseline.
  for (const key of series) {
    const command='capture-'+key;
    const result=spawnSync(bin,[command],{cwd:dir,windowsHide:true,encoding:'utf8'});
    if (result.error) throw result.error;
    fs.writeFileSync(path.join(dir,command+'.txt'),result.stdout+result.stderr,{flag:'wx'});
    assert(result.status===0 && /result=PASS\b/.test(result.stdout),command+' failed: '+result.stderr);
    console.log(command+' '+result.stdout.split(/\r?\n/)[0]);
  }
}
function reference(file) {
  const png=fs.readFileSync(file);
  assert.deepEqual([png.readUInt32BE(16),png.readUInt32BE(20),png[24],png[25]],[W,H,8,2]);
  const result=spawnSync('ffmpeg',['-nostdin','-loglevel','error','-xerror','-threads','1',
    '-i',file,'-frames:v','1','-threads','1','-pix_fmt','rgb24','-f','rawvideo','pipe:1'],
    {windowsHide:true,maxBuffer:W*H*4});
  if (result.error) throw result.error;
  assert.equal(result.status,0,String(result.stderr));
  assert.equal(result.stdout.length,W*H*3);
  return result.stdout;
}
function compare(rgb,data) {
  assert.equal(rgb.length,W*H*3);
  assert.equal(data.length,54+W*H*4);
  assert.equal(data.toString('ascii',0,2),'BM');
  assert.deepEqual([data.readUInt32LE(10),data.readInt32LE(18),data.readInt32LE(22),
    data.readUInt16LE(28),data.readUInt32LE(30)],[54,W,-H,32,0]);
  let changed=0,peak=0,first=-1;
  for (let i=0,k=54;i<rgb.length;i+=3,k+=4) {
    const diff=Math.max(Math.abs(rgb[i]-data[k+2]),Math.abs(rgb[i+1]-data[k+1]),
      Math.abs(rgb[i+2]-data[k]));
    if (diff) {
      if (!changed) first=i/3;
      ++changed;
      peak=Math.max(peak,diff);
    }
  }
  return {changed,peak,first};
}
function check(dir) {
  const names=fs.readdirSync(art).filter(f=>f.endsWith('.png')).sort();
  const paths=new Set();
  let changed=0;
  for (const file of names) {
    const image=bmp(file.slice(0,-4));
    assert(!paths.has(image),'duplicate reference '+image);
    paths.add(image);
    const r=compare(reference(path.join(art,file)),fs.readFileSync(path.join(dir,image)));
    if (r.changed) console.error(file+' source='+image+' changed='+r.changed+
      ' max_channel_error='+r.peak+' first_xy='+(r.first%W)+','+Math.floor(r.first/W));
    changed+=r.changed;
  }
  assert.equal(paths.size,41,'unexpected still set');
  return {frames:paths.size,pixels:paths.size*W*H,changed};
}
if (require.main===module) {
  const [target,program,...rest]=process.argv.slice(2);
  assert(target && !rest.length,'node tools/check-figures.cjs <captures> [path to meridian_gpu.exe]');
  const dir=path.resolve(target);
  if (program) capture(dir,program);
  const r=check(dir);
  console.log('frames='+r.frames+' pixels='+r.pixels+' changed='+r.changed+
    ' result='+(r.changed?'DIFFERENT':'PASS'));
  if (r.changed) process.exitCode=1;
}
module.exports={bmp,compare,check};
