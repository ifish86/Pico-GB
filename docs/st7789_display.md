Id like a build of this firmware that instead of using the original ILI9225 display driver with a 176x220 resolution panel that i can also build this firmware with the ST7789 240x240 module.  It is wired as follows

ST7789 Pin to GPIO pin
SCL to 18
SDA to 19
RES to 20
DC to 17
LED to 22

Working note:
This no-CS module works with the firmware ST7789 build when the SPI bus is configured for mode 2.