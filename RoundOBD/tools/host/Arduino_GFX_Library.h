#pragma once
class Arduino_CO5300 {
public:
  uint16_t pixels[466 * 466] = {};
  unsigned calls = 0;
  void setRotation(int) {}
  void setBrightness(int) {}
  void displayOn() {}
  void displayOff() {}
  void draw16bitBeRGBBitmap(int x, int y, uint16_t *source, int w, int h) {
    assert(x >= 0 && y >= 0 && x + w <= 466 && y + h <= 466);
    for (int row = 0; row < h; ++row)
      memcpy(pixels + (y + row) * 466 + x, source + row * w, w * 2);
    ++calls;
  }
};

#include "ui_swipe_pixels.h"
class RoundDisplay : public Arduino_CO5300 {
public:
  uint32_t transportErrors() const { return 0; }
  template<class Read> void drawGeneratedRegion(int x,int y,int w,int h,Read read) {
    uint16_t buffer[4096];
    for (int at=0;at<w*h;at+=4096) {
      int count=min(4096,w*h-at);
      read(buffer,at,count);
      for(int i=0;i<count;++i) pixels[(y+(at+i)/w)*466+x+(at+i)%w]=buffer[i];
    }
    ++calls;
  }
  void drawRegion(int x,int y,const uint16_t *p,int stride,int w,int h) {
    assert(x>=0 && y>=0 && x+w<=466 && y+h<=466);
    for(int row=0;row<h;++row) memcpy(pixels+(y+row)*466+x,p+row*stride,w*2);
    ++calls;
  }
  void drawSwipe(const uint16_t *from,const uint16_t *to,int offset,uint8_t rot,bool mirror) {
    copySwipePixels(pixels,from,to,offset,rot,mirror,0,466*466);++calls;
  }
};
