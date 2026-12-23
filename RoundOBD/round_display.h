#pragma once
#include <Arduino_GFX_Library.h>
#include <driver/spi_master.h>
#include <esp_heap_caps.h>
#include "pin_config.h"
#include "ui_swipe_pixels.h"

// Keep two internal DMA buffers alive: fill one while the other is on the wire.
class RoundQspi : public Arduino_DataBus {
public:
  static constexpr size_t Chunk=8192;
  uint32_t errors=0;
  bool begin(int32_t speed=LCD_QSPI_HZ,int8_t mode=0) override {
    pinMode(LCD_CS,OUTPUT); digitalWrite(LCD_CS,HIGH);
    spi_bus_config_t bus={};
    bus.mosi_io_num=LCD_SDIO0; bus.miso_io_num=LCD_SDIO1; bus.sclk_io_num=LCD_SCLK;
    bus.quadwp_io_num=LCD_SDIO2; bus.quadhd_io_num=LCD_SDIO3;
    bus.data4_io_num=bus.data5_io_num=bus.data6_io_num=bus.data7_io_num=-1;
    bus.max_transfer_sz=Chunk; bus.flags=SPICOMMON_BUSFLAG_MASTER|SPICOMMON_BUSFLAG_GPIO_PINS;
    bus.isr_cpu_id=ESP_INTR_CPU_AFFINITY_AUTO;
    if(spi_bus_initialize(SPI2_HOST,&bus,SPI_DMA_CH_AUTO)!=ESP_OK) return false;
    spi_device_interface_config_t device={};
    device.command_bits=8; device.address_bits=24; device.mode=mode<0?0:mode;
    device.clock_speed_hz=speed; device.spics_io_num=-1;
    device.clock_source=SPI_CLK_SRC_DEFAULT;
    device.flags=SPI_DEVICE_HALFDUPLEX; device.queue_size=1;
    if(spi_bus_add_device(SPI2_HOST,&device,&handle)!=ESP_OK) return false;
    for(auto &buffer:buffers) {
      buffer=(uint8_t*)heap_caps_malloc(Chunk,MALLOC_CAP_INTERNAL|MALLOC_CAP_DMA);
      if(!buffer) return false;
    }
    if(spi_device_acquire_bus(handle,portMAX_DELAY)!=ESP_OK) return false;
    int actual=0;spi_device_get_actual_freq(handle,&actual);
    Serial.printf("[LCD] QSPI=%dkHz DMA=2x%u bytes\n",actual,(unsigned)Chunk);
    return true;
  }
  void beginWrite() override {}
  void endWrite() override {}
  void writeCommand(uint8_t c) override { command(c,nullptr,0); }
  void writeCommand16(uint16_t c) override { commandAddress(c,nullptr,0); }
  void writeCommandBytes(uint8_t *p,uint32_t n) override { if(n) command(p[0],p+1,n-1); }
  void writeC8D8(uint8_t c,uint8_t d) override { command(c,&d,1); }
  void writeC8D16(uint8_t c,uint16_t d) override { uint8_t p[]={uint8_t(d>>8),uint8_t(d)}; command(c,p,2); }
  void writeC8D16D16(uint8_t c,uint16_t a,uint16_t b) override {
    uint8_t p[]={uint8_t(a>>8),uint8_t(a),uint8_t(b>>8),uint8_t(b)}; command(c,p,4);
  }
  void writeC8D16D16Split(uint8_t c,uint16_t a,uint16_t b) override { writeC8D16D16(c,a,b); }
  void write(uint8_t d) override { writeBytes(&d,1); }
  void write16(uint16_t d) override { uint8_t p[]={uint8_t(d>>8),uint8_t(d)}; writeBytes(p,2); }
  void writeBytes(uint8_t *p,uint32_t n) override { stream(n,[&](uint8_t *d,size_t at,size_t len){memcpy(d,p+at,len);}); }
  void writePixels(uint16_t *p,uint32_t n) override {
    stream(n*2,[&](uint8_t *d,size_t at,size_t len){
      for(size_t i=0;i<len/2;++i) { uint16_t v=p[at/2+i];d[i*2]=v>>8;d[i*2+1]=v; }
    });
  }
  void writeRepeat(uint16_t color,uint32_t n) override {
    stream(n*2,[&](uint8_t *d,size_t,size_t len){ for(size_t i=0;i<len;i+=2){d[i]=color>>8;d[i+1]=color;} });
  }
  void batchOperation(const uint8_t *p,size_t n) override {
    for(size_t i=0;i<n;++i) switch(p[i]) {
      case BEGIN_WRITE:case END_WRITE:break;
      case DELAY:delay(p[++i]);break;
      case WRITE_COMMAND_8:writeCommand(p[++i]);break;
      case WRITE_C8_D8:{ uint8_t c=p[++i];writeC8D8(c,p[++i]);break; }
      default: Serial.printf("[LCD] unsupported init operation=%u\n",p[i]); ++errors;return;
    }
  }
  template<class Read> void stream(size_t total,Read read) {
    if(!total) return;
    size_t at=0,len=min(Chunk,total); int slot=0; bool first=true;
    read(buffers[slot],at,len);
    digitalWrite(LCD_CS,LOW);
    while(at<total) {
      spi_transaction_ext_t transaction={};
      transaction.base.flags=SPI_TRANS_MODE_QIO;
      if(first) {transaction.base.cmd=0x32;transaction.base.addr=0x003c00;}
      else transaction.base.flags|=SPI_TRANS_VARIABLE_CMD|SPI_TRANS_VARIABLE_ADDR|SPI_TRANS_VARIABLE_DUMMY;
      transaction.base.tx_buffer=buffers[slot]; transaction.base.length=len*8;
      esp_err_t err=spi_device_polling_start(handle,&transaction.base,portMAX_DELAY);
      if(err!=ESP_OK) { report(err); break; }
      size_t next=min(Chunk,total-at-len);
      if(next) read(buffers[slot^1],at+len,next);
      err=spi_device_polling_end(handle,portMAX_DELAY);
      if(err!=ESP_OK) { report(err); break; }
      first=false;at+=len;len=next;slot^=1;
    }
    digitalWrite(LCD_CS,HIGH);
  }
private:
  spi_device_handle_t handle=nullptr;
  uint8_t *buffers[2]={};
  void report(esp_err_t err) { ++errors;Serial.printf("[LCD] SPI error=%d total=%lu\n",err,(unsigned long)errors); }
  void command(uint8_t c,const uint8_t *data,size_t n) {
    commandAddress((uint32_t)c<<8,data,n);
  }
  void commandAddress(uint32_t address,const uint8_t *data,size_t n) {
    spi_transaction_t t={};
    t.flags=SPI_TRANS_MULTILINE_CMD|SPI_TRANS_MULTILINE_ADDR;
    t.cmd=0x02;t.addr=address;t.length=n*8;
    if(n && n<=4) { t.flags|=SPI_TRANS_USE_TXDATA;memcpy(t.tx_data,data,n); }
    else t.tx_buffer=data;
    digitalWrite(LCD_CS,LOW);
    esp_err_t err=spi_device_polling_transmit(handle,&t);
    digitalWrite(LCD_CS,HIGH);
    if(err!=ESP_OK) report(err);
  }
};

