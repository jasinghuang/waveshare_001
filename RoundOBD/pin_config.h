#pragma once

// Hardware pin map for Waveshare ESP32-S3-Touch-AMOLED-1.75-G (SKU 31264)
// Cross-verified against waveshareteam/ESP32-S3-Touch-AMOLED-1.75 HARDWARE_REFERENCE_ZH.md

#define XPOWERS_CHIP_AXP2101
#define FW_VERSION "1.2.16-preview"
#define BOARD_NAME "ESP32-S3-Touch-AMOLED-1.75-G"

// AMOLED CO5300 (466x466 QSPI)
#define LCD_SDIO0   4
#define LCD_SDIO1   5
#define LCD_SDIO2   6
#define LCD_SDIO3   7
#define LCD_SCLK    38
#define LCD_CS      12
#define LCD_RESET   39
#define LCD_TE      13
#define LCD_WIDTH   466
#define LCD_HEIGHT  466
#define LCD_QSPI_HZ 80000000

// Shared I2C Bus (AXP2101, CST9217, QMI8658, PCF85063, ES8311, TCA9554, LC76G)
#define IIC_SDA     15
#define IIC_SCL     14
#define I2C_ADDR_AXP2101  0x34
#define I2C_ADDR_CST9217  0x5A
#define I2C_ADDR_QMI8658  0x6B
#define I2C_ADDR_PCF85063 0x51
#define I2C_ADDR_ES8311   0x18
#define I2C_ADDR_TCA9554  0x20
#define I2C_ADDR_LC76G_W  0x50
#define I2C_ADDR_LC76G_R  0x54

// Touch CST9217
#define TP_INT      11
#define TP_RESET    40

// Audio ES8311 + NS4150B PA
#define I2S_MCK_IO  42
#define I2S_BCK_IO  9
#define I2S_WS_IO   45
#define I2S_DO_IO   8
#define I2S_DI_IO   10
#define AUDIO_PA    46

// microSD (Native 1-bit SDMMC)
#define SDMMC_CMD   1
#define SDMMC_CLK   2
#define SDMMC_DATA  3

// Physical Buttons & IMU
#define BOOT_BTN_PIN 0
#define QMI_INT2_PIN 21

// TCA9554 Expander Pins
#define EXIO_RTC_INT  3
#define EXIO_PWR_BTN  4
#define EXIO_AXP_IRQ  5
#define EXIO_QMI_INT1 6
#define EXIO_GPS_RST  7
