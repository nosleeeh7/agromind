import { DatabaseSync } from 'node:sqlite'

export function openArchive(path) {
  const db = new DatabaseSync(path)
  db.exec(`
    PRAGMA foreign_keys = ON;
    CREATE TABLE IF NOT EXISTS assessments (
      id TEXT PRIMARY KEY, source TEXT NOT NULL, startedAt INTEGER NOT NULL,
      closed INTEGER NOT NULL DEFAULT 0, record TEXT NOT NULL
    );
    CREATE UNIQUE INDEX IF NOT EXISTS current_assessment ON assessments(source) WHERE closed=0;
    CREATE TABLE IF NOT EXISTS runs (
      id TEXT PRIMARY KEY, source TEXT NOT NULL, name TEXT,
      fieldId TEXT NOT NULL, cultivar TEXT NOT NULL, farmSize REAL NOT NULL,
      requestedAt INTEGER NOT NULL, startedAt INTEGER, endedAt INTEGER,
      reason TEXT, savedAt INTEGER, syncedAt INTEGER
    );
    CREATE TABLE IF NOT EXISTS samples (
      runId TEXT NOT NULL REFERENCES runs(id), seq INTEGER NOT NULL,
      time INTEGER NOT NULL, readings TEXT NOT NULL, device TEXT, PRIMARY KEY (runId,seq)
    );
  `)
  if (!db.prepare('PRAGMA table_info(samples)').all().some(c => c.name === 'device')) {
    db.exec('ALTER TABLE samples ADD COLUMN device TEXT')
  }
  const recover = db.prepare("UPDATE runs SET endedAt = ?, reason = 'server-restart' WHERE endedAt IS NULL")
  const insert = db.prepare('INSERT INTO runs (id, source, requestedAt, fieldId, cultivar, farmSize) VALUES (?,?,?,?,?,?)')
  const update = db.prepare('UPDATE runs SET startedAt = ?, endedAt = ?, reason = ? WHERE id = ?')
  const append = db.prepare('INSERT INTO samples (runId,seq,time,readings,device) VALUES (?, ?, ?, ?, ?)')
  const summary = 'SELECT *, (SELECT count(*) FROM samples WHERE runId = runs.id) AS sampleCount FROM runs'
  const list = db.prepare(summary + ' ORDER BY requestedAt DESC')
  const get = db.prepare(summary + ' WHERE id = ?')
  const rows = db.prepare('SELECT seq,time,readings,device FROM samples WHERE runId = ? ORDER BY seq')
  const save = db.prepare('UPDATE runs SET name = ?, savedAt = ?, syncedAt = NULL WHERE id = ?')
  const sync = db.prepare('UPDATE runs SET syncedAt = ? WHERE id = ? AND savedAt = ?')
  const saveField = db.prepare('INSERT INTO assessments(id,source,startedAt,record) VALUES(?,?,?,?) ON CONFLICT(id) DO UPDATE SET record=excluded.record')
  const parseField = row => row ? JSON.parse(row.record) : null

  return {
    currentField: source => parseField(db.prepare('SELECT record FROM assessments WHERE source=? AND closed=0').get(source)),
    field: id => parseField(db.prepare('SELECT record FROM assessments WHERE id=?').get(id)),
    fields: () => db.prepare('SELECT record FROM assessments ORDER BY startedAt DESC').all().map(parseField),
    storeField: run => saveField.run(run.id,run.source,run.startedAt,JSON.stringify(run)),
    closeField: id => db.prepare('UPDATE assessments SET closed=1 WHERE id=?').run(id),
    recover: () => recover.run(Date.now()),
    begin: (run, source, setup) => insert.run(run.id, source, run.requestedAt,
      setup.fieldId.trim(), setup.cultivar, setup.farmSize),
    update: run => update.run(run.startedAt, run.endedAt, run.reason, run.id),
    append: (id, row) => append.run(id, row.seq, row.time, JSON.stringify(row.readings),
      row.device ? JSON.stringify(row.device) : null),
    list: () => list.all(),
    get: id => get.get(id),
    read(id) {
      const info = get.get(id)
      if (!info) return null
      const samples = rows.all(id).map(row => ({ ...row, readings: JSON.parse(row.readings),
        device: row.device ? JSON.parse(row.device) : undefined }))
      return { ...info, samples }
    },
    save: (id, name) => save.run(name, Date.now(), id),
    markSynced: run => sync.run(Date.now(), run.id, run.savedAt),
    close: () => db.close()
  }
}

export function toCsv(run) {
  const keys = new Set(run.samples.flatMap(row => Object.keys(row.readings)))
  const columns = [...keys].map(key => '"sensor.' + key.replaceAll('"','""') + '"')
  const field = run.fieldId.replace(/^[=+@-]/, "'$&").replaceAll('"','""')
  const boardColumns = run.samples.some(row => row.device)
    ? ['board_reading', 'uptime_s', 'temp_status', 'moist_status', 'ph_status', 'npk_status',
      'temp_c', 'moist_mv', 'moist_sd_mv', 'moist_pct', 'ph_po_mv', 'ph_sd_mv', 'ph',
      'raw_n', 'raw_p', 'raw_k', 'npk_baud', 'dry_mv', 'wet_mv', 'ph_401_mv',
      'ph_686_mv', 'ph_918_mv', 'slope_mv_per_ph'] : []
  const lines = [['run_id', 'source', 'field_id', 'cultivar', 'hectares', 'received_utc',
    'sequence', ...columns, ...boardColumns].join(',')]
  for (const [index, row] of run.samples.entries()) {
    const values = Array.from(keys, key => Object.hasOwn(row.readings, key) ? row.readings[key] : null)
    if (row.device) {
      const { n, up, temp, moist, ph, npk, cal } = row.device
      values.push(n, up, temp.st, moist.st, ph.st, npk.st,
        temp.c, moist.mv, moist.sd, moist.pct, ph.po, ph.sd, ph.ph, npk.n, npk.p, npk.k,
        npk.baud, cal.dry, cal.wet, cal.p401, cal.p686, cal.p918, cal.slope)
    }
    lines.push([run.id, run.source, '"' + field + '"', run.cultivar, run.farmSize,
      new Date(row.time).toISOString(), row.device ? index + 1 : row.seq, ...values].join(','))
  }
  return lines.join('\r\n') + '\r\n'
}

export function supabaseBackup(url, secret, send = fetch) {
  if (!url && !secret) return null
  if (!url || !secret || !url.startsWith('https://')) {
    throw new Error('Supabase backup needs an HTTPS URL and a server secret key.')
  }
  const endpoint = new URL('/rest/v1/agromind_tests?on_conflict=id', url)
  return async run => {
    const response = await send(endpoint, {
      method: 'POST',
      headers: {
        apikey: secret,
        'Content-Type': 'application/json',
        Prefer: 'resolution=merge-duplicates,return=minimal'
      },
      body: JSON.stringify({ id: run.id, name: run.name, saved_at: new Date(run.savedAt), result: run }),
      redirect: 'error', signal: AbortSignal.timeout(10_000)
    })
    if (!response.ok) throw new Error('Cloud backup failed.')
  }
}
