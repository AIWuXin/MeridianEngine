// Validate the installed lab's indexed atlas without rendering or a GPU.
'use strict';
const fs=require('node:fs');
const path=require('node:path');
const assert=require('node:assert/strict');
function unpack(buffer) {
  let pos=0;
  const word=()=>{pos+=4;return buffer.readUInt32LE(pos-4)};
  assert.equal(word(),0x3141524d);
  const w=word(),h=word(),banks=word(),count=word();
  assert(w>0 && w<=4096 && h>0 && h<=4096);
  assert.equal(banks,3);
  assert.equal(buffer.length,20+banks*64+40*count+w*h);
  const colors=Array.from({length:banks},()=>Array.from({length:16},word));
  for(const c of colors) assert(c.every(ink=>ink<=0xffffff));
  const images=new Map(),occupied=new Uint8Array(w*h);
  const data=buffer.subarray(buffer.length-w*h);
  let paints=0;
  for(let i=0;i<count;++i) {
    const id=buffer.toString('ascii',pos,pos+16).split('\0')[0];
    pos+=16;
    assert(/^[a-z]+[0-9]*$/.test(id) && !images.has(id),id);
    const x=word(),y=word(),sx=word(),sy=word(),px=word()|0,py=word()|0;
    assert(sx>0 && sy>0 && x+sx<=w && y+sy<=h,id);
    const bytes=Buffer.alloc(sx*sy);
    let sides=0;
    for(let j=0;j<sy;++j) for(let k=0;k<sx;++k) {
      const p=(y+j)*w+x+k;
      assert.equal(occupied[p],0,'overlap '+id);
      occupied[p]=1;
      const ink=data[p];
      bytes[j*sx+k]=ink;
      if(ink===255) continue;
      assert(ink<16,'out of palette '+id);
      ++paints;
      if(j===0) sides|=1;
      if(k===0) sides|=2;
      if(j===sy-1) sides|=4;
      if(k===sx-1) sides|=8;
    }
    assert.equal(sides,15,'empty border '+id);
    images.set(id,{sx,sy,px,py,bytes});
  }
  for(let j=0;j<data.length;++j) if(!occupied[j]) assert.equal(data[j],255,'orphan ink');
  return {colors,images,paints};
}
function check(file,earlier) {
  const input=fs.readFileSync(file);
  assert(input.equals(require('../labs/fixtures/coast.cjs')),'stale atlas');
  const {colors,images,paints}=unpack(input);
  assert.equal(images.size,159);
  for(const name of ['wall0','wall1','gate0','gate1','bastion','court','crown','row0','row1','row2','row3','span','rail','barrier']) {
    const r=images.get(name);
    assert(r && r.px>0 && r.px<r.sx && r.py>0 && r.py<r.sy,name);
  }
  for(const name of ['town','walk','step']) {
    for(let i=0;i<(name==='step'?40:20);i++) {
      const r=images.get(name+i);
      assert(r && r.sy-r.py>=0 && r.sy-r.py<=7,name+i+' feet');
    }
  }
  let retained=0;
  if(earlier) {
    const prev=unpack(fs.readFileSync(earlier));
    assert.deepEqual(prev.colors,colors);
    for(const [id,v] of prev.images) {
      assert.deepEqual(images.get(id),v,id+' color, mask or pivot changed');
      ++retained;
    }
  }
  return {regions:images.size,colorsPerBank:16,paints,banks:colors.length,retained};
}
if(require.main===module) {
  const {regions,colorsPerBank,paints,banks,retained}=check(
    process.argv[2]||path.join(__dirname,'../labs/fixtures/coast.atlas'),process.argv[3]);
  console.log('regions='+regions+' colors='+colorsPerBank+' pixels='+paints+
    ' banks='+banks+' retained='+retained+' result=PASS');
}
module.exports={check,unpack};
