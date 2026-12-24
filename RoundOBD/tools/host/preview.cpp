#include <assert.h>
#include <vector>
#include "hw_sys.h"
#include "diagnostic_log.h"
#include "ble_obd.h"
#include "aa_gfx.h"
#include "ui_swipe.h"
#include "sun_times.h"
#include "continuous_clock.h"
#include "touch_report.h"
#include "pin_config.h"
uint32_t hostMs = 10000;
SysConfig gCfg = {};
HwStatus gHw = {};
ObdData gObd = {};
BleScanItem gBleList[MAX_BLE_SCAN] = {};
int gBleCount = 0;
BreadcrumbPt gCrumbs[MAX_CRUMBS] = {};
int gCrumbCount = 0;
double gOriginLat = 0, gOriginLon = 0;
bool gOriginSet = false;
std::vector<SfxId> sounds;
void audioPlay(SfxId id) { sounds.push_back(id); }
void audioStop() { sounds.clear(); }
void audioApplyVolume() {}
int saves = 0;
int hostClockHour = 10, hostClockMinute = 8, hostClockDay = 20, hostClockSecond=39, hostClockMs=0;
void cfgSave() { ++saves; }
void hwGetLocalTime(int &y, int &m, int &d, int &wd, int &h, int &n, int &s, int *ms) {
  y=2026; m=12; d=hostClockDay; wd=0; h=hostClockHour; n=hostClockMinute; s=hostClockSecond;
  if (ms) *ms=hostClockMs;
}
void hwDropWaypoint(const char *) {}
void hwResetPeakG() { gHw.peakG=0; }
void hwAdjustClockMinutes(int) {}
void hwRestart() {}
void hwPowerOff() {}
uint8_t hwBrightnessValue() { return 255; }
bool hwPwrShortPressed(bool) { return false; }
bool hostI2cAvailable = false;
int hostTouchCount = 0;
int hostTouchX = 200, hostTouchY = 200;
bool i2cLock(uint32_t) { return hostI2cAvailable; }
void i2cUnlock() {}
void bleObdRequestClearDtc() {}
void bleObdStartScan() {}
void bleObdConnectIndex(int) {}
void bleObdDisconnect() {}
struct FakeWire { void beginTransmission(int) {} int endTransmission() { return 0; } } Wire;
struct FakeTouch {
  bool readValid=true;
  void setSwapXY(bool) {} void setMirrorXY(bool,bool) {}
  int getPoint(int16_t *x, int16_t *y, int) { x[0]=hostTouchX; y[0]=hostTouchY; return hostTouchCount; }
} sTouch;
bool sTouchIrq=false;
RoundDisplay panel;
RoundDisplay *sPanel=&panel;
AaCanvas cv;
SwipeFrames swipe;
#include "ui_generated.inc"

static void save(const char *directory, const char *name) {
  char path[1024]; snprintf(path,sizeof(path),"%s/%s.ppm", directory,name);
  FILE *f=fopen(path,"wb"); assert(f);
  fprintf(f,"P6\n466 466\n255\n");
  for (int i=0;i<466*466;++i) {
    uint16_t c=AaCanvas::bswap(cv.fb[i]);
    uint8_t px[]={uint8_t(((c>>11)&31)*255/31),uint8_t(((c>>5)&63)*255/63),uint8_t((c&31)*255/31)};
    fwrite(px,1,3,f);
  }
  fclose(f);
}
#include "layout_audit.h"

