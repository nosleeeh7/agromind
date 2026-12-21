import { fieldReport, downloads, metadata } from './field-report.js'

const get = id => document.getElementById(id)
function text(id, value) {
  if (get(id).textContent !== value) get(id).textContent = value
}
const isActive = run => ['ready','stabilizing','retry'].includes(run?.phase)
const sourceName = source => source === 'demo' ? 'Demo' : 'Live'
const ended = run => !!run && !isActive(run)
const setup = get('assessment-setup')
const now = new Date()
get('assessment-date').defaultValue = new Date(now.getTime()-now.getTimezoneOffset()*60000).toISOString().slice(0,10)

const channels = [
  ['ph','pH','green',''],['temp','Temp.','red','°C'],['moisture','Moisture','cyan','%'],
  ['n','Raw N','blue','mg/kg'],['p','Raw P','amber','mg/kg'],['k','Raw K','violet','mg/kg']
]
// Only static channel names go through the template. Measurements, identifiers,
// device messages and reports are rendered as text.
get('preview-readings').innerHTML = channels.map(([key,name,tone,unit]) =>
  `<div class="${tone}"><h3>${name}</h3><b id="look-${key}">—</b> ${unit}</div>`).join('')

function preview(status, stale, demo) {
  const count = status?.run?.rows.length ?? 0
  const water = isActive(status?.run) && count < 3
  get('assessment-preview').hidden = ended(status?.run)
  const readings = stale || !status?.connected ? null : status.preview
  text('preview-label',stale ? 'Preview unavailable' : demo ? 'Simulated · diagnostic only'
    : !readings ? 'Waiting for readings' : water ? 'Diagnostic values only' : 'Diagnostic only · endpoint moisture')
  for (const [i,[key]] of channels.entries()) {
    const v = readings?.[key]
    const node = get('look-'+key)
    node.parentElement.hidden = water && i > 1
    text(node.id,Number.isFinite(v) ? v.toFixed(key === 'ph' ? 2 : 1) : '—')
  }
}

const stages = [get('stage-water'),get('stage-mud')]
function progress(run) {
  const count = run?.rows.length || 0
  for (const [stage,container] of stages.entries()) {
    const current = isActive(run) && stage === (count < 3 ? 0 : 1)
    container.classList.toggle('selected',current)
    for (const [i,node] of container.querySelectorAll('li').entries()) {
      const index = i+stage*3
      const step = index < count ? 'accepted' : current && index === count ? 'current' : 'pending'
      node.className = step
      node.setAttribute('aria-label','Replicate '+(i+1)+' '+step)
      node.setAttribute('aria-current',step === 'current' ? 'step' : 'false')
    }
  }
}

function capture(run,demo,offline) {
  const index = run.rows.length
  const water = index < 3
  const kind = water ? 'Water' : 'Paddy mud'
  const enteringMud = index === 3
  const holding = run.phase === 'stabilizing'
  const retry = run.phase === 'retry'
  const seconds = demo ? 3 : 30
  const remaining = Math.max(0,Math.ceil((run.remainingMs ?? 0)/1000))
  text('capture-heading',kind+' · Replicate '+(index%3+1)+' of 3')
  get('capture').className = 'capture '+(water ? 'cyan' : 'green')
  get('assessment-confirm').hidden = holding
  get('assessment-timer').hidden = !holding
  text('remaining',offline ? '—' : String(remaining).padStart(2,'0')+'s')
  text('timer-caption',offline ? 'Reconnecting' : remaining ? 'Stabilizing' : 'Checking reading')
  get('assessment-timer').style.setProperty('--remaining',Math.min(100,100*remaining/seconds)+'%')
  text('assessment-confirm',(retry ? 'Confirm retry' : 'Confirm insertion')+' · '+seconds+'s')
  let instruction
  if (holding) instruction = 'Keep the probes still. Wait for confirmation before removing them.'
  else if (retry) instruction = 'Resolve the issue below. Rinse and reinsert the probes in the same position, then confirm this replicate again.'
  else if (enteringMud) instruction = 'Empty the water, then clean and dry the same capsule. Load field-moist paddy mud. Insert all four probes directly without adding water.'
  else if (!index) instruction = 'Load the water sample into the capsule. Insert the pH and temperature probes, then confirm to start the timer.'
  else instruction = 'Rinse and reinsert '+(water ? 'the pH and temperature probes' : 'all four probes')+' in the same position. Allow about a minute between readings.'
  text('capture-instructions',instruction)
  text('capture-caution',holding ? 'Only accepted readings count toward the six replicates.'
    : 'Never force the glass electrode. Confirm only after the sample and probes are in place.')
}

