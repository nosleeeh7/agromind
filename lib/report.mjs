// pdf-lib 1.17.1 is bundled locally to keep exports available on ESP32 Wi-Fi.
import pdf from './vendor/pdf-lib.min.cjs'
import { cultivars, sensors } from '../public/telemetry.js'

const { PDFDocument, StandardFonts, rgb } = pdf
const ink = rgb(.05,.16,.18), green = rgb(0,.42,.31), muted = rgb(.29,.38,.39)
const light = rgb(.94,.97,.96), white = rgb(1,1,1), amber = rgb(.61,.33,.04)
function stamp(ms) {
  const offset = -new Date(ms).getTimezoneOffset()
  const two = n => String(n).padStart(2, '0')
  const local = new Date(ms + 60000 * offset).toISOString().slice(0,19).replace('T', ' ')
  return local + ' UTC' + (offset >= 0 ? '+' : '-') + two(Math.floor(Math.abs(offset)/60)) + ':' + two(Math.abs(offset)%60)
}
const format = v => Number.isFinite(v) ? (Math.abs(v) > 999999 ? v.toExponential(2) : v.toFixed(2)) : '—'
const mv = v => Number.isFinite(v) ? v + ' mV' : 'Unset'

function summary(samples, key) {
  let count = 0, min = Infinity, max = -Infinity, mean = 0
  for (const { readings } of samples) {
    const value = readings[key]
    if (!Number.isFinite(value)) continue
    mean += (value - mean) / ++count
    min = Math.min(min, value)
    max = Math.max(max, value)
  }
  return [format(samples.at(-1).readings[key]), format(min), format(count ? mean : null), format(max), String(count)]
}

// Always use the full archived run, never the rolling chart or live preview.
export async function testReport(run) {
  const { samples, fieldId, name, id } = run
  const last = samples.at(-1)
  const device = last.device
  const doc = await PDFDocument.create()
  doc.setTitle('AgroMind | ' + (name || fieldId))
  doc.setSubject(fieldId + ' | ' + id)
  doc.setAuthor('AgroMind')
  const page = doc.addPage([595,842])
  const regular = await doc.embedFont(StandardFonts.Helvetica)
  const bold = await doc.embedFont(StandardFonts.HelveticaBold)
  const glyphs = new Set(regular.getCharacterSet())
  function write(x, y, value, size = 10, font = regular, color = ink, width = 523, right = false) {
    const text = Array.from(String(value).replace(/\s+/g,' '), ch =>
      glyphs.has(ch.codePointAt(0)) ? ch : '?').join('')
    const measure = font.widthOfTextAtSize(text, size)
    if (measure > width) size *= width / measure
    if (right) x -= font.widthOfTextAtSize(text, size)
    page.drawText(text, { x, y: 842 - y, font, size, color })
  }
  const band = (top, height, color) => page.drawRectangle({ x:36, y:842-top-height, width:523, height, color })
  const row = (y, label, value) => {
    write(36, y, label, 10, bold, muted)
    write(149, y, value, 10.5, regular, ink, 409)
  }
  const demo = run.source === 'demo'
  write(36, 43, 'AgroMind', 18, bold, green)
  write(559, 42, demo ? 'DEMO  /  SIMULATED' : 'LIVE  /  ESP32', 11, bold, demo ? amber : green, 230, true)
  band(55, 2, green)
  write(36, 89, 'Sensor test report', 24, bold)
  write(36, 112, name || 'Untitled draft', 13, bold, green)
  row(140, 'Field ID', fieldId)
  row(159, 'Cultivar', (cultivars[run.cultivar]?.name ?? run.cultivar) + '   /   ' + run.farmSize + ' ha')
  row(178, 'Started', stamp(run.startedAt ?? run.requestedAt))
  row(197, 'Ended', stamp(run.endedAt))
  const count = samples.length === 1 ? '1 sample' : samples.length + ' samples'
  row(216, 'Recording', count + '   /   ' + (run.reason === 'stopped' ? 'Stopped' :
    'Interrupted (' + run.reason.replaceAll('-', ' ') + ')') + (run.savedAt ? '   /   Saved' : '   /   Draft'))
  write(36, 255, 'Recorded measurements', 15, bold)
  band(269, 26, ink)
  write(46, 286, 'CHANNEL', 9, bold, white)
  const columns = [247,318,387,462,545]
  ;['FINAL','MIN','MEAN','MAX','VALID ROWS'].forEach((label, i) =>
    write(columns[i], 286, label, 9, bold, white, 75, true))
  sensors.forEach(({key,name,unit}, i) => {
    const y = 295 + 31*i
    if (i%2 === 0) band(y, 31, light)
    write(46, y+20, name + (key === 'ph' ? '' : '  ' + unit), 10, bold, ink, 145)
    summary(samples,key).forEach((value,j) =>
      write(columns[j], y+20, value, 10, j === 0 ? bold : regular, j === 0 ? green : ink, 55, true))
  })
  write(36, 504, 'Final uses the last recorded row. Statistics exclude missing values. A dash means no reading.', 10, regular, muted)
  write(36, 522, 'Last reading received   ' + stamp(last.time), 10, regular, muted)
  write(36, 561, 'Probe diagnostics', 15, bold)
  if (device) {
    const {temp, moist, ph, npk, cal} = device
    row(586, 'Temperature', temp.st + (temp.st === 'OK' ? '' : '   /   ' + temp.note))
    row(607, 'Moisture', moist.st + '   /   Signal ' + mv(moist.mv) + '   /   Dry ' + mv(cal.dry) + '   /   Wet ' + mv(cal.wet))
    row(628, 'pH probe', ph.st + '   /   Po ' + mv(ph.po) + '   /   Slope ' + (cal.slope == null ? 'Unset' : cal.slope + ' mV/pH'))
    row(649, 'pH buffers', '4.01   ' + mv(cal.p401) + '     /     6.86   ' + mv(cal.p686) + '     /     9.18   ' + mv(cal.p918))
    row(670, 'Raw NPK', npk.st + '   /   RS485 at ' + npk.baud + ' baud')
    write(36,697,'The probe updates NPK about every three seconds. Consecutive rows may repeat a reading.',10,regular,muted)
  } else {
    write(36,586,demo ? 'This test used simulated values. No physical probe readings were collected.' :
      'This device did not supply a calibration snapshot.', 10.5, regular, muted)
  }
  band(720, 40, light)
  write(48,745,'Export CSV from Test History for the individual measurements and timestamps.',10.4,bold,green)
  band(782, 1, muted)
  write(36,803,'RUN   ' + id, 9, regular, muted)
  write(559,803,'AGROMIND   /   01',9,bold,green,160,true)
  return doc.save()
}
