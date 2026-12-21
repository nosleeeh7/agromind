import { createServer } from 'node:http'
import { mkdirSync } from 'node:fs'
import { readFile } from 'node:fs/promises'
import { timingSafeEqual } from 'node:crypto'
import { extname, resolve, sep } from 'node:path'
import { fileURLToPath } from 'node:url'
import { openArchive, supabaseBackup, toCsv } from './lib/archive.mjs'
import { Controller, demoBoard } from './lib/controller.mjs'
import { AccessPointBoard, esp32Client } from './lib/esp32.mjs'
import { testReport } from './lib/report.mjs'
import { createAssessment } from './lib/assessment.mjs'
import { fieldPdf,fieldCsv } from './lib/field-report.mjs'

const publicRoot = fileURLToPath(new URL('./public/', import.meta.url))
const mime = {
  '.html': 'text/html; charset=utf-8', '.css': 'text/css', '.js': 'text/javascript',
  '.mjs': 'text/javascript', '.svg': 'image/svg+xml', '.ico': 'image/x-icon',
  '.png': 'image/png', '.webp': 'image/webp', '.woff2': 'font/woff2'
}

class RequestError extends Error {
  constructor(code, message) { super(message); this.code = code }
}

function matches(actual, expected) {
  const a = Buffer.from(actual ?? '')
  const b = Buffer.from(expected)
  return a.length === b.length && timingSafeEqual(a, b)
}

async function readJson(req) {
  if (req.headers['content-type']?.split(';')[0].trim() !== 'application/json') {
    throw new RequestError(415, 'Send application/json.')
  }
  const chunks = []
  let size = 0
  for await (const chunk of req) {
    size += chunk.length
    if (size > 32_768) throw new RequestError(413, 'Message too large.')
    chunks.push(chunk)
  }
  try {
    const data = JSON.parse(Buffer.concat(chunks).toString())
    if (data && typeof data === 'object' && !Array.isArray(data)) return data
  } catch {}
  throw new RequestError(400, 'Expected a JSON object.')
}

async function sendFile(path, res) {
  const file = resolve(publicRoot, path === '/' ? 'index.html' : path.slice(1))
  const type = mime[extname(file)]
  if (!type || !file.startsWith(resolve(publicRoot) + sep)) throw new RequestError(404, 'File not found.')
  const data = await readFile(file).catch(() => { throw new RequestError(404, 'File not found.') })
  res.writeHead(200, { 'Content-Type': type })
  res.end(data)
}

