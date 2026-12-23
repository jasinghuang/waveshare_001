#pragma once
#include <Arduino.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

struct UiRect {
  int16_t x0=0,y0=0,x1=-1,y1=-1;
  bool empty() const { return x0>x1 || y0>y1; }
  bool intersects(const UiRect &b) const { return !empty() && !b.empty() && x0<=b.x1 && x1>=b.x0 && y0<=b.y1 && y1>=b.y0; }
  UiRect clipped(const UiRect &b) const {
    return {(int16_t)max(x0,b.x0),(int16_t)max(y0,b.y0),(int16_t)min(x1,b.x1),(int16_t)min(y1,b.y1)};
  }
};

class UiDamage {
public:
  static constexpr int Size=16, N=30;
  uint32_t rows[N]={};
  void reset() { memset(rows,0,sizeof(rows)); }
  void full() { for(auto &row:rows) row=(1UL<<N)-1; }
  void add(UiRect r) {
    r=r.clipped({0,0,465,465}); if(r.empty()) return;
    uint32_t mask=((1UL<<(r.x1/Size+1))-1) & ~((1UL<<(r.x0/Size))-1);
    for(int y=r.y0/Size;y<=r.y1/Size;++y) rows[y]|=mask;
  }
  template<class Visit> void each(Visit visit) const {
    uint32_t left[N]; memcpy(left,rows,sizeof(left));
    for(int y=0;y<N;++y) while(left[y]) {
      int x=__builtin_ctz(left[y]),end=x;
      while(end+1<N && (left[y]&(1UL<<(end+1)))) ++end;
      uint32_t mask=((1UL<<(end+1))-1)&~((1UL<<x)-1);
      int bottom=y;
      while(bottom+1<N && (left[bottom+1]&mask)==mask) ++bottom;
      for(int yy=y;yy<=bottom;++yy) left[yy]&=~mask;
      visit(UiRect{(int16_t)(x*Size),(int16_t)(y*Size),(int16_t)min(465,(end+1)*Size-1),(int16_t)min(465,(bottom+1)*Size-1)});
    }
  }
};
