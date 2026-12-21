import { prepareTelemetry, displayReadings, cultivars, sensors, measured } from './telemetry.js'
import { assessment } from './assessment.js'

const get = id => document.getElementById(id)
const set = (id, text) => {
  if (get(id).textContent !== text) get(id).textContent = text
}
const active = status => ['starting','running','stopping'].includes(status?.phase)
const sourceName = source => source === 'demo' ? 'Demo' : 'Live'
const date = time => new Date(time).toLocaleString()
const time = value => new Date(value).toLocaleTimeString()
const feedback = get('message')
const interruptions = {
  cancelled:'Start cancelled.',
  'start-timeout':'Start timed out.',
  'device-stopped':'Device stopped unexpectedly.',
  'device-paused':'Recording interrupted. Sampling was paused outside the dashboard.',
  'device-restarted':'Recording interrupted. The ESP32 restarted.',
  'stop-unconfirmed':'Recording closed. Check the ESP32 before continuing. Its pause was unconfirmed.',
  'command-unconfirmed':'The ESP32 did not confirm the command. Check its sampling state before continuing.',
  'server-restart':'Recording interrupted by a server restart.'
}
const setups = new Map()
const accessPoint = () => source === 'live' && (!state || state.connection === 'esp32-ap')
let source = 'live'
let state = null
let serverOffline = false
let sending = false
let revision = 0
let pollTimer
let noticeTimer
let saving
let fieldMode = true
const field = assessment({request, renderControls, diagnosticBusy: () => active(state) || sending})

function showWorkspace(isField) {
  if (fieldMode === isField || sending || field.pending || (isField ? active(state) : field.busy)) return
  fieldMode = isField
  get('field-view').hidden = !isField
  get('diagnostic-view').hidden = isField
  get('mode-field').setAttribute('aria-pressed',String(isField))
  get('mode-diagnostics').setAttribute('aria-pressed',String(!isField))
  document.title = 'AgroMind | ' + (fieldMode ? 'Field Assessment' : 'Sensor Diagnostics')
  renderControls()
}
get('mode-field').onclick = () => showWorkspace(true)
get('mode-diagnostics').onclick = () => showWorkspace(false)

function updateTheme(light) {
  document.documentElement.classList.toggle('light',light)
  const label = light ? 'Switch to dark theme' : 'Switch to light theme'
  get('theme').setAttribute('aria-label',label)
  get('theme').title = label
  get('theme').querySelector('use').setAttribute('href', light ? '#sun' : '#moon')
}
get('theme').onclick = () => {
  const light = !document.documentElement.classList.contains('light')
  updateTheme(light)
  try { localStorage.setItem('agromind-theme',light ? 'light' : 'dark') } catch {}
}
try { updateTheme(localStorage.getItem('agromind-theme') === 'light') } catch {}

async function request(path, data) {
  let response
  try {
    response = await fetch('/api/' + path, {
      method: data ? 'POST' : 'GET',
      headers: data ? { 'Content-Type':'application/json' } : {},
      body: data ? JSON.stringify(data) : undefined,
      signal: AbortSignal.timeout(path.endsWith('/save') || (data && path.startsWith('assessment?')) ? 15000 : 5000)
    })
  } catch {
    throw new Error('Server unavailable. Check your network and try again.')
  }
  const result = await response.json()
  if (!response.ok) throw new Error(result.error || 'Request failed.')
  return result
}

// A source change or operator command takes precedence over any in-flight poll.
async function refresh(command = 'status', data) {
  clearTimeout(pollTimer)
  const version = ++revision
  sending = command !== 'status'
  if (sending) renderControls()
  try {
    const result = await request(command+'?source='+source,data)
    if (version !== revision) return
    const changedRun = result.run?.id !== state?.run?.id
    if (result.freshSetup && !result.run && (!state?.freshSetup || command === 'finish')) {
      // Retain only the area for repeats. Never reuse an earlier field
      // identifier or capsule confirmation on a newly prepared sample.
      const key = 'agromind-repeat-'+source
      if (!state?.run) {
        try {
          const previous = JSON.parse(sessionStorage.getItem(key))
          if (previous && previous.area >= 0.1) {
            get('area').value = previous.area
          }
        } catch {}
      } else {
        try {
          sessionStorage.setItem(key,JSON.stringify({ area:get('area').value }))
        } catch {}
      }
      get('field').value = ''
      get('capsule').checked = false
      set('error','')
    }
    if (changedRun && result.run) {
      get('field').value = result.run.fieldId
      get('area').value = result.run.farmSize
    }
    if (active(state) && !active(result)) get('capsule').checked = false
    state = result
    serverOffline = false
  } catch (error) {
    if (version !== revision) return
    if (sending) set('error',error.message)
    if (command === 'status') serverOffline = true
  } finally {
    if (version === revision) {
      sending = false
      pollTimer = setTimeout(refresh,1000)
      render()
      if (command === 'finish' && state?.freshSetup && !state.run) get('field').focus()
    }
  }
}

