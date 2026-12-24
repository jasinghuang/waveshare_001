#pragma once
#include <set>
#include <string>

struct LayoutAudit {
  int frames=0, labels=0;
  std::set<std::string> failures;

  void check(const char *kind,const char *label,float clearance,float required) {
    if (clearance >= required) return;
    char key[180];
    snprintf(key,sizeof(key),"mode=%u page=%d sub=%d %s %s",gCfg.appMode,gApp.screen,gApp.setupSub,kind,label);
    if (failures.insert(key).second) printf("%s clearance=%.1fpx\n",key,clearance);
  }

  void frame() {
    assert(cv.beginPreview(cv.fb));
    drawCurrentScreen(activeTheme(),hostMs);
    assert(cv.previewRecorded());
    ++frames;
    const auto &scene=cv.current();
    for (int i=0;i<scene.count;++i) {
      const auto &cmd=scene.commands[i];
      if (cmd.op==AaCanvas::RoundOutline) {
        const float *p=cmd.f;
        float dx=fabsf(p[0]+p[2]/2-CX)+p[2]/2-p[4];
        float dy=fabsf(p[1]+p[3]/2-CY)+p[3]/2-p[4];
        check("pill to rim","",233-hypotf(dx,dy)-p[4]-p[5]/2,5);
      }
      if (cmd.op!=AaCanvas::Text) continue;
      ++labels;
      const char *str=scene.text+cmd.text;
      const auto &font=*static_cast<const AaFont*>(cmd.ptr);
      int align=cmd.f[2], tracking=cmd.f[3], width=cv.measureText(str,font,tracking);
      int pen=cmd.f[0]-(align<0?0:align==0?width/2:width);
      const AaCanvas::Command *pill=nullptr;
      for (int j=i-1;j>=0;--j) {
        const auto &c=scene.commands[j];const float *b=c.f;
        if (c.op==AaCanvas::RoundOutline && cmd.f[0]>=b[0] && cmd.f[0]<=b[0]+b[2] &&
            cmd.f[1]>=b[1] && cmd.f[1]<=b[1]+b[3]) {pill=&c;break;}
      }
      const AaCanvas::Command *circle=nullptr;
      if (!strcmp(str,"北") || !strcmp(str,"SOS") || !strcmp(str,"紧急呼救") || !strcmp(str,"停止呼救")) {
        for(int j=i-1;j>=0;--j) {
          const auto &c=scene.commands[j];
          if(c.op==AaCanvas::Disc && c.f[2]>=24 && hypotf(cmd.f[0]-c.f[0],cmd.f[1]-c.f[1])<c.f[2]) {
            circle=&c;break;
          }
        }
      }
      float rim=233,inside=233,clipRoom=233,roundRoom=233;
      for (const char *p=str;*p;) {
        const AaGlyph *g=cv.findGlyph(font,cv.nextUtf8(p));
        if (!g) continue;
        for (int y=0;y<g->boxH;++y) for(int x=0;x<g->boxW;++x) {
          int k=y*g->boxW+x;uint8_t v=font.bitmap[g->bmOffset+k/2];
          if (!(k%2?v&15:v>>4)) continue;
          int px=pen+g->ofsX+x, py=int(cmd.f[1])-font.midOfs+g->ofsYTop+y;
          if (py<cmd.clip.y0 || py>cmd.clip.y1) continue; // Scrolled rows may cross their viewport.
          clipRoom=min(clipRoom,float(min(px-cmd.clip.x0,cmd.clip.x1-px)));
          rim=min(rim,233-hypotf(px-232.5f,py-232.5f));
          if (circle) roundRoom=min(roundRoom,circle->f[2]-hypotf(px-circle->f[0],py-circle->f[1]));
          if (pill) {
            const float *b=pill->f;
            float qx=fabsf(px-b[0]-b[2]/2)-b[2]/2+b[4];
            float qy=fabsf(py-b[1]-b[3]/2)-b[3]/2+b[4];
            float d=hypotf(max(0.f,qx),max(0.f,qy))+min(0.f,max(qx,qy))-b[4];
            inside=min(inside,-d-b[5]/2);
          }
        }
        pen+=g->advW+tracking;
      }
      check("text to rim",str,rim,5);
      check("horizontal crop",str,clipRoom,0);
      if (circle) check("round control padding",str,roundRoom,6);
      if (pill) check("pill padding",str,inside,6);
    }
  }

