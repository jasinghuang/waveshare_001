#pragma once
#include <assert.h>
#include <vector>
#include <string.h>
#include "Arduino.h"
using esp_err_t=int;
constexpr int ESP_OK=0,SPI2_HOST=2,SPI_DMA_CH_AUTO=0,SPICOMMON_BUSFLAG_MASTER=1,SPICOMMON_BUSFLAG_GPIO_PINS=2;
constexpr int SPI_DEVICE_HALFDUPLEX=1,SPI_TRANS_MODE_QIO=1,SPI_TRANS_VARIABLE_CMD=2,SPI_TRANS_VARIABLE_ADDR=4;
constexpr int SPI_CLK_SRC_DEFAULT=0,ESP_INTR_CPU_AFFINITY_AUTO=-1;
constexpr int SPI_TRANS_VARIABLE_DUMMY=8,SPI_TRANS_MULTILINE_CMD=16,SPI_TRANS_MULTILINE_ADDR=32,SPI_TRANS_USE_TXDATA=64;
constexpr uint32_t portMAX_DELAY=~0UL;
constexpr int OUTPUT=1;
using spi_device_handle_t=void*;
struct spi_bus_config_t {int mosi_io_num,miso_io_num,sclk_io_num,quadwp_io_num,quadhd_io_num,data4_io_num,data5_io_num,data6_io_num,data7_io_num,max_transfer_sz,flags,isr_cpu_id;};
struct spi_device_interface_config_t {int command_bits,address_bits,mode,clock_speed_hz,spics_io_num,flags,queue_size,clock_source;};
struct spi_transaction_t {uint32_t flags=0;uint16_t cmd=0;uint32_t addr=0;size_t length=0;const void *tx_buffer=nullptr;uint8_t tx_data[4]={};};
struct spi_transaction_ext_t {spi_transaction_t base;};
namespace fakeSpi {
inline const spi_transaction_t *pending=nullptr;
inline std::vector<uint8_t> before,wire;
inline std::vector<const void*> addresses;
inline bool csHigh=true;
inline unsigned commands=0;
}
inline void pinMode(int,int) {}
inline void digitalWrite(int,int value) {assert(!fakeSpi::pending);fakeSpi::csHigh=value!=0;}
inline int spi_bus_initialize(int host,const spi_bus_config_t *cfg,int) {assert(host==SPI2_HOST && cfg->max_transfer_sz==8192);return ESP_OK;}
inline int spi_bus_add_device(int,const spi_device_interface_config_t *cfg,spi_device_handle_t *out) {assert(cfg->clock_speed_hz==80000000);*out=(void*)1;return ESP_OK;}
inline int spi_device_acquire_bus(spi_device_handle_t,uint32_t) {return ESP_OK;}
inline int spi_device_get_actual_freq(spi_device_handle_t,int *out) {*out=80000;return ESP_OK;}
inline int spi_device_polling_start(spi_device_handle_t,const spi_transaction_t *t,uint32_t) {
  assert(!fakeSpi::csHigh && !fakeSpi::pending);
  if(!t->length) assert(!(t->flags&SPI_TRANS_USE_TXDATA) && t->tx_buffer==nullptr);
  auto *p=(const uint8_t*)((t->flags&SPI_TRANS_USE_TXDATA)?t->tx_data:t->tx_buffer);
  fakeSpi::before.clear();if(t->length) fakeSpi::before.assign(p,p+t->length/8);
  fakeSpi::pending=t;
  if(t->flags&SPI_TRANS_MODE_QIO) fakeSpi::addresses.push_back(p);
  return ESP_OK;
}
inline int spi_device_polling_end(spi_device_handle_t,uint32_t) {
  auto *t=fakeSpi::pending;assert(t);
  auto *p=(const uint8_t*)((t->flags&SPI_TRANS_USE_TXDATA)?t->tx_data:t->tx_buffer);
  assert(!t->length || !memcmp(p,fakeSpi::before.data(),t->length/8));
  if(t->flags&SPI_TRANS_MODE_QIO) {
    if(!(t->flags&SPI_TRANS_VARIABLE_CMD)) assert(t->cmd==0x32 && t->addr==0x003c00);
    else assert((t->flags&(SPI_TRANS_VARIABLE_ADDR|SPI_TRANS_VARIABLE_DUMMY))==(SPI_TRANS_VARIABLE_ADDR|SPI_TRANS_VARIABLE_DUMMY));
    fakeSpi::wire.insert(fakeSpi::wire.end(),p,p+t->length/8);
  } else {assert(t->cmd==0x02);++fakeSpi::commands;}
  fakeSpi::pending=nullptr;return ESP_OK;
}
inline int spi_device_polling_transmit(spi_device_handle_t h,const spi_transaction_t *t) {spi_device_polling_start(h,t,0);return spi_device_polling_end(h,0);}
