#pragma once
#include <Arduino.h>
#include <stdint.h>
#include <string.h>

inline void copyPixelRect(uint16_t *out,const uint16_t *pixels,int stride,int width,size_t at,size_t count) {
  while(count) {
    int y=at/width,x=at%width;
    size_t n=min(count,(size_t)(width-x));
    memcpy(out,pixels+y*stride+x,n*2);out+=n;at+=n;count-=n;
  }
}

// Samples the same two snapshots as compose(), directly into the DMA stream.
inline void copySwipePixels(uint16_t *out,const uint16_t *from,const uint16_t *to,int offset,
                            uint8_t rotation,bool mirror,size_t at,size_t count) {
  constexpr int W=466;
  int n=min(W,abs(offset));
  if(!(rotation&1)) {
    while(count) {
      int y=at/W,dx=at%W,x=mirror?W-1-dx:dx;
      bool incoming=offset<0?x>=W-n:x<n;
      int sx=offset<0?(incoming?x-(W-n):x+n):(incoming?W-n+x:x-n);
      int edge=offset<0?(incoming?W:W-n):(incoming?n:W);
      int lower=offset<0?(incoming?W-n:0):(incoming?0:n);
      size_t len=min(count,(size_t)(mirror?x-lower+1:edge-x));
      const uint16_t *source=(incoming?to:from)+y*W+sx;
      if(!mirror) memcpy(out,source,len*2);
      else {
        size_t i=0;
        for(;i+4<=len;i+=4) {
          out[i]=source[-(int)i];out[i+1]=source[-(int)i-1];
          out[i+2]=source[-(int)i-2];out[i+3]=source[-(int)i-3];
        }
        for(;i<len;++i) out[i]=source[-(int)i];
      }
      out+=len;at+=len;count-=len;
    }
    return;
  }
  while(count--) {
    int dx=at%W,dy=at/W,x=dx,y=dy;
    if((rotation&3)==1) {x=dy;y=W-1-dx;}
    else if((rotation&3)==3) {x=W-1-dy;y=dx;}
    if(mirror) x=W-1-x;
    bool incoming=offset<0?x>=W-n:x<n;
    int sx=offset<0?(incoming?x-(W-n):x+n):(incoming?W-n+x:x-n);
    *out++=(incoming?to:from)[y*W+sx];++at;
  }
}

inline void copyVerticalSwipePixels(uint16_t *out,const uint16_t *from,const uint16_t *to,int offset,
                                    uint8_t rotation,bool mirrorFrom,bool mirrorTo,size_t at,size_t count) {
  constexpr int W=466;
  int n=min(W,abs(offset));
  while(count) {
    int dx=at%W,dy=at/W;
    int x=dx,y=dy;
    if((rotation&3)==1) {x=dy;y=W-1-dx;}
    else if((rotation&3)==3) {x=W-1-dy;y=dx;}
    bool incoming=offset<0?y>=W-n:y<n;
    int sy=offset<0?(incoming?y-(W-n):y+n):(incoming?W-n+y:y-n);
    bool mirror=incoming?mirrorTo:mirrorFrom;
    const uint16_t *row=(incoming?to:from)+sy*W;
    if(rotation&1) {
      *out++=row[mirror?W-1-x:x];
      ++at;--count;
      continue;
    }
    size_t len=min(count,(size_t)(W-x));
    if(!mirror) memcpy(out,row+x,len*2);
    else for(size_t i=0;i<len;++i) out[i]=row[W-1-x-i];
    out+=len;at+=len;count-=len;
  }
}