function changeSource(next) {
  if (source === next || sending || active(state) || field.busy || field.pending) return
  setups.set(source, { field:get('field').value, area:get('area').value })
  source = next
  state = null
  const previous = setups.get(source)
  for (const id of ['field','area']) get(id).value = previous?.[id] ?? get(id).defaultValue
  serverOffline = false
  get('capsule').checked = false
  set('error','')
  field.connect(source)
  render()
  refresh()
}
get('live').onclick = () => changeSource('live')
get('demo').onclick = () => changeSource('demo')
get('setup').oninput = () => {
  set('error','')
  render()
}
get('setup').onsubmit = event => {
  event.preventDefault()
  if (fieldMode || field.busy || get('start-test').disabled) return
  set('error','')
  refresh('start',{
    fieldId:get('field').value.trim(), farmSize:get('area').valueAsNumber,
    cultivar:'mestiso20', capsuleVerified:get('capsule').checked
  })
}
get('stop-test').onclick = () => {
  set('error','')
  refresh('stop',{ runId:state.run.id })
}
get('new-sample').onclick = () => {
  if (!state?.run?.endedAt || active(state) || sending) return
  set('error','')
  refresh('finish',{ runId:state.run.id })
}

function duration(start,end) {
  const elapsed = Math.max(0,Math.floor((end-start)/1000))
  return [Math.floor(elapsed/3600), Math.floor(elapsed/60)%60, elapsed%60]
    .map(n => String(n).padStart(2,'0')).join(':')
}

