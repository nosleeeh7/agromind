import test from 'node:test'
import assert from 'node:assert/strict'
import { TestSession } from '../lib/session.mjs'

const idle = { state: 'idle' }
const sample = (seq = 0, runId = 'run1') => ({
  state: 'running', runId, seq, readings: { temperature: 22.5, moisture: 0, ph: null }
})

function setup() {
  let time = 0
  const session = new TestSession({ now: () => time })
  session.exchange(idle)
  session.start('run1')
  return { session, advance: ms => { time += ms } }
}

test('an offline or busy board cannot start a second test', () => {
  const session = new TestSession()
  assert.throws(() => session.start(), /connect/)
  session.exchange(idle)
  session.start()
  assert.throws(() => session.start(), /idle/)
})

test('start and stop wait for the board, retry after lost responses, and exclude idle previews', () => {
  const { session, advance } = setup()
  for (let i = 0; i < 2; i++) {
    assert.deepEqual(session.exchange({ ...idle, readings: { ph: 7 } }), { command: 'start', runId: 'run1' })
  }
  assert.equal(session.run.startedAt, null)
  assert.equal(session.run.samples.length, 0)
  advance(20)
  session.exchange(sample())
  assert.equal(session.run.startedAt, 20)
  assert.equal(session.phase, 'running')
  session.stop()
  assert.equal(session.phase, 'stopping')
  assert.equal(session.exchange(sample(1)).command, 'stop')
  assert.equal(session.exchange(sample(2)).command, 'stop')
  assert.equal(session.run.samples.length, 1)
  session.exchange(idle)
  assert.equal(session.phase, 'stopped')
})

test('duplicates, stale packets, and other test IDs cannot contaminate results', () => {
  const { session } = setup()
  for (const seq of [0, 1, 1, 0, 3]) session.exchange(sample(seq))
  assert.equal(session.exchange(sample(4, 'other')).command, 'stop')
  assert.deepEqual(session.run.samples.map(row => row.seq), [0, 1, 3])
  assert.deepEqual(session.run.samples[0].readings, sample().readings)
})

test('a delayed connection cannot trigger an expired start', () => {
  const { session, advance } = setup()
  advance(11_000)
  assert.equal(session.exchange(idle).command, 'none')
  assert.equal(session.run.reason, 'start-timeout')
  assert.equal(session.exchange(sample()).command, 'stop')
})

test('stop is queued even during a disconnect', () => {
  const { session, advance } = setup()
  session.exchange(sample())
  advance(11_000)
  assert.equal(session.connected(), false)
  session.stop()
  assert.equal(session.exchange(sample(1)).command, 'stop')
  session.exchange(idle)
  assert.equal(session.phase, 'stopped')
})

test('unexpected device reset leaves the recorded data intact', () => {
  const { session } = setup()
  session.exchange(sample())
  session.exchange(idle)
  assert.equal(session.phase, 'interrupted')
  assert.equal(session.run.samples.length, 1)
  assert.equal(session.exchange(idle).command, 'none')
})

test('malformed readings cannot acknowledge a start or refresh the connection', () => {
  const { session, advance } = setup()
  advance(100)
  for (const readings of [{}, [], { ph: 'NaN' }, { moisture: Infinity }]) {
    assert.throws(() => session.exchange({ ...sample(), readings }), TypeError)
  }
  assert.equal(session.lastSeen, 0)
  assert.equal(session.phase, 'starting')
})
