import test from 'node:test'
import assert from 'node:assert/strict'
import { once } from 'node:events'
import { readFileSync,mkdtempSync,rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { buildServer } from '../server.mjs'
import { parseField } from '../lib/assessment.mjs'

const fixture=parseField(readFileSync(new URL('../lib/assessment-demo.json',import.meta.url),'utf8'))
const start={action:'start',soilId:'S01',waterId:'W01',location:'Plot 01',date:'2026-12-21'}
const cmd=(run,action='confirm')=>({action,id:run.id,revision:run.revision})
async function setup(t,options={}) {
  const server=buildServer({demoFieldMs:0,demoMs:50,...options})
  server.listen(0,'127.0.0.1')
  await once(server,'listening')
  const close=()=>new Promise(resolve=>server.close(resolve))
  t.after(()=>server.listening&&close())
  const request=async(path,body,status=200)=>{
    const response=await fetch('http://127.0.0.1:'+server.address().port+'/api/'+path,
      body?{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)}:{})
    const raw=await response.text()
    assert.equal(response.status,status,raw.slice(0,150))
    return response.headers.get('content-type').includes('json')?JSON.parse(raw):raw
  }
  const field=(body,status)=>request('assessment?source='+(options.apRequest?'live':'demo'),body,status)
  return {close,request,field}
}

test('six explicit confirmations, isolated demo, history, export, diagnostic exclusion and next sample',async t=>{
  const {field,request}=await setup(t)
  await field({...start,soilId:'   '},409)
  let {run}=await field(start)
  await field(start,409)
  await request('start?source=demo',{fieldId:'test',cultivar:'mestiso20',farmSize:1,capsuleVerified:true},409)
  const path='assessments/'+run.id
  await request(path+'.pdf',null,409)
  for(let i=0;i<6;i++) {
    const command=cmd(run)
    const step=await field(command)
    assert.equal(step.run.phase,'stabilizing')
    await field(command,409)
    run=(await field()).run
    assert.equal(run.rows.length,i+1)
    assert.equal(run.rows[i].stage,i<3?'water':'mud')
    assert.equal(run.rows[i].replicate,i%3+1)
    assert.deepEqual((await field()).run.rows,run.rows)
    if(i<5) assert.equal(run.result,null)
  }
  assert.equal(run.result.nbyiPct,70)
  assert.equal(run.result.scaledTha,4.48)
  assert.equal(run.result.stats.waterPh.cv,null)
  assert.equal(run.result.nutrients.p.gap,3)
  assert.equal((await request('runs')).length,0)
  assert.equal((await request('status')).run,null)
  assert.equal((await field(cmd(run,'finish'))).run,null)
  assert.equal((await request('assessments'))[0].phase,'complete')
  assert.match(await request(path+'.pdf'),/^%PDF-/)
  const csv=await request(path+'.csv')
  assert.equal(csv.trim().split('\r\n').length,7)
  assert.match(csv,/rawN/)
  const next=(await field(start)).run
  assert.notEqual(next.id,run.id)
  assert.equal(next.rows.length,0)
  await field(cmd(run,'finish'),409)
  assert.equal((await field(cmd(next,'cancel'))).run.phase,'cancelled')
})

function simulatedBoard(){
  const s={...fixture,phase:'idle',rows:[],id:'',revision:0,result:null}
  const calls=[]
  const apRequest=async(path,method)=>{
    if(path==='/data') throw new Error('Absent diagnostic preview')
    const params=new URL('http://localhost'+path).searchParams
    const op=params.get('op')
    if(op) {
      assert.equal(method,'POST')
      calls.push(op)
      if(op==='start') {
        assert.equal(s.phase,'idle')
        s.revision=1
        s.phase='ready'
        s.id=params.get('id')
      } else {
        assert.equal(s.id,params.get('id'))
        assert.equal(s.revision,Number(params.get('rev')))
        s.revision++
        if(op==='confirm') {
          s.phase='stabilizing'
          s.remainingMs=30000
          if(s.revision===2) throw Object.assign(new Error('Lost response'),{code:'ETIMEDOUT'})
        }
        if(op==='cancel') s.phase='cancelled'
        if(op==='finish') Object.assign(s,{phase:'idle',id:'',rows:[],result:null})
      }
    }
    return JSON.stringify(s)
  }
  return {s,calls,apRequest}
}

test('AP reconciles lost reply and reboot, persists rows across server restart and preserves partial CSV',async t=>{
  const folder=mkdtempSync(join(tmpdir(),'field-'))
  const dbPath=join(folder,'run.db')
  const {s,calls,apRequest}=simulatedBoard()
  const first=await setup(t,{dbPath,apRequest})
  const {run}=await first.field(start)
  await first.field(cmd(run),503)
  const {run:step}=await first.field()
  assert.equal(step.remainingMs,30000)
  await first.field(cmd(run),409)
  assert.deepEqual(calls,['start','confirm'])
  Object.assign(s,{phase:'retry',revision:3,remainingMs:0,issue:'Missing pH'})
  const {run:retry}=await first.field()
  assert.equal(retry.rows.length,0)
  await first.field(cmd(retry))
  Object.assign(s,{phase:'ready',revision:5,remainingMs:0,issue:'',rows:[fixture.rows[0]]})
  assert.equal((await first.field()).run.rows.length,1)
  await first.close()
  const next=await setup(t,{dbPath,apRequest})
  assert.equal((await next.field()).run.id,run.id)
  Object.assign(s,{id:'',phase:'idle',rows:[],revision:0})
  const partial=(await next.field()).run
  assert.equal(partial.phase,'interrupted')
  assert.equal(partial.rows.length,1)
  await next.field(cmd(partial,'finish'))
  assert.match(await next.request('assessments/'+run.id+'.csv'),/interrupted/)
  await next.request('assessments/'+run.id+'.pdf',null,409)
  await next.close()
  rmSync(folder,{recursive:true,force:true})
})

test('reject invalid or reordered board data, and let old firmware keep diagnostic support',async t=>{
  for(const invalid of [{rows:fixture.rows.slice(0,5)}, {rows:[...fixture.rows].reverse()},
    {result:{...fixture.result,nbyiPct:110}}, {profile:'unknown'}])
    assert.throws(()=>parseField(JSON.stringify({...fixture,...invalid})))
  const {field}=await setup(t,{apRequest:async()=>{throw Object.assign(new Error('legacy'),{status:404})}})
  const status=await field()
  assert.equal(status.available,false)
  assert.match(status.message,/firmware/)
})

test('live results come from the board and closing a report releases the board for a new session',async t=>{
  const {s,calls,apRequest}=simulatedBoard()
  const {field,request}=await setup(t,{apRequest})
  s.calibration={...s.calibration,p686:null}
  assert.equal((await field()).available,false)
  await field(start,409)
  assert.deepEqual(calls,[])
  s.calibration=fixture.calibration
  const first=(await field(start)).run
  Object.assign(s,fixture,{id:first.id,result:{...fixture.result,preliminary:true,
    warnings:['Check calibration'], recommendations:['Board supplied this guidance.']}})
  const report=(await field()).run
  assert.equal(report.phase,'complete')
  assert.equal(report.result.recommendations[0],'Board supplied this guidance.')
  assert.equal((await field(cmd(report,'finish'))).run,null)
  assert.equal(s.phase,'idle')
  const next=(await field(start)).run
  assert.notEqual(next.id,report.id)
  assert.equal(next.rows.length,0)
  assert.equal((await request('assessments'))[1].rows.length,6)
  assert.deepEqual(calls,['start','finish','start'])
})