function renderControls() {
  const busy = active(state)
  const { run, phase, connected, deviceState, serverTime } = state || {}
  const complete = !!run?.endedAt && !busy
  const demo = source === 'demo'
  const ap = accessPoint()
  const offline = !connected || serverOffline
  for (const id of ['live','demo']) {
    get(id).setAttribute('aria-pressed',String(source === id))
    get(id).disabled = busy || sending || field.pending || field.busy
  }
  get('mode-field').disabled = !fieldMode && (busy || sending)
  get('mode-diagnostics').disabled = fieldMode && (field.pending || field.busy)
  field.syncControls()
  if (run) get('capsule').checked = busy
  for (const id of ['field','area','cultivar','capsule']) get(id).disabled = !!run || sending
  get('start-test').hidden = !!run
  get('new-sample').hidden = !complete
  get('new-sample').disabled = !complete || sending || serverOffline
  get('calibrate').hidden = !ap || offline || sending || busy || field.busy
  get('start-test').disabled = !!(sending || field.busy || field.pending || !field.ready || run || offline || deviceState !== 'idle' ||
    !get('capsule').checked || !get('setup').checkValidity())
  const stop = get('stop-test')
  stop.hidden = !busy
  stop.disabled = sending || phase === 'stopping' || serverOffline
  stop.querySelector('span').textContent = phase === 'starting' ? 'Cancel Start'
    : phase === 'stopping' ? 'Stopping…' : 'Stop Test'
  get('save-results').disabled = sending || serverOffline || !run?.endedAt || !run?.sampleCount
  const pdf = get('download-pdf')
  pdf.disabled = !complete || !run.sampleCount || serverOffline || pdf.hasAttribute('aria-busy')
  const download = get('export')
  const canExport = !serverOffline && !!run?.sampleCount
  download.setAttribute('aria-disabled',String(!canExport))
  if (canExport) download.href = '/api/runs/'+run.id+'.csv'
  else download.removeAttribute('href')
  feedback.className = ''
  let message
  if (serverOffline) {
    message = 'Server unavailable. Retrying…' + (busy ? ' Test state unconfirmed.' : '')
    feedback.className = 'warning'
  } else if (!state) {
    message = 'Connecting to the server…'
  } else if (sending) {
    message = 'Sending command…'
  } else if (field.busy && !busy) {
    message = 'An assessment is in progress. Return to Field Assessment to continue.'
  } else if (phase === 'stopping') {
    message = connected ? ap ? 'Waiting for the ESP32 to confirm sampling is paused…' : 'Waiting for stop confirmation…'
      : 'Stop queued. Waiting for the ESP32 to reconnect.'
    feedback.className = 'warning'
  } else if (phase === 'starting') {
    message = ap ? 'Waiting for the ESP32 to start sampling…' : 'Waiting for start confirmation…'
  } else if (phase === 'running') {
    const last = state.samples.at(-1)
    const usable = Object.values(last?.readings || {}).some(Number.isFinite)
    const stale = last && serverTime - last.time > 10000
    if (!connected) message = 'ESP32 disconnected. Test state unconfirmed. You can still queue Stop.'
    else if (stale) message = 'Measurements are stale. Waiting for fresh readings.'
    else if (!usable) message = 'Test started. Waiting for usable measurements.'
    else message = ap ? 'Recording measurements. Stop ends recording and pauses the board.' : 'Recording test measurements.'
    feedback.className = connected && usable && !stale ? 'ok' : 'warning'
  } else if (phase === 'interrupted') {
    message = interruptions[run.reason] || 'Test interrupted.'
    feedback.className = 'warning'
  } else if (phase === 'stopped') {
    message = run.savedAt ? (run.syncedAt ? 'Saved and backed up to Supabase.' : 'Saved to test history.')
      : run.sampleCount ? 'Test stopped.' : 'Test stopped without measurements.'
  } else if (ap && !connected) {
    message = 'Join AgroMind-Tester Wi-Fi on this PC or choose Demo to rehearse a test.'
  } else if (!connected) {
    message = state.deviceEnabled ? 'Waiting for the ESP32. Choose Demo to rehearse a test.'
      : 'ESP32 input is disabled. Configure the device token or choose Demo to rehearse.'
  } else if (deviceState !== 'idle') {
    message = 'Waiting for the ESP32 to return to idle.'
  } else {
    message = !get('field').value.trim() ? 'Enter a new field ID and verify the soil capsule.'
      : !get('capsule').checked ? 'Verify the soil capsule to enable Start.'
      : get('setup').checkValidity() ? 'Ready to start a test.' : 'Enter a field ID and an area of at least 0.1 ha.'
    if (ap) message = (state.device?.paused ? 'Start resumes sampling and records a test. '
      : state.freshSetup ? 'Start records a new test. ' : 'Preview only. Start records a test. ') + message
  }
  if (complete && !sending && !serverOffline) {
    message += ' New Sample closes this test and keeps the ' + (run.savedAt ? 'saved results' : 'draft') + ' in Test History.'
  }
  set('message',(demo ? 'Simulated data · ' : '')+message)
  set('timing',run ? run.sampleCount + (run.sampleCount === 1 ? ' sample' : ' samples') +
    ' · ' + duration(run.startedAt ?? run.requestedAt,run.stopRequestedAt ?? run.endedAt ?? serverTime) : '0 samples · 00:00:00')
  set('backup',state?.cloudEnabled && !demo ? 'Server + Supabase backup' : 'Server storage')
}

