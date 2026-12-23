#pragma once
#include <stdint.h>
#include <stddef.h>

enum class TouchKind:uint8_t { Invalid,Idle,Released,Pressed,Cancel };
struct TouchReport {TouchKind kind=TouchKind::Invalid;int16_t x=0,y=0;};

inline TouchReport decodeCstReport(const uint8_t *p,size_t size,uint8_t rotation) {
  if(size<7 || p[6]!=0xab) return {};
  if(p[0]==0xab) return {TouchKind::Idle};
  unsigned count=p[5]&0x7f;
  if(count>2) return {};
  if((p[4]&0x80) || count==2) return {TouchKind::Cancel};
  if(count==0) return {TouchKind::Released};
  unsigned event=p[0]&15,id=p[0]>>4;
  if(id>=2) return {};
  if(event==0) return {TouchKind::Released};
  if(event!=6) return {};
  int x=(p[1]<<4)|(p[3]>>4),y=(p[2]<<4)|(p[3]&15);
  // Corrupt coordinates must not turn into edge swipes through clamping.
  if(x>466 || y>466) return {};
  if(rotation&1) {int t=x;x=y;y=t;}
  if((rotation&3)==0 || (rotation&3)==1) x=466-x;
  if((rotation&3)==0 || (rotation&3)==3) y=466-y;
  return {TouchKind::Pressed,(int16_t)(x>465?465:x),(int16_t)(y>465?465:y)};
}
