import { randomUUID } from 'node:crypto'
import { readFileSync } from 'node:fs'
import { readingsFor } from './esp32.mjs'

// Demo is a recording produced by test/field_run.cpp using the actual firmware engine.
const fixture = JSON.parse(readFileSync(new URL('./assessment-demo.json', import.meta.url)))
const active = phase => ['ready','stabilizing','retry'].includes(phase)
const channels = ['waterPh','soilPh','moisture','n','p','k']
const nutrients = channels.slice(3)
const valid = (value,max) => typeof value==='string' && value.trim() && value.length<=max && !/[\x00-\x1f]/.test(value)
const finite = Number.isFinite
function reject(message) { throw new Error(message) }
function needsCalibration(c) {
  if (!(c.p401>c.p686 && c.p686>c.p918 && c.p918>0))
    return 'Open Sensor Diagnostics and record the three pH buffers first.'
  if (!(c.sat>0 && finite(c.c) && finite(c.d)) && !(c.dry-c.wet>=100 && c.wet>0))
    return 'Open Sensor Diagnostics and calibrate dry and wet moisture points first.'
  return ''
}

function metadata(source,body) {
  if (!valid(body.soilId,60) || !valid(body.waterId,60) || !valid(body.location,100)
      || !/^\d{4}-\d\d-\d\d$/.test(body.date) || !finite(Date.parse(body.date))
      || new Date(body.date).toISOString().slice(0,10)!==body.date) reject('Enter both sample IDs, location and a valid date.')
  return {source,soilId:body.soilId.trim(),waterId:body.waterId.trim(),location:body.location.trim(),
    date:body.date,startedAt:Date.now(),endedAt:null,profile:'mestiso20',id:randomUUID(),
    revision:0,rows:[],remainingMs:0,phase:'ready',issue:'',result:null}
}

export function parseField(text) {
  const s=JSON.parse(text)
  const bad=()=>reject('Invalid assessment response from the ESP32.')
  if (s?.version!==1 || s.profile!=='mestiso20' || !Array.isArray(s.rows) || s.rows.length>6
      || !Number.isSafeInteger(s.revision) || s.revision<0 || !finite(s.remainingMs) || s.remainingMs<0
      || s.remainingMs>30000 || typeof s.issue!=='string' || !s.calibration) bad()
  if (s.phase==='idle' && s.id==='' && !s.rows.length && s.result===null) return s
  if (!/^[a-f0-9-]{36}$/.test(s.id) || !(active(s.phase)||['complete','cancelled'].includes(s.phase))) bad()
  s.rows.forEach((row,i)=>{
    if (row.stage!==(i<3?'water':'mud') || row.replicate!==1+i%3 || !finite(row.ph)
        || row.ph<0 || row.ph>14 || !finite(row.phMv) || !finite(row.elapsedMs)
        || !(row.temp===null || finite(row.temp))) bad()
    if (['n','p','k','rawN','rawP','rawK','moistMv','moisture'].some(k=>
      i<3 ? row[k]!==null : !finite(row[k]) || row[k]<0)) bad()
  })
  if (s.phase==='complete') {
    const a=s.result
    if (s.rows.length!==6 || !a || !finite(a.nbyiPct) || !finite(a.scaledTha) || a.nbyiPct<0 || a.nbyiPct>100
        || typeof a.overall!=='string' || typeof a.preliminary!=='boolean' || typeof a.nonNutrientWarning!=='boolean'
        || ![a.warnings,a.recommendations].every(l=>Array.isArray(l)&&l.every(v=>typeof v==='string'))) bad()
    for (const key of channels) {
      const stat=a.stats?.[key]
      if (!stat || !finite(stat.mean) || !finite(stat.sd) || !(stat.cv===null || finite(stat.cv))
          || typeof stat.rating!=='string') bad()
    }
    for (const key of nutrients) {
      const n=a.nutrients?.[key]
      if (!n || ![n.ref,n.index,n.gap].every(finite) || typeof n.band!=='string' || typeof n.meetsRef!=='boolean') bad()
    }
  } else if (s.result!==null || s.rows.length===6) bad()
  return s
}

function demoStep(run,action,ms) {
  if (action==='start') return {...run,revision:1,calibration:fixture.calibration}
  if (action==='cancel') return {...run,phase:'cancelled',revision:run.revision+1,remainingMs:0}
  if (action==='confirm') return {...run,phase:'stabilizing',revision:run.revision+1,remainingMs:ms,due:Date.now()+ms}
  if (run.phase!=='stabilizing') return run
  if (Date.now()<run.due) return {...run,remainingMs:run.due-Date.now()}
  const rows=[...run.rows,{...fixture.rows[run.rows.length],elapsedMs:Date.now()-run.startedAt}]
  return {...run,rows,revision:run.revision+1,phase:rows.length===6?'complete':'ready',
    remainingMs:0,result:rows.length===6?fixture.result:null}
}

