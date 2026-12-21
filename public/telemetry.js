// Old labels are retained solely for archived test metadata.
export const cultivars = {
  mestiso20: { name:'Mestiso 20 (NSIC Rc 204H)' },
  nsic_rc222: { name:'NSIC Rc 222' },
  kohaku: { name:'Kohaku Yellow' },
  nsic_rc160: { name:'NSIC Rc 160' },
  nsic_rc480: { name:'NSIC Rc 480' }
}
export const sensors = [
  { key: 'n', name: 'Nitrogen (N)', tone: 'blue', unit: 'mg/kg', badge: 'RS485 Probe' },
  { key: 'p', name: 'Phosphorus (P)', tone: 'amber', unit: 'mg/kg', badge: 'RS485 Probe' },
  { key: 'k', name: 'Potassium (K)', tone: 'violet', unit: 'mg/kg', badge: 'RS485 Probe' },
  { key: 'ph', name: 'Sample pH', tone: 'green', unit: 'pH', badge: 'pH Probe' },
  { key: 'moisture', name: 'Soil Moisture', tone: 'cyan', unit: '%', badge: 'Capacitive', icon: 'drop' },
  { key: 'temp', name: 'Capsule Temperature', tone: 'red', unit: '°C', badge: 'DS18B20 OneWire', icon: 'thermo' }
]
const get = id => document.getElementById(id)
const set = (id, value) => { get(id).textContent = value }
const clamp = n => Math.max(0, Math.min(1,n))
export const measured = (key, value) => Number.isFinite(value) ? value.toFixed(key === 'ph' ? 2 : 1) : '—'
const valid = (key, v) => Number.isFinite(v) && (key === 'temp' || v >= 0)
  && (key !== 'ph' || v <= 14) && (key !== 'moisture' || v <= 100)

// These templates contain only fixed sensor descriptors. Device and field
// values are always written through textContent or numeric DOM properties.
export function prepareTelemetry() {
  get('sensors').innerHTML = sensors.map(({key,name,tone,badge,unit,icon}) => {
    const tag = `<span class="badge" id="tag-${key}">${badge}</span>`
    const spark = `<svg class="spark" viewBox="0 0 96 30" preserveAspectRatio="none" aria-hidden="true"><path id="spark-${key}" vector-effect="non-scaling-stroke"/></svg>`
    const track = `<div class="track"><i id="bar-${key}" style="width:0"></i></div>`
    const detail = `<small class="sensor-detail" id="detail-${key}" hidden></small>`
    const value = `<strong id="val-${key}">—</strong> ${unit}`
    if (icon) return `<article class="panel sensor secondary ${tone}">
      <span class="box"><svg><use href="#${icon}"/></svg></span>
      <div><h3>${name}</h3>${value}${track}${detail}</div>${spark}${tag}</article>`
    return `<article class="panel sensor ${tone}">
      <div class="row"><h3>${name}</h3>${tag}</div>
      <div class="reading">${value}${spark}</div>${detail}</article>`
  }).join('')
}

function trend(key, samples) {
  const values = samples.slice(-48).map(row => row.readings[key])
  const numbers = values.filter(Number.isFinite)
  if (numbers.length < 2) return ''
  const low = Math.min(...numbers)
  const range = Math.max(...numbers) - low
  return values.map((v, i) => {
    if (!Number.isFinite(v)) return ''
    const x = 2 + 92*i/(values.length-1)
    const y = range ? 27 - 24*(v-low)/range : 15
    return (Number.isFinite(values[i-1]) ? 'L' : 'M') + x.toFixed(1) + ' ' + y.toFixed(1)
  }).join(' ')
}

const number = (value, suffix = '') => Number.isFinite(value) ? value+suffix : '—'
const millivolts = value => number(value,' mV')
const statusTone = status => ({ OK:'green', CHECK:'amber', FAIL:'red' })[status] || 'unknown'

function displayDiagnostics(device, ap) {
  const { cal = {}, ph = {}, moist = {}, npk = {} } = device || {}
  const buffers = [['4.01',cal.p401],['6.86',cal.p686],['9.18',cal.p918]]
  const phMissing = !Number.isFinite(cal.slope) || !Number.isFinite(ph.ph)
  const moistureMissing = !Number.isFinite(cal.dry) || !Number.isFinite(cal.wet)
  const waiting = ap ? 'Awaiting probe' : 'Unavailable'
  const missing = ap ? 'Waiting for the board to report calibration data.' : 'This source has no calibration data.'
  set('ph-signal', !device ? waiting : phMissing ? 'Check calibration' : 'Po ' + millivolts(ph.po))
  set('ph-calibration', !device ? missing : buffers.map(([p,v]) => 'pH '+p+' · '+(Number.isFinite(v) ? millivolts(v) : 'missing')).join('   /   '))
  set('ph-slope', number(cal.slope,' mV/pH'))
  set('moist-signal', !device ? waiting : moistureMissing ? 'Calibration incomplete' : millivolts(moist.mv))
  set('moist-calibration', !device ? missing :
    'Dry · '+(Number.isFinite(cal.dry) ? millivolts(cal.dry) : 'missing')+
    '   /   Wet · '+(Number.isFinite(cal.wet) ? millivolts(cal.wet) : 'missing'))
  set('moist-deviation',millivolts(moist.sd))
  set('npk-signal',npk.st || waiting)
  set('npk-calibration',ap ? 'Raw NPK values refresh approximately every 3 seconds. Other probes update about once a second.' : 'This source has no probe timing data.')
  set('npk-baud',number(npk.baud,' baud'))
  for (const [id,probe] of [['ph',ph],['moist',moist],['npk',npk]]) {
    const warn = id === 'ph' && phMissing || id === 'moist' && moistureMissing
    const tone = warn && probe.st === 'OK' ? 'amber' : statusTone(probe.st)
    get(id+'-signal').className = 'diagnostic '+tone
    set(id+'-note',probe.note || '')
  }
}

function probeDetail(key, device) {
  if (key === 'moisture') return 'Raw '+millivolts(device?.moist?.mv) +
    (device && !Number.isFinite(device.moist?.pct) ? ' · Check calibration' : '')
  if (key === 'ph') return 'Po '+millivolts(device?.ph?.po)+' · SD '+millivolts(device?.ph?.sd)
  if (key === 'temp') return device?.temp?.note || 'DS18B20'
  return 'Raw · RS485'
}

export function displayReadings(readings, samples, device = null, ap = false) {
  displayDiagnostics(device,ap)
  get('sensors').classList.toggle('ap',ap)
  const ranges = { moisture: 100, temp: 60 }
  for (const { key, badge } of sensors) {
    const v = readings[key]
    const ok = valid(key,v)
    set('val-' + key, measured(key,v))
    const probe = device?.[key === 'moisture' ? 'moist' : ['n','p','k'].includes(key) ? 'npk' : key]
    get('tag-'+key).className = ap ? 'badge '+statusTone(probe?.st) : 'badge'
    set('tag-' + key, ap ? probe?.st || 'Waiting' : !ok && Object.keys(readings).length
      ? Number.isFinite(v) ? 'Out of range' : 'No reading' : badge)
    get('detail-'+key).hidden = !ap
    if (ap) set('detail-'+key, probeDetail(key,device))
    if (ranges[key]) get('bar-' + key).style.width = (ok ? 100*clamp(v/ranges[key]) : 0) + '%'
    get('spark-' + key).setAttribute('d', trend(key, samples))
  }
}
