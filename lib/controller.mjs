import { TestSession } from './session.mjs'

export class Controller {
  constructor(archive, source, options) {
    this.archive = archive
    this.source = source
    this.session = new TestSession(options)
  }

  start(setup) {
    this.tick()
    if (setup.capsuleVerified !== true) throw new Error('Verify the soil capsule before starting.')
    if (!['mestiso20', 'nsic_rc222', 'nsic_rc160', 'nsic_rc480', 'kohaku'].includes(setup.cultivar)
      || !Number.isFinite(setup.farmSize) || setup.farmSize < 0.1
      || typeof setup.fieldId !== 'string' || !setup.fieldId.trim() || setup.fieldId.length > 100
      || /[\x00-\x1f]/.test(setup.fieldId)) {
      throw new Error('Check the cultivar, field ID (up to 100 characters) and area (minimum 0.1 ha).')
    }
    const id = this.session.start()
    this.archive.begin(this.session.run, this.source, setup)
    return id
  }

  stop() {
    this.tick()
    this.session.stop()
  }

  tick() {
    const { session } = this
    const phase = session.phase
    session.checkTimeout()
    if (phase !== session.phase) this.archive.update(session.run)
  }

  interrupt(reason) {
    this.session.finish(reason)
    this.archive.update(this.session.run)
  }

  exchange(packet, device) {
    const { session } = this
    const phase = session.phase
    const count = session.run?.sampleCount
    const response = session.exchange(packet, device)
    if (phase !== session.phase) this.archive.update(session.run)
    if (session.run?.sampleCount !== count) this.archive.append(session.run.id, session.preview)
    return response
  }

  status() {
    this.tick()
    const { session: s, source } = this
    const { samples = [], ...run } = s.run || {}
    return {
      source, serverTime: s.now(), connected: s.connected(), lastSeen: s.lastSeen, freshSetup: s.freshSetup,
      deviceState: s.deviceState, phase: s.phase, preview: s.preview, hardware: s.hardware,
      run: s.run ? { ...run, ...this.archive.get(run.id) } : null,
      samples
    }
  }
}

// This virtual board uses exactly the same state transitions as the device.
// Its commands, samples and run identifiers are isolated from the live board.
export function demoBoard(controller) {
  let runId = null
  let seq = 0
  let t = 0
  return () => {
    t += 0.16
    const wave = (base, range, speed) => +(base + Math.sin(t * speed) * range).toFixed(2)
    const readings = {
      n: wave(45, 2.5, 1.1), p: wave(12.5, 1.2, 0.8), k: wave(110, 4, 0.9),
      temp: wave(28.1, 0.6, 1), moisture: wave(82.4, 2, 0.7), ph: wave(6.25, 0.12, 0.3)
    }
    const hardware = { batteryV: 13.2, batteryPct: 88, sdMounted: true, rssi: -52 }
    const response = controller.exchange(runId
      ? { state: 'running', runId, seq: seq++, readings, hardware }
      : { state: 'idle', readings, hardware })
    if (response.command === 'start') {
      runId = response.runId
      seq = 0
    }
    if (response.command === 'stop') runId = null
  }
}