  int run() {
    assert(cv.begin());
    gApp.speedKmh=188;gApp.rpm=gApp.displayRpm=6200;gApp.gear=6;
    gHw.lat=89.99;gHw.lon=-179.999;gHw.altM=8849;gHw.gpsSats=12;
    for (int mode=0;mode<2;++mode) for (int live=0;live<2;++live) {
      gCfg.appMode=mode;gCfg.demoMode=!live;gHw.gpsOk=gHw.gpsFix=live;
      memset(gObd.activeName,'W',sizeof(gObd.activeName)-1);
      gObd.connected=live;gObd.speedMs=gObd.rpmMs=hostMs;
      gObd.dtcCount=1;strcpy(gObd.dtcCode,"P0043");gObd.rowUpdatedMs[0]=hostMs;
      gApp.coolantC=live?125:90;gApp.bootDown=false;gApp.sosActive=false;
      const auto *pages=mode?kHikeScreens:kCarScreens;
      for (int n=0;n<(mode?kHikeScreenCount:kCarScreenCount);++n) {
        gApp.screen=pages[n];gApp.setupSub=SUB_NONE;
        if (gApp.screen==SCR_CLOCK) for(int f=0;f<3;++f) {gCfg.carClockFace=gCfg.hikeClockFace=f;
          for(int v:{0,8,20,23}) {hostClockHour=v;hostClockMinute=v?58:0;frame();}}
        else if (gApp.screen==SCR_DRAG) for(int ph=0;ph<=5;++ph) {gApp.dragPhase=(DragPhase)ph;frame();}
        else if (gApp.screen==SCR_OBD) for(int j=0;j<OBD_ITEM_COUNT;++j) {gApp.obdScroll=j*OBD_ROW_H;frame();}
        else if (gApp.screen==SCR_HIKE_NAV) for(int z=0;z<4;++z) {
          gApp.hikeScaleIdx=z;gApp.hikeHeading=z*1.4f;frame();
          if (live) {
            gCrumbCount=1;gCrumbs[0].mark=true;strcpy(gCrumbs[0].tag,"停车点");
            for(int side:{-1,1}) {
              gApp.hikeHeading=0;gCrumbs[0].x=side*0.91f*kHikeScales[z];frame();
            }
            gCrumbCount=0;
          }
          gApp.bootDown=true;
          for(int held:{320,4900,5000,5500,9900}) {gApp.bootDownMs=hostMs-held;frame();}
          gApp.bootDown=false;
        } else if (gApp.screen==SCR_HIKE_SOS) {frame();gApp.sosActive=true;frame();gApp.sosActive=false;}
        else frame();
      }
      gApp.screen=SCR_SETUP;SetItemId items[32];
      int count=getActiveSetupList(items);
      for(int j=0;j<count;++j) {gApp.setupScroll=min(j*SETUP_ROW_H,count*SETUP_ROW_H-SETUP_VIEW_H);frame();}
      gApp.setupSub=SUB_HWCHECK;
      for(int j=0;j<HW_ITEM_COUNT;++j) {gApp.hwScroll=j*SETUP_ROW_H;frame();}
      gApp.setupSub=SUB_BLE;gBleCount=0;frame();
      gObd.scanning=true;frame();gObd.scanning=false;gBleCount=3;strcpy(gBleList[0].name,"IOS-VLINK");
      memset(gBleList[1].name,'W',sizeof(gBleList[1].name)-1);
      strcpy(gObd.statusText,"连接 WWWWWWWWWWWWWWWWWWW...");
      frame();gApp.setupSub=SUB_NONE;
    }
    printf("Layout audit: %d states, %d labels, %zu violations\n",frames,labels,failures.size());
    return !failures.empty();
  }
};