export function buildServer({ dbPath = ':memory:', password, token, backup, demoMs = 1000,
  apRequest, pollMs = 750, demoFieldMs = 3000 } = {}) {
  const archive = openArchive(dbPath)
  const live = apRequest ? new AccessPointBoard(archive, apRequest) : new Controller(archive, 'live')
  const demo = new Controller(archive, 'demo')
  const fields = {
    live: createAssessment({ archive,board:live,source:'live',apRequest }),
    demo: createAssessment({ archive,board:demo,source:'demo',demoFieldMs })
  }
  const fieldTimer = setInterval(()=>{fields.live.tick(); fields.demo.tick()},500).unref()
  const simulate = demoBoard(demo)
  simulate()
  const timer = setInterval(simulate, demoMs)
  timer.unref()
  let watchUntil = 0
  const poller = apRequest && setInterval(() => {
    if (Date.now() < watchUntil || ['starting','running','stopping'].includes(live.session.phase)) {
      live.poll().catch(err => console.error('ESP32 polling error', err))
    }
  }, pollMs).unref()
  const syncing = new Set()
  const server = createServer(async (req, res) => {
    res.setHeader('Cache-Control', 'no-store')
    res.setHeader('X-Content-Type-Options', 'nosniff')
    res.setHeader('X-Frame-Options', 'DENY')
    res.setHeader('Referrer-Policy', 'no-referrer')
    const json = (data, code = 200) => {
      res.writeHead(code, { 'Content-Type': 'application/json' })
      res.end(JSON.stringify(data))
    }
    try {
      const url = new URL(req.url, 'http://localhost')
      const path = url.pathname
      const post = req.method === 'POST'
      const get = req.method === 'GET'
      if (post && path === '/api/device') {
        if (apRequest) throw new RequestError(409, 'Live is paired with the ESP32 access point.')
        if (!token || !matches(req.headers.authorization, 'Bearer ' + token)) {
          throw new RequestError(401, 'Device authentication required.')
        }
        const body = await readJson(req)
        try { return json(live.exchange(body)) }
        catch (err) {
          if (err instanceof TypeError) throw new RequestError(400, err.message)
          throw err
        }
      }
      if (password) {
        const auth = 'Basic ' + Buffer.from('agromind:' + password).toString('base64')
        if (!matches(req.headers.authorization, auth)) {
          res.setHeader('WWW-Authenticate', 'Basic realm="Agromind", charset="UTF-8"')
          throw new RequestError(401, 'Operator sign-in required.')
        }
      } else if (!['127.0.0.1', '::1', '::ffff:127.0.0.1'].includes(req.socket.remoteAddress)
        || !/^(localhost|127\.0\.0\.1|\[::1\])(:\d+)?$/i.test(req.headers.host ?? '')) {
        throw new RequestError(403, 'Local access only.')
      }
      if (post && req.headers.origin && !['https://', 'http://'].some(s => req.headers.origin === s + req.headers.host)) {
        throw new RequestError(403, 'Cross-origin commands are disabled.')
      }
      if (get && !path.startsWith('/api/')) return await sendFile(path, res)

      const source = url.searchParams.get('source') ?? 'live'
      if (!['demo', 'live'].includes(source)) throw new RequestError(400, 'Unknown data source.')
      const board = source === 'demo' ? demo : live
      const status = () => {
        if (source === 'live' && apRequest) watchUntil = Date.now() + 15000
        return { ...board.status(), cloudEnabled: !!backup, deviceEnabled: !!(apRequest || token),
          connection: source === 'demo' ? 'demo' : apRequest ? 'esp32-ap' : 'push' }
      }
      const field = fields[source]
      if (get && path === '/api/status') return json({...status(),assessmentActive:field.busy()})
      if (path === '/api/assessment' && (get || post)) {
        if (source==='live' && apRequest) watchUntil=Date.now()+15000
        const body = post && await readJson(req)
        try { return json(await (post ? field.command(body) : field.poll())) }
        catch (err) {
          if (err.code || err.status || err instanceof SyntaxError)
            throw new RequestError(503,'Check the ESP32 connection and refresh the current step.')
          throw new RequestError(409,err.message)
        }
      }
      if (get && path === '/api/assessments') return json(archive.fields())
      const fieldFile=path.match(/^\/api\/assessments\/([a-f0-9-]{36})\.(csv|pdf)$/)
      if (get && fieldFile) {
        const [,id,extension]=fieldFile
        const record=archive.field(id)
        if (!record) throw new RequestError(404,'Assessment not found.')
        const pdf=extension==='pdf'
        if (!record.endedAt || !record.rows.length || (pdf && !record.result))
          throw new RequestError(409,'Finish collecting readings before exporting.')
        const file=pdf?await fieldPdf(record):Buffer.from(fieldCsv(record))
        res.writeHead(200,{
          'Content-Type':pdf?'application/pdf':'text/csv; charset=utf-8',
          'Content-Disposition':'attachment; filename="AgroMind-assessment-'+record.source+'-'+id.slice(0,8)+'.'+extension+'"',
          'Content-Length':file.length
        })
        return res.end(file)
      }
      if (get && path === '/api/runs') return json(archive.list())
      if (post && path === '/api/start') {
        const setup = await readJson(req)
        if (field.busy() || (source==='live' && live.device?.fieldActive))
          throw new RequestError(409,'Finish or cancel the field assessment first.')
        try { board.start(setup) }
        catch (err) {
          if (err.code) throw err
          throw new RequestError(409, err.message)
        }
        return json(status())
      }
      if (post && path === '/api/stop') {
        const body = await readJson(req)
        if (!body.runId || body.runId !== board.session.run?.id) throw new RequestError(409, 'Test has changed. Refresh first.')
        board.stop()
        return json(status())
      }
      if (post && path === '/api/finish') {
        const { runId } = await readJson(req)
        if (!runId || !board.session.newSample(runId)) {
          throw new RequestError(409, 'Only the current stopped test can be closed. Check the test status.')
        }
        return json(status())
      }
      const match = path.match(/^\/api\/runs\/([a-f0-9-]{36})(\.csv|\.pdf|\/save)?$/)
      if (match) {
        const [, id, action] = match
        const run = archive.get(id)
        if (!run) throw new RequestError(404, 'Test not found.')
        if (get && !action) return json(archive.read(id))
        if (get && action === '.pdf') {
          if (run.endedAt == null || !run.sampleCount) throw new RequestError(409, 'Stop a test with readings before exporting.')
          const pdf = await testReport(archive.read(id))
          const field = run.fieldId.replace(/[^a-z0-9_-]+/gi, '-').slice(0, 40)
          res.writeHead(200, {
            'Content-Type': 'application/pdf',
            'Content-Disposition': 'attachment; filename="AgroMind-' + run.source + '-' + field + '-' + id.slice(0, 8) + '.pdf"',
            'Content-Length': pdf.length
          })
          return res.end(pdf)
        }
        if (get && action === '.csv') {
          res.writeHead(200, {
            'Content-Type': 'text/csv; charset=utf-8',
            'Content-Disposition': 'attachment; filename="agromind-' + run.source + '-' + id + '.csv"'
          })
          return res.end(toCsv(archive.read(id)))
        }
        if (post && action === '/save') {
          const { name } = await readJson(req)
          if (!run.endedAt || !run.sampleCount) throw new RequestError(409, 'Stop a test with readings before saving.')
          if (typeof name !== 'string' || !name.trim() || name.length > 100) throw new RequestError(400, 'Enter a test name up to 100 characters.')
          if (syncing.has(id)) throw new RequestError(409, 'Backup already in progress.')
          archive.save(id, name.trim())
          let warning = null
          if (backup && run.source === 'live') {
            syncing.add(id)
            try {
              const result = archive.read(id)
              await backup(result)
              archive.markSynced(result)
            } catch {
              warning = 'Saved locally. Supabase backup failed. Save again to retry.'
            } finally { syncing.delete(id) }
          }
          return json({ run: archive.get(id), warning })
        }
      }
      throw new RequestError(404, 'Route not found.')
    } catch (err) {
      if (err instanceof RequestError) return json({ error: err.message }, err.code)
      console.error(err)
      json({ error: 'Server error. Check the Agromind server log.' }, 500)
    }
  })
  // A second launcher can fail to bind while a test is running on the
  // original server. Only mark old runs interrupted after winning the port.
  server.once('listening', () => archive.recover())
  server.on('close', () => {
    clearInterval(fieldTimer)
    clearInterval(timer)
    if (poller) { clearInterval(poller); live.closed = true }
    archive.close()
  })
  return server
}

