import test from 'node:test'
import assert from 'node:assert/strict'
import { once } from 'node:events'
import { DatabaseSync } from 'node:sqlite'
import { mkdtempSync, rmSync } from 'node:fs'
import { join } from 'node:path'
import { tmpdir } from 'node:os'
import { buildServer } from '../server.mjs'
import { openArchive, toCsv } from '../lib/archive.mjs'
import { AccessPointBoard, decodeSnapshot } from '../lib/esp32.mjs'

// Mirrors the nested JSON emitted by agromind_live_dashboard.ino at fb77efc.
const example = {
  n: 71, up: 77, paused: false,
  temp: { st: 'OK', c: 28.11, note: '1 probe(s) on the bus' },
  moist: { st: 'OK', mv: 1280, sd: 1.5, pct: null, note: 'Wet / in water or soil' },
  ph: { st: 'OK', po: 2550, sd: 3.2, ph: 6.83, note: 'Calibrated' },
  npk: { st: 'OK', n: 6, p: 10, k: 25, baud: 4800, note: 'Modbus reply at 4800 baud, addr 1' },
  cal: { dry: 1872, wet: null, p401: 2985, p686: 2540, p918: 2193, slope: -153.4 }
}
const setup = { cultivar: 'mestiso20', farmSize: 1, fieldId: 'Control A', capsuleVerified: true }

function bench(t, paused = false) {
  const archive = openArchive(':memory:')
  t.after(() => archive.close())
  const data = structuredClone(example)
  data.paused = paused
  let now = 100
  const calls = []
  const faults = {}
  const request = async path => {
    calls.push(path)
    if (faults.offline) throw new Error('Offline')
    if (path === '/data') return JSON.stringify(data)
    if (path !== '/pause') throw new Error('Unexpected path')
    if (!faults.ignoreToggle) data.paused = !data.paused
    if (faults.loseResponse) throw new Error('Lost response')
    return data.paused ? 'paused' : 'running'
  }
  const board = new AccessPointBoard(archive, request, { now: () => now })
  return { data, board, archive, calls, faults, advance: ms => { now += ms } }
}

test('two consecutive samples have independent counts despite a continuous ESP32 reading number', async t => {
  const { data, board, archive, advance, calls } = bench(t)
  await board.poll()
  const first = board.start(setup)
  data.n++
  await board.poll()
  advance(4500)
  board.stop()
  await board.poll()
  advance(1000)
  await board.poll()
  assert.equal(archive.get(first).endedAt, 4600)
  assert.ok(board.session.newSample(first))
  await board.poll()
  assert.equal(board.status().preview, null)
  const next = board.start({ ...setup, fieldId: 'Control B' })
  await board.poll()
  await board.poll()
  assert.equal(board.status().run.sampleCount, 0)
  data.n++
  await board.poll()
  assert.equal(board.status().run.sampleCount, 1)
  assert.equal(board.status().freshSetup, false)
  assert.equal(archive.get(first).sampleCount, 1)
  const [keys, values] = toCsv(archive.read(next)).trim().split('\r\n').map(row => row.split(','))
  assert.equal(values[keys.indexOf('sequence')], '1')
  assert.equal(values[keys.indexOf('board_reading')], '73')
  assert.equal(calls.filter(p => p === '/pause').length, 2)
})

test('already sampling AP waits for fresh counter, ignores duplicates and captures raw calibration', async t => {
  const { data, board, archive, calls } = bench(t)
  await board.poll()
  assert.equal(board.status().preview.readings.n, 6)
  const id = board.start(setup)
  await board.poll()
  assert.equal(board.status().phase, 'starting')
  data.n++
  await board.poll()
  await board.poll()
  assert.equal(board.status().phase, 'running')
  assert.equal(board.status().run.sampleCount, 1)
  assert.equal(calls.filter(p => p === '/pause').length, 0)
  board.stop()
  await board.poll()
  assert.equal(board.status().phase, 'stopping')
  await board.poll()
  assert.equal(board.status().phase, 'stopped')
  const record = archive.read(id)
  assert.equal(record.samples[0].seq, 72)
  assert.equal(record.samples[0].device.cal.p401, 2985)
  assert.equal(record.samples[0].readings.moisture, null)
  const rows = toCsv(record).trim().split('\r\n').map(row => row.split(','))
  assert.equal(rows[0].length, rows[1].length)
  assert.equal(rows[1][rows[0].indexOf('ph_po_mv')], '2550')
  assert.equal(rows[1][rows[0].indexOf('moist_mv')], '1280')
  assert.equal(rows[1][rows[0].indexOf('moist_pct')], '')
  assert.equal(rows[1][rows[0].indexOf('raw_n')], '6')
  assert.equal(calls.filter(p => p === '/pause').length, 1)
  assert.ok(calls.every(path => path === '/pause' || path === '/data'))
})

test('resume and pause are each sent once, even if both responses are lost', async t => {
  const { data, board, calls, faults } = bench(t, true)
  faults.loseResponse = true
  await board.poll()
  board.start(setup)
  await board.poll()
  await board.poll()
  assert.equal(board.status().phase, 'starting')
  data.n++
  await board.poll()
  assert.equal(board.status().phase, 'running')
  board.stop()
  await board.poll()
  board.stop()
  await board.poll()
  await board.poll()
  assert.equal(board.status().phase, 'stopped')
  assert.equal(data.paused, true)
  assert.equal(calls.filter(p => p === '/pause').length, 2)
})