function render() {
  renderControls()
  const { run, samples = [], connected, hardware, serverTime } = state || {}
  const demo = source === 'demo'
  const ap = accessPoint()
  const online = connected && !serverOffline
  const connection = get('connection')
  connection.className = 'chip' + (!online ? '' : demo ? ' warning' : ' ok')
  connection.title = online && Number.isFinite(hardware?.rssi) ? 'Signal ' + hardware.rssi + ' dBm' : ''
  set('network',serverOffline ? 'Server offline' : demo ? 'Demo' : online ? 'ESP32 online' : 'ESP32 offline')
  get('power').hidden = get('storage').hidden = ap
  get('probe-health').hidden = get('board').hidden = !ap
  if (ap) {
    const device = online ? state.device : null
    const ok = ['temp','ph','moist','npk'].filter(key => device?.[key]?.st === 'OK').length
    set('probe-count',device ? ok+'/4 OK' : '— / 4')
    get('probe-health').className = 'chip' + (!device ? '' : ok === 4 ? ' green' : ' amber')
    set('board-state',!device ? 'Waiting' : device.paused ? 'Paused' : 'Sampling')
  }
  const power = online && Number.isFinite(hardware?.batteryV)
  const sd = online && typeof hardware?.sdMounted === 'boolean'
  get('power').className = 'chip' + (power ? ' green' : '')
  get('storage').className = 'chip' + (sd ? hardware.sdMounted ? ' green' : ' amber' : '')
  set('voltage',power ? hardware.batteryV+' V'+(Number.isFinite(hardware.batteryPct) ? ' ('+hardware.batteryPct+'%)' : '') : '—')
  set('sd-state',sd ? hardware.sdMounted ? 'Mounted' : 'Unmounted' : '—')
  const fresh = !run && state?.freshSetup
  const sample = run ? samples.at(-1) : fresh ? null : state?.preview
  const finalSample = !!(run?.endedAt && samples.length)
  const stale = !online || (!run?.endedAt && serverTime - sample?.time > 10000)
  const device = sample?.device ?? (!run && !fresh ? state?.device : null)
  set('sensor-heading',demo ? 'Demo Sensor Telemetry' : finalSample ? 'Recorded Sensor Telemetry' : 'Live Sensor Telemetry')
  const sampleLabel = run ? (finalSample ? 'Final sample' : 'Sample')+' #'+run.sampleCount
    : device?.paused ? 'Paused preview' : 'Preview'
  const stamp = sample ? sampleLabel+' · '+time(sample.time)
    : fresh ? 'Awaiting new sample' : run?.endedAt ? 'No samples recorded' : 'Awaiting sampling…'
  set('timestamp',sample && stale ? 'Stale · '+stamp : stamp)
  get('timestamp').className = sample && stale ? 'warning' : ''
  displayReadings(sample?.readings ?? {},run ? samples : [],device,ap)
  set('report',run ? [
    'AgroMind · Soil diagnostic report · ' + (demo ? 'DEMO / SIMULATED' : 'LIVE DEVICE'),
    (run.name ?? 'Draft') + ' · ' + run.id,
    run.fieldId + ' · ' + run.farmSize + ' ha · ' + cultivars[run.cultivar].name,
    date(run.startedAt ?? run.requestedAt)+' – '+(run.endedAt ? date(run.endedAt) : 'In progress')+
      ' · '+run.sampleCount+' samples · '+(interruptions[run.reason] || run.reason || state.phase)
  ].join('\n') : '')
}

function notify(message, warning) {
  const toast = get('notification')
  toast.className = warning ? 'amber' : 'green'
  toast.textContent = message
  const container = get('records').open ? get('records') : document.body
  container.append(toast)
  toast.hidden = false
  clearTimeout(noticeTimer)
  noticeTimer = setTimeout(() => { toast.hidden = true },5500)
}
function openSave(run) {
  saving = run.id
  set('save-description',sourceName(run.source)+' · '+run.fieldId+' · '+run.sampleCount+' samples')
  set('save-error','')
  get('name').value = run.name || (run.fieldId+' · '+date(run.startedAt)).slice(0,100)
  get('save-dialog').showModal()
  get('name').select()
}
get('save-results').onclick = () => openSave(state.run)
get('save-form').onsubmit = async event => {
  event.preventDefault()
  get('confirm-save').disabled = true
  get('save-dialog').querySelector('[data-close]').disabled = true
  get('save-dialog').oncancel = event => event.preventDefault()
  get('name').readOnly = true
  set('save-error','')
  try {
    const { run,warning } = await request('runs/'+saving+'/save',{ name:get('name').value.trim() })
    get('save-dialog').close()
    notify(warning || (run.syncedAt ? 'Saved and backed up to Supabase.' : 'Results saved to test history.'),warning)
    if (get('records').open) loadHistory()
    if (!sending) refresh()
  } catch (error) {
    set('save-error',error.message)
  } finally {
    get('confirm-save').disabled = false
    get('save-dialog').querySelector('[data-close]').disabled = false
    get('save-dialog').oncancel = null
    get('name').readOnly = false
  }
}
for (const button of document.querySelectorAll('[data-close]')) {
  button.onclick = () => button.closest('dialog').close()
}

