#include <assert.h>
#include <fstream>
#include "../../diagnostic_log.cpp"
uint32_t hostMs=100;
HwStatus gHw{};
void hwGetLocalTime(int &y,int &m,int &d,int &wd,int &h,int &n,int &s,int*) {
  y=2026;m=12;d=23;wd=3;h=8;n=50;s=0;
}
static void drain() {
  inStorageTask=true;
  try { storageTask(nullptr); } catch(TaskEnded&) {}
  inStorageTask=false;
}
int main(int argc,char **argv) {
  assert(argc==3);
  std::string scenario=argv[1];diagnosticInit();
  assert(queue && fileWrites==0);
  diagnosticLog("ELM_RX","cmd=03 raw=43 00\r43 00\nquote=\" backslash=\\ 中文");
  diagnosticLog("LONG","%s",std::string(900,'x').c_str());
  diagnosticLog("BYTES","%s","\xff\xe4\xb8");
  diagnosticGpxPoint(30.123456,102.123456,123.4f);
  diagnosticGpxPoint(30.223456,102.223456,124.4f);
  assert(fileWrites==0);
  if(scenario=="no-card") {
    diagnosticStart(false);diagnosticLog("IGNORED","no card");
    assert(state.load()==State::NoCard && SD_MMC.files.empty() && fileWrites==0);
  } else {
    diagnosticStart(true);
    if(scenario=="overflow") {
      for(int i=0;i<250;++i) diagnosticLog("BURST","i=%d",i);
      assert(uxQueueMessagesWaiting(queue)==QueueDepth && dropped>0 && fileWrites==0);
    }
    if(scenario=="short-write") shortWrite=true;
    if(scenario=="full") SD_MMC.used=SD_MMC.total-ReserveBytes+1;
    if(scenario=="open-failure") SD_MMC.openFails=true;
    if(scenario=="existing") SD_MMC.files["/roundobd/20261223_085000_0000002a_000.jsonl"]=std::make_shared<std::string>("KEEP");
    if(scenario=="rotate") {
      for(int i=0;i<100;++i) diagnosticLog("BATCH","%s",std::string(500,'z').c_str());
      int calls=0;
      onReceive=[calls]() mutable { if(++calls==2) segmentSize=SegmentBytes-100; };
    }
    stopping=true;drain();
    if(scenario=="short-write" || scenario=="open-failure") assert(state.load()==State::Error);
    else if(scenario=="full") assert(state.load()==State::Full && fileWrites==0);
    else {
      assert(state.load()==State::Closed && fileWrites>0 && syncs>0 && gHw.gpxPointsSaved==2);
      if(scenario=="rotate" || scenario=="existing") assert(segment==1);
      if(scenario=="existing") assert(*SD_MMC.files.at("/roundobd/20261223_085000_0000002a_000.jsonl")=="KEEP");
      bool foundGpx=false;
      for(const auto &[name,data]:SD_MMC.files) {
        if(name.find(".gpx")!=std::string::npos) {
          foundGpx=true;assert(data->find("30.223456")!=std::string::npos);
          assert(data->substr(data->size()-22)=="</trkseg></trk></gpx>\n");
          std::ofstream(std::string(argv[2])+".gpx")<<*data;
        } else if(*data!="KEEP") std::ofstream(argv[2],std::ios::app)<<*data;
      }
      assert(foundGpx);
    }
  }
  free(queueMemory);delete queue;
  printf("PASS: TF logger %s\n",scenario.c_str());
}
