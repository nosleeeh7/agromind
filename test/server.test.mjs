import test from 'node:test'
import assert from 'node:assert/strict'
import { once } from 'node:events'
import { mkdtempSync, rmSync } from 'node:fs'
import { join } from 'node:path'
import { tmpdir } from 'node:os'
import { buildServer } from '../server.mjs'
import { supabaseBackup } from '../lib/archive.mjs'

const setup = { cultivar: 'nsic_rc222', farmSize: 1.5, fieldId: 'South, 1', capsuleVerified: true }
const readings = { n: 45, p: 12.5, k: 110, ph: 6.25, moisture: 82.4, temp: 28.1 }
const idle = { state: 'idle', hardware: { rssi: -53, batteryV: 12.8, sdMounted: false } }
const token = 'development-test-only'

async function listen(t, options = {}) {
  const server = buildServer({ token, ...options })
  server.listen(0, '127.0.0.1')
  await once(server, 'listening')
  const close = () => new Promise(resolve => server.close(resolve))
  t.after(() => server.listening && close())
  const url = 'http://127.0.0.1:' + server.address().port
  const request = async (path, data, code = 200, headers = {}) => {
    const response = await fetch(url + '/api/' + path, {
      method: data === undefined ? 'GET' : 'POST',
      body: JSON.stringify(data),
      headers: { 'Content-Type': 'application/json', ...headers }
    })
    const body = await response.text()
    assert.equal(response.status, code, body)
    return response.headers.get('content-type').includes('json') ? JSON.parse(body) : body
  }
  const board = (data, code) => request('device', data, code, { authorization: 'Bearer ' + token })
  const start = async () => {
    await board(idle)
    const { run } = await request('start', setup)
    const command = await board(idle)
    assert.deepEqual(command, { command: 'start', runId: run.id })
    await board({ state: 'running', runId: run.id, seq: 1, readings })
    return run.id
  }
  return { request, board, start, close, url }
}

test('New Sample preserves drafts and named reports, rejects stale requests and resets the test', async t => {
  const { request, board, start, url } = await listen(t)
  const id = await start()
  const report = 'runs/' + id + '.pdf'
  await request(report, undefined, 409)
  await request('finish', { runId: id }, 409)
  await request('stop', { runId: id })
  await request('finish', { runId: id }, 409)
  await board(idle)
  await request('finish', { runId: 'stale' }, 409)
  await request('finish?source=demo', { runId: id }, 409)
  const reset = await request('finish', { runId: id })
  assert.equal(reset.phase, 'idle')
  assert.equal(reset.freshSetup, true)
  assert.equal(reset.run, null)
  await board({ ...idle, readings })
  assert.equal((await request('status')).preview, null)
  assert.deepEqual((await request('status')).samples, [])
  const second = await start()
  assert.notEqual(second, id)
  assert.equal((await request('status')).run.sampleCount, 1)
  await request('finish', { runId: id }, 409)
  assert.equal((await request('runs/' + id)).savedAt, null)
  const download = await fetch(url + '/api/' + report)
  assert.equal(download.status, 200)
  assert.equal(download.headers.get('content-type'), 'application/pdf')
  assert.match(download.headers.get('content-disposition'), /^attachment; filename="AgroMind-live-[\w-]+\.pdf"$/)
  const file = Buffer.from(await download.arrayBuffer())
  assert.equal(file.subarray(0, 5).toString(), '%PDF-')
  assert.equal(file.subarray(-5).toString(), '%%EOF')
  await request('stop', { runId: second })
  await board(idle)
  await request('runs/' + second + '/save', { name: 'Second sample' })
  await request('finish', { runId: second })
  const history = await request('runs')
  assert.equal(history.length, 2)
  assert.equal(history.find(r => r.id === second).name, 'Second sample')
  assert.equal(history.find(r => r.id === id).sampleCount, 1)
})

