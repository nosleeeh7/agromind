import { networkInterfaces } from 'node:os'
import { request } from 'node:http'
import { Controller } from './controller.mjs'

// The live_dashboard sketch hosts a private AP. No password, bearer token
// or calibration write is sent by this client. Never follow a redirect.
export function esp32Client() {
  return (path, method = 'GET') => new Promise((resolve, reject) => {
    const local = Object.values(networkInterfaces()).flat().find(a =>
      a.family === 'IPv4' && !a.internal && a.address.startsWith('192.168.4.') && a.address !== '192.168.4.1')
    if (!local) return reject(new Error('Join AgroMind-Tester.'))
    // A fresh, non-pooled request is important because /pause is a toggle.
    const req = request({
      hostname: '192.168.4.1', localAddress: local.address, path, agent: false, method,
      signal: AbortSignal.timeout(2500)
    }, res => {
      if (res.statusCode !== 200) {
        res.resume()
        return reject(Object.assign(new Error('Unexpected ESP32 response.'), { status: res.statusCode }))
      }
      let body = ''
      res.setEncoding('utf8')
      res.on('error', reject)
      res.on('data', chunk => {
        body += chunk
        if (body.length > 16384) res.destroy(new Error('ESP32 response too large.'))
      })
      res.on('end', () => resolve(body))
    })
    req.on('error', reject)
    req.end()
  })
}

const fields = {
  temp: ['c'], moist: ['mv', 'sd', 'pct'], ph: ['po', 'sd', 'ph'],
  npk: ['n', 'p', 'k', 'baud'], cal: ['dry', 'wet', 'p401', 'p686', 'p918', 'slope']
}

// Contract of nosleeeh7/agromind agromind_live_dashboard.ino handleData().
// The top-level n is the fast sensor counter. Nitrogen is npk.n.
export function decodeSnapshot(text) {
  const input = JSON.parse(text)
  if (!Number.isSafeInteger(input?.n) || input.n < 0 || !Number.isSafeInteger(input.up)
    || input.up < 0 || typeof input.paused !== 'boolean') throw new Error('Invalid ESP32 header.')
  const result = { n: input.n, up: input.up, paused: input.paused, fieldActive:input.fieldActive === true }
  for (const [name, keys] of Object.entries(fields)) {
    const group = input[name]
    if (!group || typeof group !== 'object') throw new Error('Missing ' + name)
    const values = {}
    if (name !== 'cal') {
      if (!['OK','FAIL','CHECK'].includes(group.st)) throw new Error('Invalid probe status.')
      values.st = group.st
      values.note = typeof group.note === 'string' ? group.note.slice(0, 180) : ''
    }
    for (const key of keys) {
      const value = group[key]
      if (value !== null && !Number.isFinite(value)) throw new Error('Invalid ' + name + '.' + key)
      values[key] = value
    }
    result[name] = values
  }
  return result
}

export function readingsFor({ temp, moist, ph, npk }) {
  // Keep suspect raw values and status in the snapshot/CSV, away from the
  // diagnostic estimates. Calibration math stays on the board.
  return {
    n: npk.st === 'OK' ? npk.n : null,
    p: npk.st === 'OK' ? npk.p : null,
    k: npk.st === 'OK' ? npk.k : null,
    ph: ph.st === 'OK' ? ph.ph : null,
    moisture: moist.st === 'OK' ? moist.pct : null,
    temp: temp.st === 'OK' ? temp.c : null
  }
}

export class AccessPointBoard extends Controller {
  constructor(archive, request, options) {
    super(archive, 'live', options)
    this.request = request
    this.device = null
    this.inFlight = false
    this.closed = false
  }

  start(setup) {
    const id = super.start(setup)
    this.startCounter = this.device.n
    this.toggleSent = false
    return id
  }

  stop() {
    if (this.session.phase === 'stopping') return
    if (this.session.phase === 'starting' && !this.toggleSent) {
      this.interrupt('cancelled')
      return
    }
    super.stop()
    this.toggleSent = false
  }

  status() {
    return { ...super.status(), device: this.device }
  }

  async poll() {
    if (this.inFlight || this.closed) return
    this.inFlight = true
    try {
      this.tick()
      const { phase, run } = this.session
      let data
      try { data = decodeSnapshot(await this.request('/data')) }
      catch { return } // Missing or malformed replies must not refresh lastSeen.
      if (this.closed) return
      this.tick()
      // Ignore any pre-command response that was already in flight.
      if (this.session.phase !== phase || this.session.run !== run) return
      const previous = this.device
      this.device = data
      const active = ['starting', 'running', 'stopping'].includes(phase)
      if (active && previous && (data.n < previous.n || data.up < previous.up)) {
        this.interrupt('device-restarted')
      } else if (phase === 'running' && data.paused) {
        this.interrupt('device-paused')
      } else if ((phase === 'stopping' && !data.paused) || (phase === 'starting' && data.paused)) {
        this.session.lastSeen = this.session.now()
        if (!this.toggleSent) {
          this.toggleSent = true
          // If the response is lost the toggle may already have happened.
          // Never repeat it. Only a subsequent /data can confirm completion.
          try { await this.request('/pause') } catch {}
        }
        return
      } else if (phase === 'running' || (phase === 'starting' && data.n > this.startCounter)) {
        this.exchange({ state: 'running', runId: run.id, seq: data.n, readings: readingsFor(data) }, data)
        this.lastReadingAt = this.session.preview.time
        return
      }
      // The board samples continuously at boot. Until explicitly started,
      // these are previews. A paused board is also ready to start a new run.
      this.exchange({ state: 'idle', readings: readingsFor(data) }, data)
      if (this.session.phase !== 'idle' || !this.session.preview) return
      if (previous && previous.n === data.n && this.lastReadingAt != null) {
        this.session.preview.time = this.lastReadingAt
      } else {
        this.lastReadingAt = this.session.preview.time
      }
    } finally {
      this.inFlight = false
    }
  }
}
