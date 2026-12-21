// Field reports use the accepted values and ratings from the assessment API.
// The raw probe preview is deliberately separate from this view.
export const metadata = run =>
  run.location+' · '+run.date+' · Water '+run.waterId+' · Soil '+run.soilId

function node(tag, value, classes = '') {
  const el = document.createElement(tag)
  if (value != null) el.textContent = value
  if (classes) el.className = classes
  return el
}
const number = (value,places = 2,unit = '') =>
  Number.isFinite(value) ? value.toFixed(places)+unit : '—'

export function downloads(container,run) {
  if (!run.rows.length) return
  const formats = run.phase === 'complete' ? ['pdf','csv'] : ['csv']
  for (const format of formats) {
    const link = node('a',format === 'pdf' ? 'Download PDF' : 'Export CSV')
    link.href = '/api/assessments/'+encodeURIComponent(run.id)+'.'+format
    link.download = ''
    container.append(link)
  }
}

function table(name,columns,values) {
  const panel = node('article',null,'panel report-table')
  const viewport = node('div')
  viewport.tabIndex = 0
  viewport.setAttribute('role','region')
  viewport.setAttribute('aria-label',name)
  const grid = node('table')
  const head = grid.createTHead().insertRow()
  for (const column of columns) {
    const cell = node('th',column)
    cell.scope = 'col'
    head.append(cell)
  }
  const body = grid.createTBody()
  for (const valuesRow of values) {
    const row = body.insertRow()
    const name = node('th',valuesRow[0])
    name.scope = 'row'
    row.append(name)
    for (const value of valuesRow.slice(1)) row.append(node('td',value ?? '—'))
  }
  viewport.append(grid)
  panel.append(node('h3',name),viewport)
  return panel
}

function list(title,lines,warning = false) {
  const panel = node('article',null,'panel report-notes'+(warning ? ' attention' : ''))
  const items = node('ul')
  for (const line of new Set(lines)) if (line) items.append(node('li',line))
  panel.append(node('h3',title),items)
  return panel
}

const nutrientNames = { n:'Nitrogen',p:'Phosphorus',k:'Potassium' }
const metricNames = {
  waterPh:'Water pH',soilPh:'Soil pH',moisture:'Moisture (%)',
  n:'N (mg/kg)',p:'P (mg/kg)',k:'K (mg/kg)'
}

function overview(result) {
  const panel = node('article',null,'panel report-overview')
  const items = [
    ['Overall suitability',result.overall || '—'],
    ['NBYI',number(result.nbyiPct,1,'%')],
    ['NBYI-scaled reference',number(result.scaledTha,2,' t/ha')]
  ]
  for (const [title,value] of items) {
    const block = node('div')
    block.append(node('h3',title),node('strong',value))
    panel.append(block)
  }
  panel.append(node('p','Use the NBYI-scaled reference for comparison only. It cannot predict harvest yield.'))
  return panel
}

export function fieldReport(container,run) {
  const result = run.result
  const warnings = [...(result?.warnings || [])]
  const uncompensated = run.rows.filter(row => !Number.isFinite(row.temp))
  if (uncompensated.length) {
    const labels = uncompensated.map(row => (row.stage === 'water' ? 'Water' : 'Mud')+' '+row.replicate)
    warnings.push(labels.join(', ')+' · Temperature missing. pH is uncompensated.')
  }
  if (result?.nonNutrientWarning) warnings.push('Non-nutrient factors may limit suitability. Review pH and moisture alongside the nutrient indices.')
  const heading = node('div',null,'heading')
  heading.append(node('h2',result ? 'Assessment results' : 'Accepted replicates'))
  if (result?.preliminary) heading.append(node('strong','Preliminary · Check corrections','badge amber'))
  else if (run.source === 'demo') heading.append(node('span','Simulated values','badge amber'))
  container.append(heading)
  if (warnings.length || result?.preliminary) {
    container.append(list(result?.preliminary ? 'Preliminary results' : 'Measurement warnings',
      warnings.length ? warnings : ['Verify calibration and corrections before interpreting these results.'],true))
  }
  if (result) container.append(overview(result))
  container.append(table('Replicate values', ['Sample','pH','Temp. °C','Moisture %','GMC % w/w','N mg/kg','P mg/kg','K mg/kg'],
    run.rows.map(row => [
      (row.stage === 'water' ? 'Water ' : 'Mud ')+row.replicate,
      number(row.ph),number(row.temp),number(row.moisture),number(row.gmc),
      number(row.n),number(row.p),number(row.k)
    ])))
  if (!result) return
  container.append(table('Replicate statistics',['Measurement','Mean','SD','CV (%)','Rating'],
    Object.entries(metricNames).map(([key,name]) => {
      const metric = result.stats[key]
      return [name,number(metric?.mean),number(metric?.sd),number(metric?.cv),metric?.rating]
    })))
  container.append(table('Nutrient references',['Nutrient','Reference mg/kg','Gap mg/kg','Index','Index %','Band','Reference met'],
    Object.entries(nutrientNames).map(([key,name]) => {
      const value = result.nutrients[key]
      const pct = Number.isFinite(value?.index) ? number(value.index*100,1,'%') : '—'
      const met = typeof value?.meetsRef !== 'boolean' ? '—' : value.meetsRef ? 'Meets or exceeds' : 'Below'
      return [name,number(value?.ref),number(value?.gap),number(value?.index,3),pct,value?.band,met]
    })))
  if (result.recommendations?.length) container.append(list('Recommendations',result.recommendations))
}