export function createAssessment({archive,board,source,apRequest,demoFieldMs}) {
  const demo=source==='demo'
  let run=archive.currentField(source), pending=false, reading=null, lastPoll=0
  const diagnostic=()=>['starting','running','stopping'].includes(board.session.phase)
  const isActive=()=>active(run?.phase)
  const status=(connected,available,message='')=>({
    run,connected,available,message,
    preview:!connected ? null : demo ? board.status().preview?.readings ?? null :
      board.device && board.session.connected() ? readingsFor(board.device) : null
  })
  function save(next) {
    if (!active(next.phase) && !next.endedAt) next.endedAt=Date.now()
    if (run?.id!==next.id || next.revision!==run?.revision || next.phase!==run?.phase)
      archive.storeField(next)
    run=next
  }
  // Each command is sent once. If its response is lost the next GET reconciles
  // the UUID and revision with the board, including any completed replicate.
  async function device(op,id,revision) {
    const path=op?'/assessment?op='+op+'&id='+id+'&rev='+revision:'/assessment'
    const raw=await apRequest(path,op?'POST':'GET')
    return parseField(raw)
  }
  function merge(s) {
    if (!run || s.id!==run.id || s.revision<run.revision || s.rows.length<run.rows.length)
      reject('Assessment changed. Check the board and refresh.')
    const {revision,phase,rows,remainingMs,result,issue,calibration}=s
    save({...run,revision,phase,rows,remainingMs,result,issue,calibration})
  }
  function unavailable(error) {
    return status(false,false,error?.status===404 ? 'Install the AgroMind assessment firmware on the ESP32.' :
      'Assessment unavailable. Join AgroMind-Tester and check the assessment firmware.')
  }
  async function read() {
    lastPoll=Date.now()
    if (diagnostic()) return status(board.session.connected(),false,'Stop the sensor diagnostic before starting an assessment.')
    if (demo) {
      if (isActive()) save(demoStep(run,null,demoFieldMs))
      return status(true,true)
    }
    if (!apRequest) return status(false,false,'Live assessments require the ESP32 access point firmware.')
    let s
    try { s=await device() } catch(err) { return unavailable(err) }
    if (isActive()) {
      if (s.id===run.id) merge(s)
      else save({...run,phase:'interrupted',revision:run.revision+1,remainingMs:0,
        issue:'The board restarted or changed sessions. Kept the last recorded replicates.'})
    }
    if (!run && s.phase!=='idle') {
      const old=archive.field(s.id)
      if (!old || active(s.phase) || old.revision!==s.revision)
        return status(true,false,'The board has another assessment. Reconnect its original dashboard.')
    }
    if (!run && s.phase==='idle' && needsCalibration(s.calibration))
      return status(true,false,needsCalibration(s.calibration))
    return status(true,true)
  }
  function poll() {
    if (pending) return Promise.resolve(status(false,false,'Updating assessment…'))
    if (!reading) reading=read().finally(()=>{reading=null})
    return reading
  }
  async function command(body) {
    if (pending) reject('Another assessment command is in progress.')
    pending=true
    try {
      if (reading) await reading
      const {action,id,revision}=body
      if (action==='finish') {
        if (!run || isActive() || run.id!==id || run.revision!==revision) reject('Only the current ended assessment can be closed.')
        const closing=run
        archive.closeField(run.id)
        run=null
        // Only acknowledge a terminal board report after durable local storage.
        // A lost response is reconciled on the next start using UUID + revision.
        if (!demo && apRequest && closing.phase!=='interrupted') {
          try { await device('finish',closing.id,closing.revision) } catch {}
        }
        return await read()
      }
      if (diagnostic()) reject('Stop the active diagnostic first.')
      if (!demo && !apRequest) reject('ESP32 assessment firmware required.')
      if (action==='start') {
        if (run) reject('Close the previous assessment first.')
        const next=metadata(source,body)
        if (demo) save(demoStep(next,action,demoFieldMs))
        else {
          let current=await device()
          if (current.phase!=='idle') {
            const old=archive.field(current.id)
            if (!old || active(current.phase) || old.revision!==current.revision)
              reject('Board already has an assessment. Refresh first.')
            current=await device('finish',current.id,current.revision)
          }
          if(current.phase!=='idle') reject('Wait for the ESP32 to clear the previous assessment.')
          if(needsCalibration(current.calibration)) reject(needsCalibration(current.calibration))
          save(next)
          try { merge(await device('start',next.id,0)) }
          catch(e) {
            if (e.status===409) {
              save({...next,phase:'interrupted',issue:'Board rejected the session. Check calibration.'})
              reject(run.issue)
            }
            throw e
          }
        }
      } else {
        if (!run || id!==run.id || revision!==run.revision || !isActive()
          || !(action==='cancel' || (action==='confirm' && run.phase!=='stabilizing')))
          reject('This step changed. Review the current replicate before confirming.')
        if (demo) save(demoStep(run,action,demoFieldMs))
        else merge(await device(action,id,revision))
      }
      return status(true,true)
    } finally { pending=false }
  }
  return {poll,command,busy:()=>pending||isActive(),
    tick:()=>{if (isActive() && !pending && !reading && Date.now()-lastPoll>=1100) poll().catch(()=>{})}}
}
