#pragma once
#include "field_run.h"
namespace field {
inline string quote(const string &s) {
  string out="\"";
  for(char c:s) {
    if(c=='"'||c=='\\') out+='\\';
    out+=((unsigned char)c<32?' ':c);
  }
  return out+'"';
}
inline string num(double value) {
  if(!isfinite(value)) return "null";
  char buf[36];
  snprintf(buf,sizeof(buf),"%.10g",value);
  return buf;
}
inline string boolean(bool b) { return b?"true":"false"; }
inline string warnings(const Run &run) {
  string out;
  auto add=[&](string msg){ if(!out.empty()) out+=','; out+=quote(msg); };
  const auto &c=run.cal;
  if(!isfinite(c.bufferC)) add("pH is uncompensated. Buffer temperature was not recorded.");
  for(int i=0;i<run.count;i++) if(!isfinite(run.rows[i].temp)) {
    add("Temperature unavailable for one or more replicates. Their pH is uncompensated."); break;
  }
  if(!c.soilModel()) add("Moisture uses dry/wet endpoints. Site saturation calibration is pending.");
  for(int i=0;i<3;i++) {
    string element=i==0?"N":(i==1?"P":"K");
    if(!c.nutrients[i].fitted) add(element+" uses raw probe values. Laboratory correction is pending.");
    else if(!c.nutrients[i].reliable) add(element+" correction is flagged as unreliable.");
  }
  return out;
}
inline void appendResult(string &out, const Run &run) {
  const Assessment &a=run.result;
  string warn=warnings(run);
  out+="{\"preliminary\":"+boolean(!warn.empty())+",\"warnings\":["+warn+"]";
  out+=",\"overall\":"+quote(overallLabel(a.overall))+",\"nbyiPct\":"+num(a.nbyiPct);
  out+=",\"scaledTha\":"+num(a.nbyiScaledTha)+",\"nonNutrientWarning\":"+boolean(a.nonNutrientWarning);
  out+=",\"recommendations\":[";
  for(int i=0;i<a.recCount;i++) { if(i) out+=','; out+=quote(a.recs[i]); }
  out+="],\"stats\":{";
  const char *keys[]={"waterPh","soilPh","moisture","n","p","k"};
  Rating ratings[]={a.waterPh,a.soilPh,a.moisture,a.n.rating,a.p.rating,a.k.rating};
  for(int i=0;i<6;i++) {
    const auto &s=run.stats[i];
    if(i) out+=',';
    out+=quote(keys[i])+":{\"mean\":"+num(s.mean)+",\"sd\":"+num(s.sd)+",\"cv\":"+num(s.cv);
    out+=",\"rating\":"+quote(ratingLabel(ratings[i]))+"}";
  }
  out+="},\"nutrients\":{";
  const NutrientResult *nut[]={&a.n,&a.p,&a.k};
  for(int i=0;i<3;i++) {
    auto &v=*nut[i];
    if(i) out+=',';
    out+=quote(keys[3+i])+":{\"ref\":"+num(v.ref)+",\"gap\":"+num(v.gap)+",\"index\":"+num(v.index);
    out+=",\"band\":"+quote(indexBandLabel(v.rating))+",\"meetsRef\":"+boolean(v.meetsRef)+"}";
  }
  out+="}}";
}
inline string snapshot(const Run &run,uint32_t now) {
  string out;
  out.reserve(run.phase=="complete"?7400:2600);
  out="{\"version\":1,\"profile\":\"mestiso20\",\"id\":"+quote(run.id)+",\"phase\":"+quote(run.phase);
  out+=",\"revision\":"+num(run.revision)+",\"remainingMs\":"+num(run.remaining(now));
  out+=",\"issue\":"+quote(run.issue)+",\"rows\":[";
  for(int i=0;i<run.count;i++) {
    const auto &r=run.rows[i];
    if(i) out+=',';
    out+="{\"stage\":"+quote(i<3?"water":"mud")+",\"replicate\":"+num(i%3+1);
    out+=",\"elapsedMs\":"+num(r.elapsedMs)+",\"ph\":"+num(r.ph)+",\"temp\":"+num(r.temp);
    out+=",\"phMv\":"+num(r.phMv)+",\"moistMv\":"+num(r.moistMv);
    out+=",\"n\":"+num(r.n)+",\"p\":"+num(r.p)+",\"k\":"+num(r.k);
    out+=",\"rawN\":"+num(r.rawN)+",\"rawP\":"+num(r.rawP)+",\"rawK\":"+num(r.rawK);
    out+=",\"moisture\":"+num(r.moisture)+",\"gmc\":"+num(r.gmc)+"}";
  }
  const auto &c=run.cal;
  out+="],\"calibration\":{\"version\":"+quote(c.version)+",\"bufferC\":"+num(c.bufferC);
  out+=",\"p401\":"+num(c.p401)+",\"p686\":"+num(c.p686)+",\"p918\":"+num(c.p918);
  out+=",\"dry\":"+num(c.dry)+",\"wet\":"+num(c.wet)+",\"c\":"+num(c.c)+",\"d\":"+num(c.d)+",\"sat\":"+num(c.sat);
  out+=",\"corrections\":[";
  for(int i=0;i<3;i++){
    const auto &v=c.nutrients[i];
    if(i) out+=',';
    out+="{\"a\":"+num(v.a)+",\"b\":"+num(v.b)+",\"fitted\":"+boolean(v.fitted)+",\"reliable\":"+boolean(v.reliable)+"}";
  }
  out+="]},\"result\":";
  if(run.phase=="complete") appendResult(out,run); else out+="null";
  out+="}";
  return out;
}
} // namespace field