function element(tag, text, className = '') {
  const el = document.createElement(tag)
  el.textContent = text
  el.className = className
  return el
}

async function downloadReport(run, button) {
  if (!run?.endedAt || !run.sampleCount || button.disabled) return
  button.disabled = true
  button.setAttribute('aria-busy','true')
  try {
    const response = await fetch('/api/runs/'+run.id+'.pdf',{ signal:AbortSignal.timeout(30000) })
    if (!response.ok || !response.headers.get('content-type')?.startsWith('application/pdf')) {
      const details = await response.json().catch(() => null)
      notify(details?.error || 'PDF unavailable. Try downloading it again from Test History.',true)
      return
    }
    const link = document.createElement('a')
    const disposition = response.headers.get('content-disposition') || ''
    link.download = disposition.match(/filename="([\w-]+\.pdf)"/i)?.[1] || 'agromind-'+run.source+'-'+run.id+'.pdf'
    link.href = URL.createObjectURL(await response.blob())
    link.click()
    setTimeout(() => URL.revokeObjectURL(link.href),60000)
  } catch {
    notify('PDF download failed. Check the server connection and try again.',true)
  } finally {
    button.removeAttribute('aria-busy')
    if (button === get('download-pdf')) renderControls()
    else button.disabled = false
  }
}

function record(run) {
  const item = element('article','')
  const header = element('div','','row')
  header.append(element('span',sourceName(run.source),'badge '+(run.source === 'demo' ? 'amber' : 'green')),
    element('b',run.name || run.fieldId),element('span',run.endedAt ? run.savedAt ? 'Saved' : 'Draft' : 'In progress'))
  const info = [date(run.startedAt ?? run.requestedAt),run.fieldId,cultivars[run.cultivar].name,
    run.farmSize+' ha',run.sampleCount+' samples',interruptions[run.reason] || run.reason,run.syncedAt ? 'Backed up' : '']
  item.append(header,element('small',info.filter(Boolean).join(' · ')))
  if (run.sampleCount) {
    const actions = element('div','','row')
    const preview = element('div','','preview')
    preview.hidden = true
    const view = element('button','Preview')
    view.onclick = async () => {
      if (!preview.hidden) {
        preview.hidden = true
        view.textContent = 'Preview'
        return
      }
      view.disabled = true
      try {
        const { samples } = await request('runs/'+run.id)
        const last = samples.at(-1)
        preview.textContent = 'Last sample · ' + date(last.time) + ' · ' + sensors.map(({key,unit}) =>
          key.toUpperCase() + ' ' + measured(key,last.readings[key]) + ' '+unit).join(' · ')
      } catch (error) { preview.textContent = error.message }
      preview.hidden = false
      view.disabled = false
      view.textContent = 'Hide preview'
    }
    const csv = element('a','CSV')
    csv.href = '/api/runs/'+run.id+'.csv'
    actions.append(view,csv)
    if (run.endedAt) {
      const pdf = element('button','Download PDF')
      pdf.onclick = () => downloadReport(run,pdf)
      const save = element('button', run.savedAt ? 'Save again' : 'Save results')
      save.onclick = () => openSave(run)
      actions.append(pdf,save)
    }
    item.append(actions,preview)
  }
  return item
}

async function loadHistory() {
  const list = get('history-list')
  list.textContent = 'Loading tests…'
  try {
    const results = await request('runs')
    if (results.length) list.replaceChildren(...results.map(record))
    else list.textContent = 'No tests yet. Saved results and drafts will appear here.'
  } catch (error) { list.textContent = error.message }
}
get('history').onclick = () => {
  get('records').showModal()
  loadHistory()
}
get('download-pdf').onclick = event => downloadReport(state?.run,event.currentTarget)

prepareTelemetry()
field.connect(source)
render()
refresh()
