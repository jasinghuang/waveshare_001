#pragma once

// Verified hardware pin map for Waveshare ESP32-S3-Touch-AMOLED-1.75-G (SKU 31264)
#define BOARD_NAME          "ESP32-S3-Touch-AMOLED-1.75-G"
#define FW_VERSION          "2.0.0-idf"

// CO5300 466x466 AMOLED over 80MHz QSPI + Hardware TE
#define LCD_H_RES           466
#define LCD_V_RES           466
#define LCD_GAP_X           6
#define LCD_QSPI_CS         12
#define LCD_QSPI_PCLK       38
#define LCD_QSPI_D0         4
#define LCD_QSPI_D1         5
#define LCD_QSPI_D2         6
#define LCD_QSPI_D3         7
#define LCD_RST             39
#define LCD_TE              13
#define LCD_QSPI_HZ         (80 * 1000 * 1000)

// Shared I2C Bus (AXP2101, CST9217, QMI8658, PCF85063, ES8311, TCA9554, LC76G)
#define I2C_SDA_IO          15
#define I2C_SCL_IO          14
#define I2C_FREQ_HZ         100000
#define I2C_ADDR_AXP2101    0x34
#define I2C_ADDR_CST9217    0x5A
#define I2C_ADDR_QMI8658    0x6B
#define I2C_ADDR_PCF85063   0x51
#define I2C_ADDR_ES8311     0x18
#define I2C_ADDR_TCA9554    0x20
#define I2C_ADDR_LC76G_W    0x50
#define I2C_ADDR_LC76G_R    0x54

// CST9217 Capacitive Touch
#define TP_INT_IO           11
#define TP_RST_IO           40

// ES8311 Audio Codec + NS4150B PA
#define I2S_MCLK_IO         42
#define I2S_BCLK_IO         9
#define I2S_WS_IO           45
#define I2S_DOUT_IO         8
#define I2S_DIN_IO          10
#define AUDIO_PA_IO         46

// Native 1-bit SDMMC
#define SDMMC_CMD_IO        1
#define SDMMC_CLK_IO        2
#define SDMMC_D0_IO         3

// Buttons & TCA9554 Expander Bits
#define BOOT_BTN_IO         0
#define EXIO_GPS_RST_BIT    7

// LC76G optional UART link on -G boards (MCU TX -> GPS RX, GPS TX -> MCU RX)
#define GPS_UART_NUM        UART_NUM_1
#define GPS_UART_TX_IO      17
#define GPS_UART_RX_IO      18