if (import.meta.main) {
  const { HOST = '127.0.0.1', DEVICE_MODE = 'esp32-ap', PORT: port = '3030', OPERATOR_PASSWORD: password,
    DEVICE_TOKEN: token, SUPABASE_URL, SUPABASE_SECRET_KEY, DATA_DIR = 'data' } = process.env
  if (!['esp32-ap','push'].includes(DEVICE_MODE)) throw new Error('Set DEVICE_MODE to esp32-ap or push.')
  const apRequest = DEVICE_MODE === 'esp32-ap' ? esp32Client() : null
  const host = apRequest ? '127.0.0.1' : HOST
  if (!['localhost', '127.0.0.1', '::1'].includes(host)
    && (!token || token.length < 20 || (password && (password.length < 20 || password === token)))) {
    throw new Error('Choose a random DEVICE_TOKEN of at least 20 characters. If set, OPERATOR_PASSWORD must be at least 20 characters and different.')
  }
  mkdirSync(DATA_DIR, { recursive: true })
  const server = buildServer({ dbPath: resolve(DATA_DIR, 'agromind.db'), password, token, apRequest,
    backup: supabaseBackup(SUPABASE_URL, SUPABASE_SECRET_KEY) })
  server.listen(Number(port), host, () => {
    console.log('AgroMind running at http://' + (host === '0.0.0.0' ? '127.0.0.1' : host) + ':' + server.address().port)
    if (apRequest) console.log('Live input via AgroMind-Tester Wi-Fi at 192.168.4.1.')
    else if (!token) console.log('ESP32 input disabled until DEVICE_TOKEN is configured.')
  })
}