export function assessment({request, renderControls, diagnosticBusy}) {
  let source, status, pending = false, problem = '', offline = false
  let generation = 0, pollTimer, lastReport, cancelling
  const drafts = new Map()
  const busy = () => isActive(status?.run)

  function syncControls() {
    const run = status?.run
    const blocked = pending || offline || diagnosticBusy()
    const canRead = !!(status?.available && status.connected)
    get('assessment-start').disabled = blocked || !canRead || !!run
    get('assessment-confirm').disabled = blocked || !canRead || !['ready','retry'].includes(run?.phase)
    get('assessment-cancel').disabled = pending || offline || !busy()
    get('assessment-finish').disabled = pending || offline || !ended(run)
    for (const input of setup.querySelectorAll('input')) input.disabled = pending || !!run
  }

  function render() {
    const demo = source === 'demo'
    const run = status?.run
    const finished = ended(run)
    const endLabel = run?.phase === 'complete' ? 'Assessment complete'
      : run?.phase === 'cancelled' ? 'Assessment cancelled' : 'Assessment interrupted'
    const summary = !status ? 'Checking assessment availability…'
      : finished ? endLabel+' · '+run.rows.length+' of 6 accepted · Stored locally'
      : !status.available || !status.connected ? status.message || 'Connect to AgroMind-Tester or choose Demo.'
      : run ? run.rows.length+' of 6 accepted · Saved automatically on this server'
      : 'Ready · Assessments save automatically on this server.'
    text('assessment-status',offline ? 'Server unreachable. Retrying…' : pending ? 'Sending command…' : summary)
    get('assessment-status').className = offline || (!finished && status && !status.available) ? 'warning' : ''
    text('assessment-source',demo ? 'Demo · Simulated' : 'Live')
    get('assessment-source').className = 'badge '+(demo ? 'amber' : 'green')
    text('capture-duration',demo ? 'Demo · 3 seconds per reading' : '30 seconds per reading')
    setup.hidden = !!run
    get('assessment-meta').hidden = !run
    text('assessment-meta',run ? metadata(run) : '')
    get('assessment-guide').hidden = !!run
    get('capture').hidden = !busy()
    get('assessment-end').hidden = !finished
    text('assessment-issue',run?.issue || '')
    text('assessment-error',problem)
    if (busy()) capture(run,demo,offline)
    progress(run)
    preview(status,offline,demo)
    const reportKey = run ? [run.id,run.revision,run.phase,run.rows.length].join('/') : null
    if (lastReport !== reportKey) {
      lastReport = reportKey
      const report = get('assessment-result')
      report.hidden = !run?.rows.length
      report.replaceChildren()
      get('assessment-downloads').replaceChildren()
      if (run?.rows.length) fieldReport(report,run)
      if (finished) downloads(get('assessment-downloads'),run)
    }
    renderControls()
  }

  // A POST supersedes any in-flight GET. Revisions are supplied by the
  // server, so a stale browser cannot confirm a different replicate.
  async function update(data) {
    if (pending) return
    clearTimeout(pollTimer)
    const token = ++generation
    if (data) {
      problem = ''
      pending = true
      render()
    }
    try {
      const result = await request('assessment?source='+source,data)
      if (token !== generation) return
      if (status?.run && !result.run) {
        get('water-id').value = ''
        get('soil-id').value = ''
      }
      status = result
      if (offline || data) problem = ''
      offline = false
    } catch (error) {
      if (token !== generation) return
      problem = error.message
      if (!data) offline = true
    } finally {
      if (token === generation) {
        pending = false
        pollTimer = setTimeout(update,data && problem ? 50 : 1000)
        render()
        if (data?.action === 'finish' && !status?.run) get('water-id').focus()
      }
    }
  }
  function command(action,run = status?.run) {
    if (run && !pending) update({ action, id:run.id, revision:run.revision })
  }
  setup.onsubmit = event => {
    event.preventDefault()
    if (get('assessment-start').disabled) return
    const inputs = Object.fromEntries([...new FormData(setup)].map(([k,v]) => [k,v.trim()]))
    update({ action:'start', ...inputs })
  }
  get('assessment-confirm').onclick = () => {
    if (!get('assessment-confirm').disabled) command('confirm')
  }
  get('assessment-cancel').onclick = () => {
    cancelling = status.run
    get('cancel-check').showModal()
  }
  get('cancel-accept').onclick = () => command('cancel',cancelling)
  get('assessment-finish').onclick = () => command('finish')
  get('assessment-history').onclick = async () => {
    get('assessment-archive').showModal()
    const list = get('assessment-list')
    list.textContent = 'Loading assessment history…'
    try {
      const runs = await request('assessments')
      list.textContent = runs.length ? '' : 'Completed and incomplete assessments will appear here.'
      for (const run of runs) list.append(historyItem(run))
    } catch (error) { list.textContent = error.message }
  }
  return {
    connect(next) {
      if (source) drafts.set(source,Array.from(setup.querySelectorAll('input'),input => input.value))
      const draft = drafts.get(next)
      if (source) {
        for (const [i,input] of setup.querySelectorAll('input').entries()) {
          input.value = draft?.[i] ?? (input.type === 'date' ? input.defaultValue : '')
        }
      }
      source = next
      status = null
      offline = false
      problem = ''
      render()
      update()
    },
    syncControls,
    get ready() { return !!status && !offline },
    get busy() { return busy() },
    get pending() { return pending }
  }
}

function historyItem(run) {
  const item = document.createElement('article')
  const summary = document.createElement('div')
  summary.className = 'heading'
  const name = document.createElement('strong')
  name.textContent = run.location+' · '+run.date
  const state = document.createElement('span')
  state.className = 'badge '+(run.source === 'demo' ? 'amber' : 'green')
  state.textContent = sourceName(run.source)+' · '+run.phase
  summary.append(name,state)
  const meta = document.createElement('p')
  meta.textContent = 'Water '+run.waterId+' · Soil '+run.soilId+' · '+run.rows.length+' of 6 accepted'
  item.append(summary,meta)
  const actions = document.createElement('div')
  actions.className = 'download-actions'
  if (run.rows.length) {
    const review = document.createElement('button')
    review.textContent = 'Review'
    const report = document.createElement('section')
    report.hidden = true
    review.setAttribute('aria-expanded','false')
    review.onclick = () => {
      if (!report.children.length) fieldReport(report,run)
      report.hidden = !report.hidden
      review.setAttribute('aria-expanded',String(!report.hidden))
      review.textContent = report.hidden ? 'Review' : 'Hide review'
    }
    actions.append(review)
    if (ended(run)) downloads(actions,run)
    item.append(actions,report)
  }
  return item
}
