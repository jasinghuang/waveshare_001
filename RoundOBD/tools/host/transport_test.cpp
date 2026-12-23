#include <assert.h>
#include "round_display.h"
uint32_t hostMs=10000;
int main() {
  RoundQspi bus;assert(bus.begin());RoundDisplay panel(&bus);
  std::vector<uint16_t> from(466*466),to(466*466),expected(466*466);
  for(int i=0;i<466*466;++i){from[i]=i*17;to[i]=i*31+7;}
  for(int width:{2,16,35,466}) for(int height:{2,16,466}) {
    fakeSpi::wire.clear();fakeSpi::addresses.clear();
    panel.drawRegion(0,0,from.data(),466,width,height);
    assert(fakeSpi::wire.size()==size_t(width*height*2));
    for(int y=0;y<height;++y) assert(!memcmp(fakeSpi::wire.data()+y*width*2,from.data()+y*466,width*2));
    for(size_t i=1;i<fakeSpi::addresses.size();++i) assert(fakeSpi::addresses[i]!=fakeSpi::addresses[i-1]);
    assert(fakeSpi::csHigh && !fakeSpi::pending);
  }
  for(int offset:{-466,-321,-1,0,1,321,466}) for(int rot=0;rot<4;++rot) for(bool mirror:{false,true}) {
    int n=abs(offset);
    for(int y=0;y<466;++y) for(int x=0;x<466;++x) {
      bool incoming=offset<0?x>=466-n:x<n;
      int sx=offset<0?(incoming?x-466+n:x+n):(incoming?466-n+x:x-n);
      int mx=mirror?465-x:x;
      int dx=rot==1?465-y:rot==3?y:mx,dy=rot==1?mx:rot==3?465-mx:y;
      expected[dy*466+dx]=(incoming?to:from)[y*466+sx];
    }
    fakeSpi::wire.clear();panel.drawSwipe(from.data(),to.data(),offset,rot,mirror);
    assert(fakeSpi::wire.size()==expected.size()*2);
    assert(!memcmp(fakeSpi::wire.data(),expected.data(),expected.size()*2));
  }
  assert(!bus.errors && fakeSpi::commands>0);
  puts("PASS: QSPI command framing, rectangle stride, DMA buffer ownership and complete swipe wire bytes");
}
