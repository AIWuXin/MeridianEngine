#!/usr/bin/env node
// Decode every video frame and compare exported subtitles and chapter
// times with the host's source files. No HTTP input is accepted.
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const {spawnSync} = require('node:child_process');
const assert = require('node:assert/strict');
const {media} = require('./guide.cjs');
const read = file => fs.readFileSync(file,'utf8').replace(/^\uFEFF/,'').replace(/\r/g,'');
function run(tool,args) {
  const out=spawnSync(tool,args,{encoding:'utf8',windowsHide:true,maxBuffer:16*1024*1024});
  if (out.error) throw out.error;
  if (out.status!==0 || out.stderr.trim()) throw new Error(tool+' '+out.stderr);
  return out.stdout;
}
function verify(video) {
  const file=path.resolve(video);
  assert.ok(fs.statSync(file).isFile(),'expected a local movie');
  const assets=path.join(__dirname,'../labs');
  const meta=read(path.join(assets,'film.ffmeta'));
  const expected=media(meta,read(path.join(assets,'film.srt')));
  const data=JSON.parse(run('ffprobe',['-v','error','-show_streams','-show_chapters',
    '-show_format','-count_frames','-of','json',file]));
  const streams=type=>data.streams.filter(item=>item.codec_type===type);
  assert.equal(streams('audio').length,0);
  assert.equal(streams('video').length,1);
  assert.equal(streams('subtitle').length,1);
  const image=streams('video')[0],text=streams('subtitle')[0];
  assert.deepEqual([image.codec_name,image.width,image.height,image.r_frame_rate,image.pix_fmt,
    image.color_space,image.color_primaries,image.color_transfer],
    ['h264',1280,720,'60/1','yuv420p','bt709','bt709','bt709']);
  assert.equal(Number(image.nb_frames),expected.duration*60);
  assert.equal(Number(image.nb_read_frames),expected.duration*60);
  assert.equal(Number(image.duration),expected.duration);
  assert.equal(Number(data.format.duration),expected.duration);
  assert.equal(text.codec_name,'mov_text');
  assert.equal(text.tags.language,'zho');
  const chapters=data.chapters.map(c=>({start:Number(c.start_time),end:Number(c.end_time),text:c.tags.title}));
  assert.deepEqual(chapters,expected.chapters);
  const srt=run('ffmpeg',['-nostdin','-loglevel','error','-xerror','-i',file,'-map','0:s:0',
    '-f','srt','-']).replace(/^\uFEFF/,'').replace(/\r/g,'');
  assert.deepEqual(media(meta,srt).cues,expected.cues);
  return {frames:Number(image.nb_read_frames),seconds:expected.duration,chapters:chapters.length,
    subtitles:expected.cues.length,bytes:fs.statSync(file).size};
}
if (require.main===module) {
  if (process.argv.length!==3) throw new Error('node tools/check-film.cjs <local.mp4>');
  const result=verify(process.argv[2]);
  console.log(Object.entries(result).map(([k,v])=>k+'='+v).join(' ')+' result=PASS');
}
module.exports={verify};
