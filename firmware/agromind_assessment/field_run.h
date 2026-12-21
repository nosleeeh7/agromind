#pragma once
// Portable firmware core. No network I/O or timers that block the web server.
#include <stdint.h>
#include <string>
#include "reference_profile.h"

namespace field {
using std::string;
constexpr uint32_t SETTLE_MS = 30000;
struct Correction {
  double a = 0, b = 1;
  bool fitted = false, reliable = false;
  double apply(double raw) const { return fitted ? fmax(0.0, a + b * raw) : raw; }
};
struct Calibration {
  double p401=NAN, p686=NAN, p918=NAN, dry=NAN, wet=NAN;
  // Optional measured buffer temperature, site-soil regression and saturation GMC.
  double bufferC=NAN, c=NAN, d=NAN, sat=NAN;
  Correction nutrients[3];
  const char* version="bench-1";
  bool soilModel() const { return isfinite(c) && isfinite(d) && isfinite(sat) && sat>0; }
  bool buffers() const { return p401>p686 && p686>p918 && p918>0; }
  bool moistureReady() const { return soilModel() || (dry-wet>=100 && wet>0); }
};
struct Reading {
  double phMv=NAN, temp=NAN, moistMv=NAN, rawN=NAN, rawP=NAN, rawK=NAN;
};
struct Row : Reading {
  double ph=NAN, moisture=NAN, gmc=NAN, n=NAN, p=NAN, k=NAN;
  uint32_t elapsedMs=0;
};
struct Summary {
  double mean, sd, cv;
};
inline Summary summarize(double a, double b, double c, bool ph) {
  double mean=(a+b+c)/3;
  double sd=sqrt(((a-mean)*(a-mean)+(b-mean)*(b-mean)+(c-mean)*(c-mean))/2);
  return {mean,sd,ph || mean==0 ? NAN : 100*sd/fabs(mean)};
}

struct Run {
  string id, phase="idle", issue;
  uint32_t revision=0, confirmed=0, started=0;
  int count=0;
  Calibration cal;
  Row rows[6];
  Assessment result{};
  Summary stats[6]{};
  bool active() const { return phase=="ready" || phase=="stabilizing" || phase=="retry"; }
  bool begin(const string &key, const Calibration &settings, uint32_t now) {
    if(phase!="idle" || key.empty()) return false;
    id=key; phase="ready"; revision=1; count=0; cal=settings; started=now; issue.clear();
    return true;
  }
  bool command(const string &key, uint32_t rev, const string &op, uint32_t now) {
    if(id.empty() || key!=id || rev!=revision) return false;
    if(op=="cancel" && active()) phase="cancelled";
    else if(op=="finish" && !active()) { phase="idle"; id.clear(); count=0; }
    else if(op=="confirm" && (phase=="ready" || phase=="retry")) {
      phase="stabilizing"; confirmed=now;
    } else return false;
    issue.clear(); revision++;
    return true;
  }
  uint32_t remaining(uint32_t now) const {
    uint32_t elapsed=now-confirmed;
    return phase=="stabilizing" && elapsed<SETTLE_MS ? SETTLE_MS-elapsed : 0;
  }
  bool due(uint32_t now) const { return phase=="stabilizing" && !remaining(now); }
  void retry(const char *why) { issue=why; phase="retry"; revision++; }
  void calculate() {
    stats[0]=summarize(rows[0].ph,rows[1].ph,rows[2].ph,true);
    auto mud=[&](double Row::*key,bool ph=false) {
      return summarize(rows[3].*key,rows[4].*key,rows[5].*key,ph);
    };
    stats[1]=mud(&Row::ph,true); stats[2]=mud(&Row::moisture);
    stats[3]=mud(&Row::n); stats[4]=mud(&Row::p); stats[5]=mud(&Row::k);
    Measurements m={stats[1].mean,stats[0].mean,stats[2].mean,
                    stats[3].mean,stats[4].mean,stats[5].mean};
    result=assess(m,MESTISO20_PROFILE);
  }
  void capture(Reading r, uint32_t now) {
    if(!due(now)) return;
    bool mud=count>=3;
    if(!cal.buffers() || !isfinite(r.phMv)) return retry("Check pH signal and all three buffers.");
    Row row;
    if(!isfinite(r.temp) || r.temp < -10 || r.temp > 60) r.temp=NAN;
    static_cast<Reading&>(row)=r;
    row.elapsedMs=now-started;
    // agromind_logic two-segment pH calibration with temperature correction.
    double slope=r.phMv>=cal.p686 ? (cal.p401-cal.p686)/(6.86-4.01)
                                   : (cal.p686-cal.p918)/(9.18-6.86);
    if(isfinite(r.temp) && isfinite(cal.bufferC)) slope*=(r.temp+273.15)/(cal.bufferC+273.15);
    row.ph=6.86+(cal.p686-r.phMv)/slope;
    if(!isfinite(row.ph)||row.ph<0||row.ph>14) return retry("pH out of range. Check the probe.");
    if(mud) {
      if(!isfinite(r.moistMv) || !cal.moistureReady()) return retry("Check moisture signal and calibration.");
      if(!isfinite(r.rawN)||!isfinite(r.rawP)||!isfinite(r.rawK)||r.rawN<0||r.rawP<0||r.rawK<0)
        return retry("No valid fresh NPK reading. Check the probe and retry.");
      if(cal.soilModel()) {
        row.gmc=cal.c+cal.d*r.moistMv;
        row.moisture=row.gmc/cal.sat*100;
        if(!isfinite(row.moisture)||row.moisture<0) return retry("Check the site moisture calibration.");
      } else row.moisture=fmax(0.,fmin(100.,100*(cal.dry-r.moistMv)/(cal.dry-cal.wet)));
      row.n=cal.nutrients[0].apply(r.rawN);
      row.p=cal.nutrients[1].apply(r.rawP);
      row.k=cal.nutrients[2].apply(r.rawK);
    } else {
      row.moistMv=row.rawN=row.rawP=row.rawK=NAN;
    }
    rows[count++]=row;
    if(count==6) { calculate(); phase="complete"; }
    else phase="ready";
    revision++;
  }
};
} // namespace field