test('real HTTP exchange through Start, telemetry, Stop, Save, history and CSV', async t => {
  const { request, board, start } = await listen(t)
  await request('start', setup, 409)
  const id = await start()
  const packet = { state: 'running', runId: id, seq: 2, readings: { ...readings, n: 0, ph: null } }
  await board(packet)
  await board(packet)
  const status = await request('status')
  assert.equal(status.run.sampleCount, 2)
  assert.equal(status.run.cultivar, setup.cultivar)
  assert.equal(status.run.farmSize, setup.farmSize)
  assert.equal(status.phase, 'running')
  const route = 'runs/' + id
  await request(route + '/save', { name: 'A' }, 409)
  await request('stop', { runId: 'stale' }, 409)
  assert.equal((await request('stop', { runId: id })).phase, 'stopping')
  assert.equal((await board(packet)).command, 'stop')
  await board(idle)
  const final = await request('status')
  assert.equal(final.phase, 'stopped')
  assert.deepEqual(final.hardware, idle.hardware)
  const result = await request(route + '/save', { name: ' Field test ' })
  assert.equal(result.run.name, 'Field test')
  assert.ok(result.run.savedAt)
  assert.equal((await request('runs')).length, 1)
  assert.deepEqual((await request(route)).samples[1].readings, packet.readings)
  const csv = await request(route + '.csv')
  assert.equal(csv.trim().split('\r\n').length, 3)
  assert.ok(csv.includes('live,"South, 1",nsic_rc222,1.5'))
  assert.ok(csv.includes(',0,12.5,110,,82.4,28.1'))
})

test('operator credentials and device credentials are separate, commands require same origin', async t => {
  const { request, board } = await listen(t, { password: 'operator' })
  const operator = { authorization: 'Basic ' + Buffer.from('agromind:operator').toString('base64') }
  await request('device', idle, 401, operator)
  await request('status', undefined, 401, { authorization: 'Bearer ' + token })
  await board(idle)
  await request('status', undefined, 200, operator)
  await request('start', setup, 403, { ...operator, origin: 'https://another.example' })
  await request('start', { ...setup, capsuleVerified: false }, 409, operator)
  await request('start', { ...setup, farmSize: 0 }, 409, operator)
  await board({ ...idle, hardware: { sdMounted: 'YES' } }, 400)
  await board({ ...idle, readings: { n: 'unavailable' } }, 400)
  assert.equal((await request('status', undefined, 200, operator)).phase, 'idle')
})

test('a demo rehearsal never talks to the live board or backs up demo data', async t => {
  let sent = 0
  const { request, board } = await listen(t, { demoMs: 20, backup: async () => sent++ })
  const { run } = await request('start?source=demo', setup)
  const waitFor = async predicate => {
    for (let i = 0; i < 80; i++) {
      const snapshot = await request('status?source=demo')
      if (predicate(snapshot)) return snapshot
      await new Promise(resolve => setTimeout(resolve, 20))
    }
    assert.fail('Demo state did not update')
  }
  const demo = await waitFor(s => s.samples.length)
  assert.deepEqual(Object.keys(demo.preview.readings).sort(), Object.keys(readings).sort())
  assert.equal((await board(idle)).command, 'none')
  assert.equal((await request('status')).run, null)
  await request('stop?source=demo', { runId: run.id })
  await waitFor(s => s.phase === 'stopped')
  await request('runs/' + run.id + '/save', { name: 'Demo' })
  assert.equal(sent, 0)
})

test('backup failure leaves the result available locally, then retry upserts the same test', async t => {
  const sent = []
  const backup = supabaseBackup('https://test.supabase.co', 'server-only', async (url, options) => {
    assert.equal(url.pathname, '/rest/v1/agromind_tests')
    assert.equal(options.headers.apikey, 'server-only')
    sent.push(JSON.parse(options.body))
    return { ok: sent.length > 1 }
  })
  const { board, request, start } = await listen(t, { backup })
  const id = await start()
  await request('stop', { runId: id })
  await board(idle)
  const save = () => request('runs/' + id + '/save', { name: 'Trial' })
  const first = await save()
  assert.match(first.warning, /locally/)
  assert.ok(first.run.savedAt)
  assert.equal(first.run.syncedAt, null)
  const second = await save()
  assert.ok(second.run.syncedAt)
  assert.deepEqual(sent.map(body => body.id), [id, id])
  assert.deepEqual(sent[0].result.samples[0].readings, readings)
})

test('restart keeps a partial test, does not resume without confirmation', async t => {
  const dir = mkdtempSync(join(tmpdir(), 'agromind-test-'))
  t.after(() => rmSync(dir, { recursive: true, force: true }))
  const dbPath = join(dir, 'test.db')
  const first = await listen(t, { dbPath })
  const id = await first.start()
  await first.close()
  const second = await listen(t, { dbPath })
  const record = await second.request('runs/' + id)
  assert.equal(record.reason, 'server-restart')
  assert.deepEqual(record.samples[0].readings, readings)
  assert.equal((await second.board({ state: 'running', runId: id })).command, 'stop')
  assert.equal((await second.board(idle)).command, 'none')
  await second.close()
})
