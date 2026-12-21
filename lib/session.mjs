// A device reports its actual state on each exchange. Returning the same
// command until it is acknowledged makes retries safe when Wi-Fi drops.
export class TestSession {
  constructor({ now = Date.now, timeoutMs = 10_000, historySize = 120 } = {}) {
    this.now = now
    this.timeoutMs = timeoutMs
    this.historySize = historySize
    this.lastSeen = null
    this.deviceState = null
    this.hardware = {}
    this.phase = 'idle'
    this.freshSetup = false
    this.run = null
    this.preview = null
  }

  connected() {
    return this.lastSeen !== null && this.now() - this.lastSeen < this.timeoutMs
  }

  start(id = crypto.randomUUID()) {
    this.checkTimeout()
    if (!this.connected()) throw new Error('Waiting for the ESP32 to connect.')
    if (['starting', 'running', 'stopping'].includes(this.phase) || this.deviceState !== 'idle') {
      throw new Error('Wait for the ESP32 to confirm it is idle.')
    }
    this.run = { id, requestedAt: this.now(), startedAt: null, endedAt: null,
      stopRequestedAt: null, reason: null, sampleCount: 0, samples: [] }
    this.freshSetup = false
    this.preview = null
    this.phase = 'starting'
    return id
  }

  stop() {
    this.checkTimeout()
    if (this.phase === 'starting' || this.phase === 'running') {
      this.run.stopRequestedAt = this.now()
      this.phase = 'stopping'
    }
  }

  finish(reason) {
    this.run.endedAt = this.run.stopRequestedAt ?? this.now()
    this.run.reason = reason
    this.phase = reason === 'stopped' ? 'stopped' : 'interrupted'
  }

  // Release only the displayed run. Saved records and drafts stay in SQLite.
  newSample(id) {
    if (this.run?.id !== id || !['stopped', 'interrupted'].includes(this.phase)) return false
    this.run = null
    this.phase = 'idle'
    this.preview = null
    this.freshSetup = true
    return true
  }

  checkTimeout() {
    if (this.phase === 'starting' && this.now() - this.run.requestedAt >= this.timeoutMs) {
      this.finish('start-timeout')
    } else if (this.phase === 'stopping' && this.now() - this.run.stopRequestedAt >= 15000) {
      this.finish('stop-unconfirmed')
    }
  }

  exchange(packet, device) {
    validatePacket(packet)
    this.checkTimeout()
    const { state, runId, seq, readings } = packet
    const time = this.now()
    this.lastSeen = time
    this.deviceState = state
    this.hardware = { ...packet.hardware }
    if (state === 'idle') {
      if (this.phase === 'running') this.finish('device-stopped')
      if (this.phase === 'stopping') this.finish(this.run.startedAt === null ? 'cancelled' : 'stopped')
      if (readings && !this.freshSetup && this.phase === 'idle') {
        this.preview = { time, readings: { ...readings }, device }
      }
      if (this.phase === 'starting') return { command: 'start', runId: this.run.id }
      return { command: 'none' }
    }

    // A reboot or lost response must never cause another test's data to
    // enter this run. Ask the paired board to return to idle first.
    if (runId !== this.run?.id || !['starting', 'running', 'stopping'].includes(this.phase)) {
      return { command: 'stop', runId }
    }
    if (this.phase === 'starting') {
      this.run.startedAt = time
      this.phase = 'running'
    }
    if (this.phase === 'stopping') return { command: 'stop', runId }

    const last = this.run.samples.at(-1)
    if (readings && (!last || seq > last.seq)) {
      this.preview = { time, seq, readings: { ...readings }, device }
      this.run.samples.push(this.preview)
      this.run.sampleCount++
      if (this.run.samples.length > this.historySize) this.run.samples.shift()
    }
    return { command: 'none' }
  }
}

function validatePacket(packet) {
  if (!packet || !['idle', 'running'].includes(packet.state)) {
    throw new TypeError('Expected an idle or running device state.')
  }
  const { state, runId, seq, readings, hardware } = packet
  if (hardware !== undefined && (!hardware || typeof hardware !== 'object' || Array.isArray(hardware)
    || Object.entries(hardware).some(([key, value]) => {
      if (key === 'sdMounted') return typeof value !== 'boolean'
      return !['batteryV', 'batteryPct', 'rssi'].includes(key) || !Number.isFinite(value)
    }))) throw new TypeError('Invalid hardware details.')
  if (state === 'running' && (typeof runId !== 'string' || !runId || runId.length > 80)) {
    throw new TypeError('A running device must identify its test.')
  }
  if (readings === undefined) return // A heartbeat can acknowledge a command.
  if (state === 'running' && (!Number.isSafeInteger(seq) || seq < 0)) {
    throw new TypeError('A sample needs a non-negative sequence number.')
  }
  if (!readings || typeof readings !== 'object' || Array.isArray(readings)
    || !Object.keys(readings).length || Object.keys(readings).length > 128
    || Object.entries(readings).some(([name, value]) =>
      !name.trim() || name.length > 80 || (value !== null && !Number.isFinite(value)))) {
    throw new TypeError('Expected sensor names mapped to numbers or null for unavailable readings.')
  }
}
