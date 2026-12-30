// Node keeps binary frames out of the PowerShell text pipeline.
// Usage: node labs/film.cjs out/dev-build/Release/meridian_film.exe out/flight.mp4
'use strict'
const { spawn } = require('node:child_process')
const { pipeline } = require('node:stream/promises')
const path = require('node:path')
const fs = require('node:fs')
const { randomUUID } = require('node:crypto')

if (process.argv.length !== 4) throw new Error('expected a capture executable and a new MP4 path')
const renderer = path.resolve(process.argv[2])
const dest = path.resolve(process.argv[3])
if (fs.existsSync(dest)) throw new Error('choose a new output name')
const book = path.join(__dirname, 'film.ffmeta')
const subtitles = path.join(__dirname, 'film.srt')
const temporary = path.join(path.dirname(dest), 'meridian-' + randomUUID() + '.mp4')
const args = [
  '-nostdin', '-v', 'warning', '-n',
  '-f', 'rawvideo', '-pix_fmt', 'rgba', '-video_size', '1280x720',
  '-framerate', '60', '-i', 'pipe:0', '-f', 'ffmetadata', '-i', book,
  '-f', 'srt', '-i', subtitles, '-map', '0:v:0', '-map', '2:s:0',
  '-map_metadata', '1', '-map_chapters', '1', '-an',
  '-c:s', 'mov_text', '-metadata:s:s:0', 'language=zho',
  '-metadata:s:s:0', 'handler_name=中文解说', '-disposition:s:0', '0',
  '-c:v', 'libx264', '-preset', 'fast', '-crf', '13',
  '-vf', 'scale=out_color_matrix=bt709:flags=accurate_rnd+full_chroma_int,format=yuv420p,' +
    'setparams=range=limited:color_primaries=bt709:color_trc=bt709:colorspace=bt709',
  '-x264-params', 'colorprim=bt709:transfer=bt709:colormatrix=bt709',
  '-colorspace', 'bt709', '-color_primaries', 'bt709', '-color_trc', 'bt709',
  '-pix_fmt', 'yuv420p', '-movflags', '+faststart', temporary
]
function completed(child) {
  return new Promise((resolve, reject) => {
    child.once('error', reject)
    child.once('close', code => {
      if (code === 0) resolve()
      else reject(new Error(path.basename(child.spawnfile) + ' failed with exit code ' + code))
    })
  })
}
async function record() {
  const capture = spawn(renderer, [], { stdio: ['ignore', 'pipe', 'inherit'], windowsHide: true })
  const encoder = spawn('ffmpeg', args, { stdio: ['pipe', 'ignore', 'inherit'], windowsHide: true })
  const jobs = [completed(capture), completed(encoder), pipeline(capture.stdout, encoder.stdin)]
  try {
    await Promise.all(jobs)
    fs.copyFileSync(temporary, dest, fs.constants.COPYFILE_EXCL)
    console.error('encoded=' + dest + ' bytes=' + fs.statSync(dest).size)
  } catch (error) {
    capture.kill()
    encoder.kill()
    await Promise.allSettled(jobs)
    throw error
  } finally {
    if (fs.existsSync(temporary)) fs.unlinkSync(temporary)
  }
}
record().catch(e => { console.error(e.message); process.exitCode = 1 })
