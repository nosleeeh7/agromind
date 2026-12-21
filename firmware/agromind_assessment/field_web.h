#pragma once
#include "field_json.h"
#include "site_calibration.h"

field::Run fieldRun;
bool beforeFieldPaused = false;
field::Calibration currentCalibration() {
  field::Calibration c;
  c.p401=cal401; c.p686=cal686; c.p918=cal918;
  c.bufferC=prefs.getFloat("bufferC",NAN);
  c.dry=calDry; c.wet=calWet;
  applySiteCalibration(c);
  return c;
}
void fieldStatus() {
  if(fieldRun.phase=="idle") fieldRun.cal=currentCalibration();
  std::string data=field::snapshot(fieldRun,millis());
  server.sendHeader("Cache-Control","no-store");
  server.send(200,"application/json",data.c_str());
}
bool validRunId(const String &id) {
  if(id.length()!=36) return false;
  for(int i=0;i<36;i++) {
    if(i==8||i==13||i==18||i==23) { if(id[i]!='-') return false; }
    else if(!isHexadecimalDigit(id[i])) return false;
  }
  return true;
}
void fieldCommand() {
  String id=server.arg("id"), op=server.arg("op"), rev=server.arg("rev");
  bool ok=false;
  if(validRunId(id)) {
    if(op=="start" && rev=="0" && fieldRun.phase=="idle") {
      auto c=currentCalibration();
      if(!c.buffers() || !c.moistureReady()) {
        server.send(409,"text/plain","Calibrate pH and moisture before starting."); return;
      }
      ok=fieldRun.begin(id.c_str(),c,millis());
      if(ok){ beforeFieldPaused=paused; paused=false; }
    } else if(rev==String(fieldRun.revision)) {
      ok=fieldRun.command(id.c_str(),fieldRun.revision,op.c_str(),millis());
      if(ok && op=="cancel") paused=beforeFieldPaused;
    }
  }
  if(!ok){ server.send(409,"text/plain","Run or step changed."); return; }
  fieldStatus();
}
// Capture one new measurement after the entire wait. The live preview is never a replicate.
void fieldTick() {
  if(!fieldRun.due(millis())) return;
  field::Reading r;
  readTemp(); readPH();
  if(tSt==ST_OK) r.temp=tempC;
  if(pSt==ST_OK) r.phMv=poMv;
  if(fieldRun.count>=3) {
    readMoisture(); readNPK();
    if(mSt==ST_OK) r.moistMv=mMv;
    if(nSt==ST_OK) { r.rawN=nN; r.rawP=nP; r.rawK=nK; }
  }
  fieldRun.capture(r,millis());
  if(!fieldRun.active()) paused=beforeFieldPaused;
}
bool fieldLocked() {
  if(!fieldRun.active()) return false;
  server.send(409,"text/plain","Finish or cancel the assessment first.");
  return true;
}
