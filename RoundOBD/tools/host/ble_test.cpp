#include <assert.h>
#include "../../ble_obd.cpp"
uint32_t hostMs=10000;
SysConfig gCfg={};
int saves=0;
void cfgSave() { ++saves; }
void audioPlay(SfxId) {}
int main() {
  parseDtcResponse("4300\r4300\r");
  printf("Two no-fault ECU responses: count=%d code=%s\n",gObd.dtcCount,gObd.dtcCode);
  fflush(stdout);
  assert(gObd.dtcCount==0 && !gObd.dtcCode[0]);
  assert(parseDtcResponse("43 00\r\n43 00\r\n"));
  assert(gObd.dtcCount==0 && !gObd.dtcCode[0]);
  assert(parseDtcResponse("43010043\r"));
  assert(gObd.dtcCount==1 && !strcmp(gObd.dtcCode,"P0043"));
  assert(parseDtcResponse("43020133C123\r43010133\r"));
  assert(gObd.dtcCount==2 && !strcmp(gObd.dtcCode,"P0133"));
  assert(parseDtcResponse("4300000000000000\r"));
  assert(gObd.dtcCount==0);
  assert(parseDtcResponse("43 01 33 00 00 00 00\r",false));
  assert(gObd.dtcCount==1 && !strcmp(gObd.dtcCode,"P0133"));
  assert(parseDtcResponse("43 00 00 00 00 00 00\r43 00 00 00 00 00 00\r",false));
  assert(gObd.dtcCount==0);
  assert(parseDtcResponse("SEARCHING...\r00A\r0:430401330135\r1:C123D016\r"));
  assert(gObd.dtcCount==4 && !strcmp(gObd.dtcCode,"P0133"));
  for(const char *bad:{"NO DATA\r","7F0311\r","43 01 33\r","00A\r0:430401330135\r",
                       "00A\r0:430401330135\r2:C123D016\r","4300garbage\r","7E8024300\r",
                       "43000043\r","43 00\r43 01 33\r","43100C\r"}) {
    assert(!parseDtcResponse(bad));
    assert(gObd.dtcCount==4 && !strcmp(gObd.dtcCode,"P0133"));
  }
  assert(parseDtcResponse("03\r4300\r4300\r"));
  assert(gObd.dtcCount==0);
  puts("PASS: DTC ECU boundaries, CAN count, legacy pairs, genuine P0043, multiline assembly and malformed replies");
  runBleScan(); assert(gBleCount==1 && gBleList[0].addressType==1);
  assert(bleObdConnectName("ios-vlink"));sReqConnect=false;
  assert(!bleObdConnectName("not-an-adapter"));
  bleObdConnectIndex(0);
  assert(sTargetAddressType==1 && !strcmp(sTargetName,"IOS-VLINK"));
  assert(connectToMac(sTargetMac,sTargetName,sTargetAddressType));
  assert(fake::addressType==1 && fake::lastWriteResponse && fake::subscribedNotifications);
  assert(gObd.connected && gCfg.obdAddressType==1 && saves==1 && fake::writes==6);
  sReqConnect=false;runBleScan();assert(gBleCount==1 && strstr(gObd.statusText,"已连"));
  bleObdConnectIndex(0);assert(!sReqConnect && gObd.connected);

  fake::notify=false; fake::noResponse=true;
  assert(connectToMac(sTargetMac,sTargetName,1));
  assert(!fake::lastWriteResponse && !fake::subscribedNotifications);
  int saved=saves;
  fake::reject="ATS0";
  assert(!connectToMac(sTargetMac,sTargetName,1));
  assert(!gObd.connected && !gObd.connecting && saves==saved);
  assert(!strcmp(gObd.statusText,"OBD 初始化失败"));
  fake::reject.clear(); fake::reply=false;
  assert(!connectToMac(sTargetMac,sTargetName,1));
  assert(!gObd.connected && !strcmp(gObd.statusText,"OBD 握手超时") && saves==saved);
  fake::reply=true; fake::writeOK=false;
  assert(!connectToMac(sTargetMac,sTargetName,1) && !gObd.connected && saves==saved);
  fake::writeOK=true; fake::service=false;
  assert(!connectToMac(sTargetMac,sTargetName,1));
  assert(!strcmp(gObd.statusText,"未找到 OBD 服务"));
  fake::link=false;
  assert(!connectToMac(sTargetMac,sTargetName,1));
  assert(!strcmp(gObd.statusText,"蓝牙连接失败") && saves==saved);
  puts("PASS: BLE scan address type, write/notify properties, ELM handshake, failure stages and binding persistence");
}
