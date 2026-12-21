import pdf from './vendor/pdf-lib.min.cjs'
const fields=['waterPh','soilPh','moisture','n','p','k']
const names=['Water pH','Soil pH (mud)','Moisture (%)','Nitrogen','Phosphorus','Potassium']
function csvValue(v) {
  if (v==null) return ''
  if (typeof v==='number') return String(v)
  const safe=String(v).replace(/^(\s*[=+@-])/,"'$1")
  return '"'+safe.replaceAll('"','""')+'"'
}
export function fieldCsv(run) {
  const a=run.result
  const fixed={id:run.id,source:run.source,soilId:run.soilId,waterId:run.waterId,location:run.location,
    date:run.date,profile:run.profile,startedUtc:new Date(run.startedAt).toISOString(),endedUtc:new Date(run.endedAt).toISOString(),
    phase:run.phase,issue:run.issue,preliminary:a?.preliminary,overall:a?.overall,nbyiPct:a?.nbyiPct,scaledReferenceTha:a?.scaledTha,
    nonNutrientWarning:a?.nonNutrientWarning,warnings:a?.warnings.join(' | '),recommendations:a?.recommendations.join(' | '),
    calibration:JSON.stringify(run.calibration)}
  for (const key of fields) {
    const stats=a?.stats[key],nut=a?.nutrients[key]
    for(const prop of ['mean','sd','cv','rating']) fixed[key+'_'+prop]=stats?.[prop]
    if (['n','p','k'].includes(key)) for(const prop of ['ref','gap','index','band','meetsRef']) fixed[key+'_'+prop]=nut?.[prop]
  }
  const records=run.rows.map(r=>({...fixed,stage:r.stage,replicate:r.replicate,elapsedMs:r.elapsedMs,
    ph:r.ph,tempC:r.temp,phMv:r.phMv,moistureMv:r.moistMv,gmcPct:r.gmc,moisturePct:r.moisture,
    rawN:r.rawN,rawP:r.rawP,rawK:r.rawK,nMgKg:r.n,pMgKg:r.p,kMgKg:r.k}))
  return [Object.keys(records[0]).join(','),...records.map(r=>Object.values(r).map(csvValue).join(','))].join('\r\n')+'\r\n'
}