int main(int argc, char **argv) {
  if (argc==2 && !strcmp(argv[1],"--layout")) return LayoutAudit().run();
  assert(argc==2 && cv.begin());
  gCfg.demoMode=true; gCfg.volume=2; gCfg.rpmScaleIdx=1; gCfg.tzOffset=8;
  gApp.speedKmh=88; gApp.rpm=gApp.displayRpm=4200; gApp.gear=3;
  gHw.latG=0.2f; gHw.longG=0.35f; gHw.peakG=0.6f;
  for (int mode=0;mode<2;++mode) {
    gCfg.appMode=mode;
    auto list=mode?kHikeScreens:kCarScreens; int count=mode?kHikeScreenCount:kCarScreenCount;
    for (int i=0;i<count;++i) {
      gApp.screen=list[i]; gApp.dragPhase=DRAG_WARN;
      int faces=list[i]==SCR_CLOCK?3:1;
      for (int face=0;face<faces;++face) {
        gCfg.carClockFace=gCfg.hikeClockFace=face;
        drawCurrentScreen(activeTheme(),hostMs);
        char name[48]; snprintf(name,sizeof(name),"%s_%02d_%d", mode?"hike":"car",i,face);
        save(argv[1],name);
      }
    }
  }
  gCfg.appMode=1; setSos(true,hostMs); updateSos(hostMs);
  drawCurrentScreen(activeTheme(),hostMs); save(argv[1],"sos_active");
  assert(cv.fb[130*466+80] == AaCanvas::bswap(rgb(246,249,250)));
  updateSos(hostMs+kSosUnitMs);
  drawCurrentScreen(activeTheme(),hostMs+kSosUnitMs); save(argv[1],"sos_gap");
  assert(cv.fb[130*466+80] == AaCanvas::bswap(rgb(39,55,65)));
  setSos(false,hostMs+kSosUnitMs);
  gCfg.hikeTheme=1; gApp.screen=SCR_HIKE_NAV;
  drawCurrentScreen(activeTheme(),hostMs); save(argv[1],"hike_night");
  gCfg.appMode=0;
  gApp.screen=SCR_DRAG;
  for (int phase=1;phase<=5;++phase) {
    gApp.dragPhase=(DragPhase)phase; gApp.stageStep=4;
    gApp.split60=3.2f; gApp.split100=6.8f; gApp.split120=9.1f; gApp.dragTime=4.62f;
    drawCurrentScreen(activeTheme(),hostMs);
    char name[32]; snprintf(name,sizeof(name),"drag_%d",phase); save(argv[1],name);
  }
  for (int mode=0;mode<2;++mode) {
    gCfg.appMode=mode; gApp.screen=SCR_SETUP; gApp.setupSub=SUB_NONE;
    SetItemId rows[32]; int count=getActiveSetupList(rows);
    for (int i=0;i<count;++i) {
      if (rows[i]!=SET_POWER_INFO) continue;
      gApp.setupScroll=i*SETUP_ROW_H;
      drawCurrentScreen(activeTheme(),hostMs);
      save(argv[1],mode?"setup_hike_info":"setup_car_info");
    }
  }
  {
    auto app=gApp;auto cfg=gCfg;auto obd=gObd;
    gCfg.appMode=1;gCfg.hikeTheme=0;gApp.screen=SCR_HIKE_NAV;
    gApp.hikeScaleIdx=3;gApp.hikeHeading=0;
    drawCurrentScreen(activeTheme(),hostMs);save(argv[1],"map_scale");
    gApp.bootDown=true;gApp.bootDownMs=hostMs-5500;
    drawCurrentScreen(activeTheme(),hostMs);save(argv[1],"hold_sos");
    gApp.bootDownMs=hostMs-2300;
    drawCurrentScreen(activeTheme(),hostMs);save(argv[1],"hold_return");
    gCfg.appMode=0;gApp.bootDown=false;gApp.screen=SCR_DIGITAL;
    gObd.connected=true;gObd.rpmMs=gObd.speedMs=hostMs;gObd.rowUpdatedMs[0]=hostMs;
    gObd.dtcCount=1;strcpy(gObd.dtcCode,"P0043");
    drawCurrentScreen(activeTheme(),hostMs);save(argv[1],"obd_alert");
    gApp.screen=SCR_SETUP;gApp.setupSub=SUB_BLE;
    auto first=gBleList[0];int count=gBleCount;
    strcpy(gObd.statusText,"已连 IOS-VLINK");strcpy(gBleList[0].name,"iCar OBD Adapter Long Name");
    gBleList[0].rssi=-65;gBleCount=1;
    drawCurrentScreen(activeTheme(),hostMs);save(argv[1],"ble_long_name");
    gBleCount=count;gBleList[0]=first;gObd=obd;gApp=app;gCfg=cfg;
  }
  gApp=AppState{};

  // Cache hits, theme/scale changes and calendar changes must match uncached drawing.
  SysConfig savedConfig=gCfg;
  AppState savedApp=gApp;
  std::vector<uint16_t> reference(466 * 466);
  AaCanvas referenceCanvas;assert(referenceCanvas.begin());referenceCanvas.retainedEnabled=false;
  for (ScreenId screen : {SCR_CLOCK,SCR_DIGITAL,SCR_ANALOG})
   for (int mode=0; mode<2; ++mode) for (int skin=0; skin<3; ++skin)
    for (int scale=0; scale<3; ++scale) for (int face=0; face<3; ++face)
     for (int warning=0; warning<5; ++warning) {
      gCfg.appMode=mode; gCfg.carSkin=skin; gCfg.hikeTheme=skin%2; gCfg.rpmScaleIdx=scale;
      gCfg.carClockFace=gCfg.hikeClockFace=face;
      gCfg.shiftWarnIdx=warning;
      for (int calendar=0; calendar<(screen==SCR_CLOCK?3:1); ++calendar) {
        gApp.screen=screen; hostClockMinute=(face+scale+calendar)%60; hostClockDay=20+scale+calendar/2;
        std::swap(cv,referenceCanvas);drawCurrentScreen(activeTheme(),hostMs);
        memcpy(reference.data(),cv.fb,reference.size()*2);std::swap(cv,referenceCanvas);
        for (int repeat=0; repeat<2; ++repeat) {
          drawCurrentScreen(activeTheme(),hostMs);
          assert(!memcmp(reference.data(),cv.fb,reference.size()*2));
          if(repeat==1) assert(cv.repaintPixels==0);
        }
      }
    }
  hostClockMinute=8; hostClockDay=20;
  gCfg=savedConfig; gApp=savedApp;

  // Reconstruct moving, translucent scenes and panel RAM against full immediate drawing.
  uint32_t savedMs=hostMs;
  for(int mode=0;mode<2;++mode) for(ScreenId screen:{SCR_DIGITAL,SCR_ANALOG,SCR_RPM,SCR_CLOCK,SCR_SETUP,SCR_HIKE_ALT}) {
    gCfg.appMode=mode;gApp.screen=screen;
    for(int frame=0;frame<90;++frame) {
      hostMs=savedMs+frame*17;
      gCfg.carSkin=frame/30;gCfg.hikeTheme=(frame/30)%2;
      gCfg.carClockFace=gCfg.hikeClockFace=frame/30;
      gApp.displayRpm=(frame*139)%7000;gApp.speedKmh=(frame*7)%160;gApp.gear=1+frame/15;
      gApp.setupScroll=frame*2.7f;gApp.demoHikeProg=frame*0.1f;
      hostClockSecond=(39+frame/60)%60;hostClockMs=(frame*17)%1000;
      std::swap(cv,referenceCanvas);drawCurrentScreen(activeTheme(),hostMs);
      memcpy(reference.data(),cv.fb,reference.size()*2);std::swap(cv,referenceCanvas);
      drawCurrentScreen(activeTheme(),hostMs);
      if(memcmp(reference.data(),cv.fb,reference.size()*2)) {
        fprintf(stderr,"Scene mismatch mode=%d page=%d frame=%d\n",mode,screen,frame);abort();
      }
      cv.flush(&panel,0,false);
      assert(!memcmp(panel.pixels,cv.fb,reference.size()*2));
    }
  }
  hostMs=savedMs;hostClockSecond=39;hostClockMs=0;gCfg=savedConfig;gApp=savedApp;

  // Reconstruct panel RAM through partial writes, including rotation and the short last band.
  for (int rot=0; rot<4; ++rot) for (bool mirror : {false,true}) {
    for (int y=0; y<466; ++y) for (int x=0; x<466; ++x) cv.fb[y*466+x]=(x*53+y*97)&65535;
    cv.invalidatePanel(); cv.flush(&panel,rot,mirror); assert(cv.transferredPixels==466*466);
    unsigned calls=panel.calls; cv.flush(&panel,rot,mirror);
    assert(panel.calls==calls && cv.transferredPixels==0);
    for (int row : {0,15,16,233,465}) {
      cv.fb[row*466+123]^=0xffff; cv.markDirty({123,(int16_t)row,123,(int16_t)row}); cv.flush(&panel,rot,mirror);
      assert(cv.transferredPixels>0 && cv.transferredPixels<=16*16);
      for (int y=0; y<466; ++y) for (int x=0; x<466; ++x) {
        int mx=mirror?465-x:x;
        int dx=rot==1?465-y:rot==3?y:mx;
        int dy=rot==1?mx:rot==3?465-mx:y;
        assert(panel.pixels[dy*466+dx]==cv.fb[y*466+x]);
      }
    }
  }

  // Sample freshness, live acceleration and split interpolation must use telemetry timestamps.
  gCfg.demoMode=false; gObd.connected=true; gObd.rpmMs=gObd.speedMs=hostMs;
  {
    char label[32],value[32];uint16_t color,dot;bool hasDot;
    const Theme &theme=activeTheme();
    gObd.dtcCount=1;strcpy(gObd.dtcCode,"P0043");gObd.rowUpdatedMs[0]=0;
    getObdRowInfo(0,theme,label,value,color,hasDot,dot);
    assert(!strcmp(value,"--") && !obdDtcLive());
    gObd.rowUpdatedMs[0]=hostMs;
    getObdRowInfo(0,theme,label,value,color,hasDot,dot);
    assert(!strcmp(label,"故障 P0043") && obdDtcLive());
    gObd.dtcCount=0;
    getObdRowInfo(0,theme,label,value,color,hasDot,dot);
    assert(!strcmp(value,"无故障"));
    gObd.rowUpdatedMs[0]=0;
  }
  assert(obdLive()); hostMs+=2001; assert(!obdLive());
  hostMs=10000; gObd.rpmMs=gObd.speedMs=hostMs; gApp.dragPhase=DRAG_ARMED;
  gObd.speedKmh=0; stepLiveDrag(0.02f,hostMs); assert(gApp.dragPhase==DRAG_ARMED);
  hostMs=10200; gObd.speedMs=gObd.rpmMs=hostMs; gObd.speedKmh=2;
  stepLiveDrag(0.02f,hostMs); assert(gApp.dragPhase==DRAG_RUN);
  hostMs=11000; gObd.speedMs=gObd.rpmMs=hostMs; gObd.speedKmh=58; stepLiveDrag(0.02f,hostMs);
  hostMs=11200; gObd.speedMs=gObd.rpmMs=hostMs; gObd.speedKmh=62; stepLiveDrag(0.02f,hostMs);
  assert(fabsf(gApp.split60-0.9f)<0.001f);
  hostMs=12000; gObd.speedMs=gObd.rpmMs=hostMs; gObd.speedKmh=100; stepLiveDrag(0.02f,hostMs);
  hostMs=13000; gObd.speedMs=gObd.rpmMs=hostMs; gObd.speedKmh=120; stepLiveDrag(0.02f,hostMs);
  assert(gApp.dragPhase==DRAG_DONE && gCfg.pb100>0);

  // A cycle starts with a dot, keeps the exact Morse timing through wrap, and plays each tone once.
  uint32_t sosStart=UINT32_MAX-100;
  setSos(true,sosStart);
  const int edges[]={0,1,2,3,4,5,6,9,10,13,14,17,18,19,20,21,22,23,30};
  for (int i=0;i<kSosSteps;++i) {
    uint32_t start=sosStart+edges[i]*220, end=sosStart+edges[i+1]*220;
    updateSos(start);
    assert(gApp.sosStepIdx==i && sounds.size()==(size_t)(i/2+1));
    if (!(i & 1)) assert(sounds.back()==(i>=6 && i<=10 ? SFX_SOS_DASH : SFX_SOS_DOT));
    updateSos(end-1);
    assert(gApp.sosStepIdx==i && sounds.size()==(size_t)(i/2+1));
  }
  updateSos(sosStart+kSosCycleMs);
  assert(gApp.sosStepIdx==0 && sounds.size()==10 && sounds.back()==SFX_SOS_DOT);
  setSos(false,hostMs); assert(!gApp.sosActive && sounds.size()==1 && sounds.back()==SFX_BACK);

  // Live navigation must use breadcrumbs and never fall back to the scenic demonstration.
  gCfg.appMode=1; gHw.gpsFix=false; gCrumbCount=0; assert(!hikeDemo());
  auto nofix=getHikeSample(); assert(nofix.alt==0 && strcmp(nofix.nextName,"等待定位")==0);
  SetItemId items[32]; assert(getActiveSetupList(items)<=32);
  gCfg.appMode=0; assert(getActiveSetupList(items)<=32);
  int savedCount=saves; size_t soundCount=sounds.size();
  for (auto id : {SET_POWER_INFO,SET_GPS_INFO,SET_DATA_INFO,SET_ABOUT}) {
    assert(setupReadOnly(id)); triggerSetupAction(id);
  }
  assert(saves==savedCount && sounds.size()==soundCount);

  // Sweep time must advance across uptime-second, UTC-second and minute boundaries.
  for (uint64_t phase : {0ULL,123ULL,999ULL}) {
    ContinuousClock clock; clock.setUtcSeconds(1797759659,phase);
    uint64_t previous=clock.nowMs(phase);
    for (uint64_t elapsed=1;elapsed<=62000;++elapsed) {
      uint64_t now=clock.nowMs(phase+elapsed);
      assert(now==previous+1);
      previous=now;
    }
  }
  ContinuousClock longClock; longClock.setUtcSeconds(1797759659,0xfffffff0ULL);
  assert(longClock.nowMs(0x100000020ULL)-longClock.nowMs(0xfffffff0ULL)==48);

  // A busy sensor bus is not a finger release; waking must consume only the wake gesture.
  gHw.touchOk=true; gApp.screen=SCR_CLOCK; hostTouchCount=1; hostI2cAvailable=true; sTouchIrq=true;
  pollTouch(hostMs); assert(gApp.touchDown);
  hostI2cAvailable=false; pollTouch(hostMs); assert(gApp.touchDown);
  hostI2cAvailable=true;sTouch.readValid=false;hostTouchCount=0;
  sTouchIrq=true;
  pollTouch(hostMs);assert(gApp.touchDown);sTouch.readValid=true;
  hostI2cAvailable=true; hostTouchCount=0; sTouchIrq=true;pollTouch(hostMs); assert(!gApp.touchDown);
  hostTouchCount=1;sTouchTrace=true;pollTouch(hostMs);assert(!gApp.touchDown);sTouchTrace=false;
  int face=gCfg.carClockFace; gApp.screenOff=true; hostTouchCount=1; sTouchIrq=true;
  pollTouch(hostMs); assert(!gApp.screenOff && gApp.wakeTouch);
  hostTouchCount=0;sTouchIrq=true; pollTouch(hostMs); assert(!gApp.wakeTouch && gCfg.carClockFace==face);
  gHw.touchOk=false;

  // A committed reset owns the contact, including movement after zeroing and the final release.
  auto beforeHoldApp=gApp;auto beforeHoldCfg=gCfg;auto beforeHoldSounds=sounds;auto beforeHoldObd=gObd;
  uint32_t beforeHoldMs=hostMs;
  auto finger=[&](bool down,int x,uint32_t elapsed) {
    hostMs=beforeHoldMs+elapsed;hostTouchCount=down;hostTouchX=x;hostTouchY=210;
    sTouchIrq=true;pollTouch(hostMs);
  };
  gHw.touchOk=true;hostI2cAvailable=true;gCfg.appMode=0;gCfg.hudMirror=false;
  gApp=AppState{};gApp.screen=SCR_CHRONO;gApp.swAccumMs=5000;
  finger(true,230,0);stepChronoHold(beforeHoldMs+180);
  finger(true,430,220);assert(gApp.swHoldLocked && gApp.swHoldActive && !swipe.active);
  stepChronoHold(beforeHoldMs+740);assert(!gApp.swRunning && !gApp.swAccumMs && gApp.swDidLongReset);
  finger(true,30,800);assert(gApp.swHoldLocked && !swipe.active);
  finger(false,30,840);assert(gApp.screen==SCR_CHRONO && !gApp.swRunning && !gApp.swAccumMs);
  gApp.swAccumMs=5000;
  finger(true,230,1000);finger(true,430,1250);finger(false,430,1300);
  assert(gApp.swAccumMs==5000 && !gApp.swRunning && gApp.screen==SCR_CHRONO);
  finger(true,230,1500);finger(false,230,1550);assert(gApp.swRunning);
  gApp.swRunning=false;gApp.swAccumMs=0;
  finger(true,230,2000);stepChronoHold(beforeHoldMs+2740);finger(false,230,2800);
  assert(!gApp.swRunning && !gApp.swAccumMs);
  finger(true,340,3000);finger(true,100,3050);assert(swipe.active && !gApp.swHoldActive);
  finger(false,100,3100);assert(gApp.screen==SCR_CHRONO && swipe.settling);
  advanceSwipe(beforeHoldMs+3320);assert(gApp.screen!=SCR_CHRONO && !swipe.active);
  swipe.active=swipe.settling=false;
  gApp=AppState{};gApp.screen=SCR_CHRONO;gApp.swAccumMs=12000;gApp.swRunning=true;
  gApp.swStartMs=beforeHoldMs;gCfg.carSkin=0;
  drawCurrentScreen(activeTheme(),beforeHoldMs+900);save(argv[1],"chrono_running");
  unsigned redColon=0;
  for(int y=176;y<228;++y) for(int x=224;x<242;++x) {
    uint16_t pixel=AaCanvas::bswap(cv.fb[y*466+x]);
    if((pixel>>11)>20 && ((pixel>>5)&63)<20) ++redColon;
  }
  assert(redColon>20);
  gApp.touchDown=gApp.swHoldActive=true;gApp.swHoldStart=beforeHoldMs;
  drawCurrentScreen(activeTheme(),beforeHoldMs+900);
  assert(gApp.swRunning && gApp.swAccumMs==12000 && !gApp.swDidLongReset);
  drawCurrentScreen(activeTheme(),beforeHoldMs+460);save(argv[1],"chrono_reset_hold");
  gApp.screen=SCR_ANALOG;gApp.speedKmh=132;gCfg.demoMode=true;gCfg.speedWarnIdx=0;
  gObd.connected=false;
  drawCurrentScreen(activeTheme(),beforeHoldMs);save(argv[1],"analog_overspeed");
  unsigned redSpeed=0;
  for(int y=280;y<345;++y) for(int x=140;x<326;++x) {
    uint16_t pixel=AaCanvas::bswap(cv.fb[y*466+x]);
    if((pixel>>11)>20 && ((pixel>>5)&63)<20) ++redSpeed;
  }
  assert(redSpeed>100);
  gApp=beforeHoldApp;gCfg=beforeHoldCfg;sounds=beforeHoldSounds;gObd=beforeHoldObd;hostMs=beforeHoldMs;
  gHw.touchOk=false;hostTouchCount=0;hostTouchX=hostTouchY=200;

  gCfg.appMode=1;gCfg.demoMode=true;gApp.screen=SCR_HIKE_ALT;
  auto boot=[&](int level,uint32_t elapsed) {
    hostMs=beforeHoldMs+elapsed;hostBootLevel=level;pollButtons(hostMs,true);
  };
  boot(LOW,0);boot(HIGH,4000);
  assert(gApp.screen==SCR_HIKE_ALT && !gApp.sosActive);
  boot(LOW,5000);boot(LOW,10000);
  assert(gApp.screen==SCR_HIKE_ALT && !gApp.sosActive);
  boot(HIGH,11000);assert(gApp.screen==SCR_HIKE_NAV);
  gApp.screen=SCR_HIKE_ALT;
  boot(LOW,12000);boot(LOW,17100);boot(LOW,22000);
  assert(gApp.screen==SCR_HIKE_SOS && gApp.sosActive);
  boot(LOW,24600);assert(gApp.sosActive);
  boot(HIGH,25000);boot(LOW,26000);boot(LOW,28100);boot(HIGH,28200);
  assert(!gApp.sosActive);
  gApp=beforeHoldApp;gCfg=beforeHoldCfg;sounds=beforeHoldSounds;hostMs=beforeHoldMs;

  auto gestureApp=gApp;
  auto gestureCfg=gCfg;
  // Compare the streamed list and scrollbar against the normal renderer.
  for(int mode=0;mode<2;++mode) {
    gCfg.appMode=mode;
    gApp.screen=SCR_SETUP;
    gApp.setupSub=SUB_NONE;
    SetItemId ids[32];
    int end=getActiveSetupList(ids)*SETUP_ROW_H-SETUP_VIEW_H;
    for(int scroll:{0,17,106,317,554,end}) {
      gApp.setupScroll=scroll;
      drawCurrentScreen(activeTheme(),hostMs);
      cv.flush(&panel,0,false);
      memcpy(reference.data(),cv.fb,reference.size()*2);
      assert(streamSetupList(activeTheme(),true));
      assert(!memcmp(reference.data(),panel.pixels,reference.size()*2));
    }
  }
  gApp=gestureApp;gCfg=gestureCfg;
  {
    gApp=AppState{};
    gApp.screen=SCR_OBD;
    gHw.touchOk=true;
    gCfg.appMode=0;
    gCfg.hudMirror=false;
    auto report=[&](bool down,int x,int y,uint32_t interval) {
      hostMs+=interval;hostTouchCount=down;hostTouchX=x;hostTouchY=y;
      sTouchIrq=true;pollTouch(hostMs);
    };
    auto settle=[&]() { hostMs+=240;advanceSwipe(hostMs); };
    assert(adjacentScreen(1)==SCR_CLOCK);
    gCfg.appMode=1;gApp.screen=SCR_HIKE_SOS;
    assert(adjacentScreen(1)==SCR_CLOCK);
    gCfg.appMode=0;gApp.screen=SCR_DIGITAL;
    report(true,340,210,20);report(true,230,213,48);
    assert(swipe.active && swipe.offset==-110);
    hostMs+=320;pollTouch(hostMs);
    assert(swipe.settling && !gApp.touchDown && swipe.endOffset==0);
    settle();assert(gApp.screen==SCR_DIGITAL && swipe.offset==0 && !swipe.active);
    report(true,340,210,45);report(true,150,210,40);report(false,150,210,20);
    assert(swipe.settling && swipe.endOffset==-466);
    settle();assert(gApp.screen==SCR_ANALOG && !swipe.active);
    report(true,225,430,20);report(true,227,360,50);report(false,227,360,20);
    assert(swipe.vertical && swipe.settling);
    settle();assert(gApp.screen==SCR_SETUP && gApp.setupReturn==SCR_ANALOG);
    int actions=saves;
    report(true,240,160,20);report(false,240,160,10);
    report(true,240,318,50);report(true,315,233,30);report(false,315,233,35);
    assert(gApp.screen==SCR_SETUP && saves==actions);
    report(true,236,355,50);report(true,224,258,60);report(false,224,258,30);
    assert(gApp.setupScroll>90 && saves==actions);
    report(true,223,150,30);report(false,223,150,60);
    assert(gApp.screen==SCR_SETUP && saves==actions);
    report(true,225,57,50);report(true,227,130,60);report(false,227,130,30);
    assert(swipe.vertical && swipe.settling);
    settle();assert(gApp.screen==SCR_ANALOG && !swipe.active);
    gApp.screen=SCR_DIGITAL;gCfg.demoMode=true;gObd.connected=false;
    for(int speed=100;speed<=255;++speed) {
      char digits[8];snprintf(digits,sizeof(digits),"%d",speed);
      assert(cv.measureText(digits,font_num_116)<=252);
    }
    gApp.speedKmh=188;gApp.displayRpm=4600;
    drawCurrentScreen(activeTheme(),hostMs);save(argv[1],"digital_188");

    const size_t pixels=466*466;
    for (size_t i=0;i<pixels;++i) {
      swipe.from[i]=uint16_t(i*13);swipe.to[i]=uint16_t(i*19+7);
    }
    for(int rotation=0;rotation<4;++rotation) for(int offset:{-466,-175,0,93,466}) {
      for(size_t i=0;i<pixels;i+=3011) {
        size_t count=min((size_t)3011,pixels-i);
        copyVerticalSwipePixels(panel.pixels+i,swipe.from,swipe.to,offset,rotation,true,false,i,count);
      }
      for(int y=0;y<466;++y) for(int x=0;x<466;++x) {
        int px=rotation==1?465-y:rotation==3?y:x;
        int py=rotation==1?x:rotation==3?465-x:y;
        int sy=y-offset;
        bool incoming=sy<0 || sy>=466;
        if(incoming) sy=(sy+466)%466;
        assert(panel.pixels[py*466+px]==(incoming?swipe.to[sy*466+x]:swipe.from[sy*466+465-x]));
      }
    }
  }
  gApp=gestureApp;gCfg=gestureCfg;gHw.touchOk=false;hostTouchCount=0;

  // Missing/acknowledged packets are not release events; malformed positions are rejected.
  uint8_t packet[15]={6,7,14,0xba,0,1,0xab};
  auto report=decodeCstReport(packet,sizeof(packet),2);
  assert(report.kind==TouchKind::Pressed && report.x==123 && report.y==234);
  packet[0]=0xab;assert(decodeCstReport(packet,sizeof(packet),0).kind==TouchKind::Idle);
  packet[0]=0;assert(decodeCstReport(packet,sizeof(packet),0).kind==TouchKind::Released);
  packet[0]=6;packet[1]=0xff;assert(decodeCstReport(packet,sizeof(packet),0).kind==TouchKind::Invalid);
  packet[1]=7;packet[6]=0;assert(decodeCstReport(packet,sizeof(packet),0).kind==TouchKind::Invalid);

  // Both an empty live trail and the maximum-size real elevation profile must render safely.
  gCfg.appMode=1; gHw.gpsFix=false; gCrumbCount=0;
  gApp.screen=SCR_HIKE_NAV; drawCurrentScreen(activeTheme(),hostMs); save(argv[1],"live_no_fix");
  gApp.screen=SCR_HIKE_ALT; drawCurrentScreen(activeTheme(),hostMs);
  for (int i=0;i<MAX_CRUMBS;++i) gCrumbs[i]={float(i*2),float(i*8),float(1800+i),false,""};
  gCrumbCount=MAX_CRUMBS; drawCurrentScreen(activeTheme(),hostMs);

  // Every major arc, including one crossing zero degrees, must include/exclude the correct quadrants.
  for (auto span : {90.0f,180.0f,270.0f}) {
    cv.clear(0); cv.drawThickArc(233,233,100,-45,-45+span,6,0xffff,false);
    for (int angle=0;angle<360;angle+=15) {
      float r=angle*AaCanvas::DEG2RAD;
      int x=lround(233+100*cosf(r)), y=lround(233+100*sinf(r));
      float rel=fmodf(angle+45.0f,360.0f);
      if (fabsf(rel-span)<5 || rel<5) continue;
      assert((cv.fb[y*466+x]!=0)==(rel<span));
    }
  }
  cv.clear(0x1234); assert(swipe.begin(cv.fb));
  for (int i=0;i<466*466;++i) swipe.to[i]=0xabcd;
  swipe.direction=-1; swipe.offset=-100; swipe.compose(cv.fb,0);
  assert(cv.fb[0]==AaCanvas::bswap(0x1234) && cv.fb[465]==0xabcd);
  swipe.release(true,0); swipe.compose(cv.fb,220); assert(!swipe.active && cv.fb[0]==0xabcd);
  // An offscreen snapshot must leave the source untouched and match a complete render.
  gCfg.appMode=0; gApp.screen=SCR_DIGITAL;
  const Theme &previewTheme=activeTheme();
  drawCurrentScreen(previewTheme,hostMs);
  std::vector<uint16_t> sourcePixels(cv.fb,cv.fb+466*466);
  ScreenId next=swipeTarget(-1,false);
  assert(!swipePreviews.ready(-1,next,previewTheme,hostMs));
  for(int i=0;i<60;++i) swipePreviews.warm(previewTheme,hostMs,-1);
  const uint16_t *warmed=swipePreviews.ready(-1,next,previewTheme,hostMs);
  assert(warmed && gApp.screen==SCR_DIGITAL && !memcmp(cv.fb,sourcePixels.data(),466*466*2));
  drawSwipeTarget(next,previewTheme,hostMs);
  assert(!memcmp(cv.fb,warmed,466*466*2));
  assert(!swipePreviews.ready(-1,next,previewTheme,hostMs+4000));
  gApp.screen=SCR_OBD;
  assert(!swipePreviews.ready(-1,next,previewTheme,hostMs));
  // Streamed DMA chunks must preserve the legacy swipe pixels, including all transforms.
  for(int i=0;i<466*466;++i) {swipe.from[i]=i*17;swipe.to[i]=i*31+7;}
  std::vector<uint16_t> streamed(466*466);
  for(int offset:{-466,-321,-16,0,16,321,466}) {
    swipe.offset=offset;swipe.settling=false;swipe.compose(cv.fb,0);
    for(int rot=0;rot<4;++rot) for(bool mirror:{false,true}) {
      for(size_t at=0;at<streamed.size();at+=4096)
        copySwipePixels(streamed.data()+at,swipe.from,swipe.to,offset,rot,mirror,at,min((size_t)4096,streamed.size()-at));
      for(int y=0;y<466;++y) for(int x=0;x<466;++x) {
        int mx=mirror?465-x:x;
        int dx=rot==1?465-y:rot==3?y:mx,dy=rot==1?mx:rot==3?465-mx:y;
        assert(streamed[dy*466+dx]==cv.fb[y*466+x]);
      }
    }
  }
  int rise,set;
  assert(calculateSunTimes(2026,3,20,0,0,0,rise,set) && rise>350 && rise<380 && set>1080 && set<1100);
  assert(!calculateSunTimes(2026,6,21,89,0,0,rise,set));
  puts("PASS: retained/immediate pixel equivalence, moving scenes, partial panel writes/rotations, offscreen swipe previews, streamed swipe chunks, read-only settings, continuous clock boundaries, telemetry expiry, live drag splits, SOS timing and visuals, navigation, touch bus contention/wake, maximum trail, arc geometry, solar times");
}
