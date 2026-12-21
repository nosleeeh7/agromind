// Compile as C++17. Stdout is the offline demonstration fixture, stderr the test log.
#include <cassert>
#include <iostream>
#include "../firmware/agromind_assessment/field_json.h"
#include "../firmware/agromind_assessment/engine_tests.h"

static void logTest(const char *line){ std::cerr<<line<<"\n"; }
static field::Run run;
static field::Calibration cal;
static const std::string id="12345678-1111-4222-8333-123456789012";

static void advanceRun(uint32_t now) {
  assert(run.command(id,run.revision,"confirm",now));
  assert(!run.command(id,run.revision,"confirm",now));
  assert(!run.command(id,run.revision-1,"cancel",now));
  assert(!run.due(now+29999));
  assert(run.due(now+30000));
  field::Reading r;
  int delta=run.count%3-1;
  r.phMv=(run.count<3?2504:2768)+delta;
  r.temp=25;
  r.rawN=950+delta*10; r.rawP=7+delta; r.rawK=95+delta;
  r.moistMv=650+delta*10;
  run.capture(r,now+30000);
  run.capture(r,now+30001);
}
int main() {
  assert(runEngineTests(logTest)==0);
  cal.p401=2985; cal.p686=2540; cal.p918=2193;
  cal.dry=1500; cal.wet=500;
  cal.bufferC=25; cal.version="simulation";
  cal.c=150; cal.d=-.1; cal.sat=100;
  for(auto &v:cal.nutrients) v={0,1,true,true};
  assert(run.begin(id,cal,0));
  assert(!run.begin(id,cal,1));
  for(int i=0;i<6;i++) {
    advanceRun(i*60000);
    assert(run.count==i+1);
    assert(run.phase==(i==5?"complete":"ready"));
  }
  assert(run.result.overall==O_MODERATELY_SUITABLE);
  assert(approxEq(run.result.nbyiPct,70)&&approxEq(run.result.nbyiScaledTha,4.48));
  assert(approxEq(run.stats[3].sd,10)&&isnan(run.stats[0].cv));
  assert(isnan(run.rows[0].rawN)&&run.stats[2].mean==85);
  assert(!run.command(id,run.revision,"confirm",123));
  std::cout<<field::snapshot(run,400000)<<"\n";
  assert(run.command(id,run.revision,"finish",400000));
  cal.bufferC=NAN; cal.sat=NAN; cal.nutrients[0]={};
  assert(run.begin(id,cal,0xfffffff0));
  assert(run.command(id,1,"confirm",0xfffffff0));
  assert(!run.due(29983));
  run.capture({},29984);
  assert(run.phase=="retry"&&run.count==0);
  for(int i=0;i<3;i++) advanceRun(60000+i*60000);
  assert(run.command(id,run.revision,"confirm",250000));
  field::Reading bad; bad.phMv=2540; bad.moistMv=600;
  run.capture(bad,280000);
  assert(run.phase=="retry"&&run.count==3);
  bad.rawN=bad.rawP=bad.rawK=0;
  assert(run.command(id,run.revision,"confirm",300000));
  run.capture(bad,330000);
  assert(isnan(run.rows[3].temp)&&run.rows[3].n==0&&run.count==4);
  assert(field::warnings(run).find("raw probe")!=std::string::npos);
  assert(run.command(id,run.revision,"cancel",400000));
  assert(!run.active()&&!run.due(500000));
  // Every complete six-parameter combination from Table 6.
  for(int i=0;i<729;i++){
    int code=i,worst=0,level[6];
    for(int &x:level){ x=code%3; if(x>worst) worst=x; code/=3; }
    double ph[]={6,5.3,4},water[]={7,6.1,5},moist[]={80,75,50},idx[]={1,.7,.4};
    Measurements m={ph[level[0]],water[level[1]],moist[level[2]],1200*idx[level[3]],10*idx[level[4]],80*idx[level[5]]};
    assert(assess(m,MESTISO20_PROFILE).overall==O_SUITABLE+worst);
  }
  std::cerr<<"Passed all 729 combinations and field workflow checks.\n";
}