const {PDFDocument,StandardFonts,rgb}=pdf
const ink=rgb(.06,.17,.19),green=rgb(0,.4,.3),light=rgb(.93,.97,.96),white=rgb(1,1,1),amber=rgb(.57,.3,.04)
const fmt=(n,d=2)=>Number.isFinite(n)?n.toFixed(d):'—'
export async function fieldPdf(run) {
  const a=run.result, doc=await PDFDocument.create()
  const regular=await doc.embedFont(StandardFonts.Helvetica),bold=await doc.embedFont(StandardFonts.HelveticaBold)
  const glyphs=new Set(regular.getCharacterSet())
  doc.setTitle('AgroMind | '+run.soilId+' / '+run.waterId)
  let page
  const clean=s=>Array.from(String(s).replace(/\s+/g,' '),ch=>glyphs.has(ch.codePointAt(0))?ch:'?').join('')
  function label(x,y,s,size=10,font=regular,color=ink,width=523){
    const t=clean(s)
    const w=font.widthOfTextAtSize(t,size)
    page.drawText(t,{x,y:842-y,size:w>width?size*width/w:size,font,color})
  }
  const band=(top,height,color)=>page.drawRectangle({x:36,y:842-top-height,width:523,height,color})
  function section(n,title) {
    page=doc.addPage([595,842])
    label(36,42,'AgroMind    /    Mestiso 20',15,bold,green)
    const tag=run.source==='demo'?'DEMO   /   SIMULATED':a.preliminary?'LIVE   /   PRELIMINARY':'LIVE   /   FIELD'
    label(414,41,tag,11,bold,amber,145)
    band(54,2,green)
    label(36,87,title,22,bold)
    label(36,112,run.soilId+'    /    '+run.waterId+'    ·    '+run.date,11,bold,green)
    label(36,130,run.location)
    band(782,1,green)
    label(36,801,'RUN    '+run.id,9)
    label(475,801,'PAGE   '+n+'   /   2',9,bold)
  }
  function table(y,columns,head,rows) {
    band(y,25,ink)
    ;[head,...rows].forEach((items,i)=>{
      if (i%2) band(y+i*25,25,light)
      items.forEach((v,j)=>label(columns[j],y+i*25+16,v,i?9.5:9,i&&j?regular:bold,i?ink:white,(columns[j+1]??564)-columns[j]-5))
    })
  }
  section(1,'Soil and water assessment')
  band(150,66,light)
  label(46,170,'OVERALL CONDITION',9,bold)
  label(46,197,a.overall,16,bold,green,210)
  label(273,170,'NBYI',9,bold)
  label(273,197,fmt(a.nbyiPct,1)+'%',16,bold,green)
  label(377,170,'NBYI-SCALED REFERENCE YIELD',9,bold)
  label(377,197,fmt(a.scaledTha)+' t/ha',16,bold,green)
  label(36,237,'Study-defined lowland rice criteria. The scaled reference value is not a harvest prediction.',10)
  label(36,268,'Three replicates per parameter',13,bold)
  table(280,[45,155,216,283,351,408],['PARAMETER','MEAN','SD','CV (%)','UNIT','RATING'],fields.map((key,i)=>{
    const s=a.stats[key]
    return [names[i],fmt(s.mean),fmt(s.sd,3),fmt(s.cv,1),i<2?'pH':i===2?'%':'mg/kg',s.rating]
  }))
  label(36,487,'Nutrient comparison   /   mg/kg',13,bold)
  table(498,[45,148,222,302,363,422],['NUTRIENT','MEAN','REFERENCE','GAP','INDEX','MEETS REFERENCE'],fields.slice(3).map((key,i)=>{
    const n=a.nutrients[key]
    return [names[i+3],fmt(a.stats[key].mean),fmt(n.ref),fmt(n.gap),fmt(n.index,3),n.meetsRef?'Yes':'No']
  }))
  const warnings=[...(a.nonNutrientWarning?['A non-nutrient factor may be limiting. Review pH and moisture.']:[]),...a.warnings]
  label(36,627,'Measurement quality',13,bold)
  if (!warnings.length) warnings.push(run.source==='demo'?'Simulated training values only.':'No calibration warnings reported by the ESP32.')
  warnings.forEach((v,i)=>label(36,649+i*17,v,9.5,regular,amber))
  section(2,'Replicate log and recommendations')
  table(150,[45,113,155,208,272,340,410,480],['STAGE','REP','pH','°C','MOIST %','N','P','K'],run.rows.map(r=>
    [r.stage,r.replicate,...[r.ph,r.temp,r.moisture,r.n,r.p,r.k].map(v=>fmt(v))]))
  label(36,346,'N, P and K in mg/kg. A dash marks an unavailable or inapplicable value.')
  label(36,363,'Direct paddy mud pH. Compare with the laboratory 1:1 method when evaluating bias.')
  label(36,380,'Calibration   '+run.calibration.version+'    /    '+new Date(run.startedAt).toISOString()+'    /    Full raw data in CSV.')
  label(36,415,'Guidance from the decision engine',14,bold)
  label(36,436,'Any quantities are general information only. AgroMind does not compute application rates.',10,bold,amber)
  let y=463
  for (const [i,rec] of a.recommendations.entries()) {
    label(36,y,i+1,10,bold,green)
    let line=''
    for(const word of clean(rec).split(' ')){
      if(regular.widthOfTextAtSize(line+' '+word,10)>490){label(57,y,line); y+=14; line=''}
      line+=(line?' ':'')+word
    }
    label(57,y,line); y+=24
  }
  return doc.save()
}
