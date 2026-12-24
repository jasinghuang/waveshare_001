#pragma once
#include <Arduino.h>
#include "pin_config.h"
#include "diagnostic_log.h"

class FrameMetrics {
public:
  void sample(uint32_t start,uint32_t end,int page,int mode,int face,int sub,int rot,bool swipe,bool scroll,bool holding,
              uint32_t draw,uint32_t raster,uint32_t store,uint32_t transfer,
              uint32_t pixels,uint32_t repainted,uint32_t commands,uint32_t errors,bool internal) {
    uint32_t key=page|(mode<<4)|((face+1)<<5)|(sub<<8)|(rot<<12)|(swipe?1UL<<14:0)|(scroll?1UL<<15:0)|(holding?1UL<<16:0);
    if(count && key!=context) report();
    if(!count) { context=key;first=start;last=end; }
    uint32_t interval=count?end-last:end-start;
    periods[count%320]=interval;worst=max(worst,interval);last=end;
    ++count;updates+=pixels!=0;
    draws+=draw;rasters+=raster;stores+=store;transfers+=transfer;
    sent+=pixels;painted+=repainted;ops+=commands;
    lcdErrors=errors;internalRaster=internal;
    if(end-first>=5000000UL) report();
  }
private:
  uint32_t context=0,count=0,updates=0,first=0,last=0,worst=0,lcdErrors=0;
  uint64_t draws=0,rasters=0,stores=0,transfers=0,sent=0,painted=0,ops=0;
  uint32_t periods[320]={};
  bool internalRaster=false;
  void report() {
    uint32_t n=min(count,320UL),ordered[320];
    memcpy(ordered,periods,n*sizeof(uint32_t));
    for(uint32_t i=1;i<n;++i) {uint32_t v=ordered[i],j=i;while(j && ordered[j-1]>v){ordered[j]=ordered[j-1];--j;}ordered[j]=v;}
    float span=max(1UL,last-first),denom=count*1000.0f;
    uint64_t stages=rasters+stores;
    diagnosticPrintf("[PERF] fw=%s page=%u mode=%u face=%d sub=%u rot=%u swipe=%u scroll=%u hold=%u frames=%lu span=%.0fms fps=%.1f updates=%.1f wire=%.0f%% paint=%.0f%% plan=%.1fms raster=%.1fms store=%.1fms draw=%.1fms flush=%.1fms p95=%.1fms worst=%.1fms ops=%.0f sram=%d lcd_err=%lu heap=%u psram=%u\n",
      FW_VERSION,context&15,(context>>4)&1,int((context>>5)&3)-1,(context>>8)&15,(context>>12)&3,(context>>14)&1,(context>>15)&1,(context>>16)&1,
      (unsigned long)count,span/1000.0f,count*1000000.0f/span,updates*1000000.0f/span,
      sent*100.0/(count*466.0*466),painted*100.0/(count*466.0*466),
      (draws>stages?draws-stages:0)/denom,rasters/denom,stores/denom,draws/denom,transfers/denom,
      ordered[(n-1)*95/100]/1000.0f,worst/1000.0f,ops/(double)count,internalRaster,
      (unsigned long)lcdErrors,ESP.getFreeHeap(),ESP.getFreePsram());
    count=updates=worst=0;draws=rasters=stores=transfers=sent=painted=ops=0;
  }
};