class RoundDisplay : public Arduino_CO5300 {
public:
  explicit RoundDisplay(RoundQspi *bus):Arduino_CO5300(bus,LCD_RESET,0,466,466,6,0,0,0),qspi(bus) {}
  template<class Read> void drawGeneratedRegion(int x,int y,int w,int h,Read read) {
    startWrite();writeAddrWindow(x,y,w,h);
    qspi->stream(w*h*2,[&](uint8_t *out,size_t at,size_t len){read((uint16_t*)out,at/2,len/2);});
    endWrite();
  }
  void drawRegion(int x,int y,const uint16_t *pixels,int stride,int w,int h) {
    drawGeneratedRegion(x,y,w,h,[&](uint16_t *out,size_t at,size_t len){
      copyPixelRect(out,pixels,stride,w,at,len);
    });
  }
  void draw16bitBeRGBBitmap(int16_t x,int16_t y,uint16_t *pixels,int16_t w,int16_t h) override { drawRegion(x,y,pixels,w,w,h); }
  void drawSwipe(const uint16_t *from,const uint16_t *to,int offset,uint8_t rotation,bool mirror,
                 bool vertical=false,bool mirrorTo=false) {
    startWrite();writeAddrWindow(0,0,466,466);
    qspi->stream(466*466*2,[&](uint8_t *out,size_t at,size_t len){
      if(vertical) copyVerticalSwipePixels((uint16_t*)out,from,to,offset,rotation,mirror,mirrorTo,at/2,len/2);
      else copySwipePixels((uint16_t*)out,from,to,offset,rotation,mirror,at/2,len/2);
    });
    endWrite();
  }
  uint32_t transportErrors() const { return qspi->errors; }
private:
  RoundQspi *qspi;
};