test('unconfirmed Stop expires without toggling again, including after a reconnect', async t => {
  const { data, board, calls, faults, advance } = bench(t)
  await board.poll()
  board.start(setup)
  data.n++
  await board.poll()
  faults.ignoreToggle = true
  board.stop()
  await board.poll()
  await board.poll()
  faults.offline = true
  advance(16000)
  await board.poll()
  assert.equal(board.status().connected, false)
  assert.equal(board.status().run.reason, 'stop-unconfirmed')
  assert.equal(board.status().run.sampleCount, 1)
  faults.offline = false
  await board.poll()
  assert.equal(calls.filter(p => p === '/pause').length, 1)
})

test('an external pause or board reboot ends the recording with no automatic resume', async t => {
  for (const reason of ['device-paused', 'device-restarted']) {
    const { data, board, calls } = bench(t)
    await board.poll()
    board.start(setup)
    data.n++
    await board.poll()
    if (reason === 'device-paused') data.paused = true
    else { data.n = 0; data.up = 1 }
    await board.poll()
    await board.poll()
    assert.equal(board.status().run.reason, reason)
    assert.equal(board.status().run.sampleCount, 1)
    assert.ok(!calls.includes('/pause'))
  }
})

test('malformed packets are rejected, failed and suspect values stay out of diagnostics, zeros survive', async t => {
  for (const invalid of [{}, { ...example, n: null }, { ...example, paused: 'true' },
    { ...example, temp: { st: 'OK', c: '29' } }, { ...example, npk: { st: 'OFF' } }]) {
    assert.throws(() => decodeSnapshot(JSON.stringify(invalid)))
  }
  const { data, board, calls } = bench(t)
  data.temp = { st: 'CHECK', c: 85 }
  data.ph.st = 'FAIL'
  data.npk.n = 0
  await board.poll()
  const { preview } = board.status()
  assert.equal(preview.readings.temp, null)
  assert.equal(preview.device.temp.c, 85)
  assert.equal(preview.readings.ph, null)
  assert.equal(preview.readings.n, 0)
  board.start(setup)
  board.stop()
  await board.poll()
  assert.equal(board.status().run.reason, 'cancelled')
  assert.ok(!calls.includes('/pause'))
})

test('live JSON endpoint, Start, Stop, Save and CSV work with the AP transport isolated from push and demo', async t => {
  const data = structuredClone(example)
  const server = buildServer({ pollMs: 20, token: 'unused', apRequest: async path => {
    if (path === '/pause') { data.paused = !data.paused; return 'paused' }
    if (!data.paused) data.n++
    return JSON.stringify(data)
  } })
  server.listen(0, '127.0.0.1')
  await once(server, 'listening')
  t.after(() => server.close())
  const base = 'http://127.0.0.1:' + server.address().port + '/api/'
  const api = async (path, body) => {
    const response = await fetch(base + path, body ? { method: 'POST',
      headers: { 'content-type': 'application/json' }, body: JSON.stringify(body) } : {})
    assert.equal(response.status, 200)
    return response.json()
  }
  const waitFor = async predicate => {
    for (let i = 0; i < 75; i++) {
      const status = await api('status')
      if (predicate(status)) return status
      await new Promise(resolve => setTimeout(resolve, 20))
    }
    assert.fail('AP status failed to update')
  }
  const idle = await waitFor(s => s.connected)
  assert.equal(idle.connection, 'esp32-ap')
  assert.equal(idle.device.ph.ph, 6.83)
  assert.equal((await api('status?source=demo')).connection, 'demo')
  const fake = await fetch(base + 'device', { method: 'POST', headers: { authorization: 'Bearer unused' } })
  assert.equal(fake.status, 409)
  const { run } = await api('start', setup)
  await waitFor(s => s.run?.sampleCount >= 2)
  await api('stop', { runId: run.id })
  await waitFor(s => s.phase === 'stopped')
  const path = 'runs/' + run.id
  await api(path + '/save', { name: 'Test A' })
  const saved = await api(path)
  assert.equal(saved.name, 'Test A')
  assert.equal(saved.samples[0].device.moist.mv, 1280)
  assert.equal(saved.samples[0].readings.ph, 6.83)
  assert.match(await (await fetch(base + path + '.csv')).text(), /ph_po_mv/)
})

test('pre-AP SQLite archives gain the optional column without losing records', t => {
  const dir = mkdtempSync(join(tmpdir(), 'agromind-migration-'))
  const path = join(dir, 'legacy.db')
  const db = new DatabaseSync(path)
  db.exec("CREATE TABLE samples (runId TEXT, seq INTEGER, time INTEGER, readings TEXT, PRIMARY KEY (runId,seq)); INSERT INTO samples VALUES ('old',1,100,'{\"ph\":6.5}');")
  db.close()
  const archive = openArchive(path)
  t.after(() => { archive.close(); rmSync(dir, { recursive: true, force: true }) })
  archive.begin({ id: 'old', requestedAt: 50 }, 'live', setup)
  assert.equal(archive.read('old').samples[0].readings.ph, 6.5)
})
