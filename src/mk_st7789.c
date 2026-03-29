/**
 * Copyright (C) 2026
 */

#include <assert.h>
#include <hardware/spi.h>
#include "mk_ili9225.h"

#define ST7789_CMD_SWRESET 0x01
#define ST7789_CMD_SLPIN 0x10
#define ST7789_CMD_SLPOUT 0x11
#define ST7789_CMD_NORON 0x13
#define ST7789_CMD_INVOFF 0x20
#define ST7789_CMD_INVON 0x21
#define ST7789_CMD_DISPOFF 0x28
#define ST7789_CMD_DISPON 0x29
#define ST7789_CMD_CASET 0x2A
#define ST7789_CMD_RASET 0x2B
#define ST7789_CMD_RAMWR 0x2C
#define ST7789_CMD_MADCTL 0x36
#define ST7789_CMD_COLMOD 0x3A
#define ST7789_CMD_PORCTRL 0xB2
#define ST7789_CMD_GCTRL 0xB7
#define ST7789_CMD_VCOMS 0xBB
#define ST7789_CMD_LCMCTRL 0xC0
#define ST7789_CMD_VDVVRHEN 0xC2
#define ST7789_CMD_VRHS 0xC3
#define ST7789_CMD_VDVSET 0xC4
#define ST7789_CMD_FRCTR2 0xC6
#define ST7789_CMD_PWCTRL1 0xD0

#define ST7789_MADCTL_VALUE 0xA0
#define ST7789_RGB565_COLMOD 0x55
#define ST7789_X_OFFSET 80u
#define ST7789_Y_OFFSET 0u
#define ST7789_USE_INVERSION 1u
#define ST7789_STREAM_CHUNK_PIXELS 512u

#if defined(PICO_GB_ST7789_USE_CS)
#define ST7789_SPI_CPOL SPI_CPOL_0
#else
#define ST7789_SPI_CPOL SPI_CPOL_1
#endif

static uint16_t current_row;
static uint16_t current_window_x;
static uint16_t current_window_y;
static uint16_t current_window_w;
static uint16_t current_window_h;
static uint8_t current_spi_bits;

static void set_spi_bits(uint8_t bits)
{
	if(current_spi_bits == bits) {
		return;
	}

	spi_set_format(spi0, bits, ST7789_SPI_CPOL, SPI_CPHA_0, SPI_MSB_FIRST);
	current_spi_bits = bits;
}

static void write_command(uint8_t cmd)
{
	set_spi_bits(8u);
	mk_ili9225_set_rs(0);
	mk_ili9225_set_cs(0);
	mk_ili9225_spi_write8(&cmd, 1);
	mk_ili9225_set_cs(1);
}

static void write_data_bytes(const uint8_t *data, size_t len)
{
	set_spi_bits(8u);
	mk_ili9225_set_rs(1);
	mk_ili9225_set_cs(0);
	mk_ili9225_spi_write8(data, len);
	mk_ili9225_set_cs(1);
}

static void write_data_u16(uint16_t value)
{
	const uint8_t data[2] = {
		(uint8_t)(value >> 8),
		(uint8_t)(value & 0xFF)
	};

	write_data_bytes(data, sizeof(data));
}

static void set_addr_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
	assert(x0 <= x1);
	assert(y0 <= y1);
	assert(x1 < DISPLAY_WIDTH);
	assert(y1 < DISPLAY_HEIGHT);

	x0 += ST7789_X_OFFSET;
	x1 += ST7789_X_OFFSET;
	y0 += ST7789_Y_OFFSET;
	y1 += ST7789_Y_OFFSET;

	write_command(ST7789_CMD_CASET);
	write_data_u16(x0);
	write_data_u16(x1);

	write_command(ST7789_CMD_RASET);
	write_data_u16(y0);
	write_data_u16(y1);
}

static void write_pixels_be(const uint16_t *pixels, uint_fast16_t nmemb)
{
	assert(pixels != NULL);
	set_spi_bits(16u);
	mk_ili9225_set_rs(1);
	mk_ili9225_set_cs(0);

	while(nmemb > 0) {
		uint_fast16_t chunk = nmemb;

		if(chunk > ST7789_STREAM_CHUNK_PIXELS) {
			chunk = ST7789_STREAM_CHUNK_PIXELS;
		}

		mk_ili9225_spi_write16(pixels, chunk);

		pixels += chunk;
		nmemb -= chunk;
	}

	mk_ili9225_set_cs(1);
}

static void write_solid_color(uint16_t color, uint32_t count)
{
	uint16_t data[ST7789_STREAM_CHUNK_PIXELS];

	for(uint32_t i = 0; i < ST7789_STREAM_CHUNK_PIXELS; i++) {
		data[i] = color;
	}

	set_spi_bits(16u);
	mk_ili9225_set_rs(1);
	mk_ili9225_set_cs(0);

	while(count > 0) {
		uint32_t chunk = count;

		if(chunk > ST7789_STREAM_CHUNK_PIXELS) {
			chunk = ST7789_STREAM_CHUNK_PIXELS;
		}

		mk_ili9225_spi_write16(data, chunk);

		count -= chunk;
	}

	mk_ili9225_set_cs(1);
}

unsigned mk_ili9225_init(void)
{
	const uint8_t pixel_format = ST7789_RGB565_COLMOD;
	const uint8_t madctl = ST7789_MADCTL_VALUE;
	const uint8_t porch_ctrl[] = { 0x0C, 0x0C, 0x00, 0x33, 0x33 };
	const uint8_t gate_ctrl = 0x35;
	const uint8_t vcoms = 0x19;
	const uint8_t lcmctrl = 0x2C;
	const uint8_t vdvvrhen = 0x01;
	const uint8_t vrhs = 0x12;
	const uint8_t vdvset = 0x20;
	const uint8_t frctrl2 = 0x0F;
	const uint8_t pwctrl1[] = { 0xA4, 0xA1 };

	mk_ili9225_set_rst(1);
	mk_ili9225_set_cs(1);
	mk_ili9225_set_rs(1);
	mk_ili9225_delay_ms(5);

	mk_ili9225_set_rst(0);
	mk_ili9225_delay_ms(20);
	mk_ili9225_set_rst(1);
	mk_ili9225_delay_ms(120);

	mk_ili9225_set_led(0);

	write_command(ST7789_CMD_SWRESET);
	mk_ili9225_delay_ms(150);

	write_command(ST7789_CMD_SLPOUT);
	mk_ili9225_delay_ms(120);

	write_command(ST7789_CMD_PORCTRL);
	write_data_bytes(porch_ctrl, sizeof(porch_ctrl));

	write_command(ST7789_CMD_GCTRL);
	write_data_bytes(&gate_ctrl, 1);

	write_command(ST7789_CMD_VCOMS);
	write_data_bytes(&vcoms, 1);

	write_command(ST7789_CMD_LCMCTRL);
	write_data_bytes(&lcmctrl, 1);

	write_command(ST7789_CMD_VDVVRHEN);
	write_data_bytes(&vdvvrhen, 1);

	write_command(ST7789_CMD_VRHS);
	write_data_bytes(&vrhs, 1);

	write_command(ST7789_CMD_VDVSET);
	write_data_bytes(&vdvset, 1);

	write_command(ST7789_CMD_FRCTR2);
	write_data_bytes(&frctrl2, 1);

	write_command(ST7789_CMD_PWCTRL1);
	write_data_bytes(pwctrl1, sizeof(pwctrl1));

	write_command(ST7789_CMD_COLMOD);
	write_data_bytes(&pixel_format, 1);

	write_command(ST7789_CMD_MADCTL);
	write_data_bytes(&madctl, 1);

#if ST7789_USE_INVERSION
	write_command(ST7789_CMD_INVON);
#else
	write_command(ST7789_CMD_INVOFF);
#endif

	write_command(ST7789_CMD_NORON);
	mk_ili9225_delay_ms(10);
	write_command(ST7789_CMD_DISPON);
	mk_ili9225_delay_ms(20);

	mk_ili9225_set_led(1);
	current_spi_bits = 8u;
	current_row = DISPLAY_GAME_Y_OFFSET;
	current_window_x = 0;
	current_window_y = 0;
	current_window_w = DISPLAY_WIDTH;
	current_window_h = DISPLAY_HEIGHT;

	return 0;
}

void mk_ili9225_display_control(bool invert, ili9225_color_mode_e colour_mode)
{
	(void)colour_mode;
	write_command(invert ? ST7789_CMD_INVON : ST7789_CMD_INVOFF);
}

void mk_ili9225_set_window(uint16_t hor_start, uint16_t hor_end,
	uint16_t vert_start, uint16_t vert_end)
{
	assert(hor_start <= hor_end);
	assert(vert_start <= vert_end);

	current_window_x = hor_start;
	current_window_y = vert_start;
	current_window_w = (hor_end - hor_start) + 1u;
	current_window_h = (vert_end - vert_start) + 1u;
	set_addr_window(hor_start, vert_start, hor_end, vert_end);
}

void mk_ili9225_set_x(uint8_t x)
{
	current_row = x;
}

void mk_ili9225_set_address(uint8_t x, uint8_t y)
{
	current_window_x = x;
	current_window_y = y;
	current_window_w = 1;
	current_window_h = 1;
	set_addr_window(x, y, x, y);
}

void mk_ili9225_write_pixels(const uint16_t *pixels, uint_fast16_t nmemb)
{
	assert(pixels != NULL);
	assert(nmemb > 0);
	assert(current_row < DISPLAY_HEIGHT);
	assert(DISPLAY_GAME_X_OFFSET + nmemb <= DISPLAY_WIDTH);

	set_addr_window(DISPLAY_GAME_X_OFFSET, current_row,
		DISPLAY_GAME_X_OFFSET + (uint16_t)nmemb - 1u, current_row);
	write_command(ST7789_CMD_RAMWR);
	write_pixels_be(pixels, nmemb);
}

void mk_ili9225_write_pixels_start(void)
{
	set_addr_window(current_window_x, current_window_y,
		current_window_x + current_window_w - 1u,
		current_window_y + current_window_h - 1u);
	write_command(ST7789_CMD_RAMWR);
	mk_ili9225_set_rs(1);
	mk_ili9225_set_cs(0);
}

void mk_ili9225_write_pixels_end(void)
{
	mk_ili9225_set_cs(1);
}

void mk_ili9225_power_control(uint8_t drive_power, bool sleep)
{
	(void)drive_power;
	write_command(sleep ? ST7789_CMD_SLPIN : ST7789_CMD_SLPOUT);
	if(!sleep) {
		mk_ili9225_delay_ms(120);
		write_command(ST7789_CMD_DISPON);
	}
}

void mk_ili9225_set_gate_scan(uint16_t hor_start, uint16_t hor_end)
{
	(void)hor_start;
	(void)hor_end;
}

void mk_ili9225_set_drive_freq(uint16_t f)
{
	(void)f;
}

void mk_ili9225_exit(void)
{
	mk_ili9225_set_led(0);
	write_command(ST7789_CMD_DISPOFF);
	write_command(ST7789_CMD_SLPIN);
}

void mk_ili9225_fill_rect(uint8_t x,uint8_t y,uint8_t w,uint8_t h,uint16_t color)
{
	assert(w > 0);
	assert(h > 0);
	assert((uint16_t)x + w <= DISPLAY_WIDTH);
	assert((uint16_t)y + h <= DISPLAY_HEIGHT);

	set_addr_window(x, y, (uint16_t)x + w - 1u, (uint16_t)y + h - 1u);
	write_command(ST7789_CMD_RAMWR);
	write_solid_color(color, (uint32_t)w * h);
}

void mk_ili9225_fill(uint16_t color)
{
	mk_ili9225_fill_rect(0, 0, DISPLAY_WIDTH, DISPLAY_HEIGHT, color);
}

void mk_ili9225_pixel(uint8_t x,uint8_t y,uint16_t color)
{
	mk_ili9225_fill_rect(x, y, 1, 1, color);
}

void mk_ili9225_blit(uint16_t *fbuf,uint8_t x,uint8_t y,uint8_t w,uint8_t h)
{
	assert(fbuf != NULL);
	assert(w > 0);
	assert(h > 0);
	assert((uint16_t)x + w <= DISPLAY_WIDTH);
	assert((uint16_t)y + h <= DISPLAY_HEIGHT);

	set_addr_window(x, y, (uint16_t)x + w - 1u, (uint16_t)y + h - 1u);
	write_command(ST7789_CMD_RAMWR);
	write_pixels_be(fbuf, (uint_fast16_t)w * h);
}

void mk_ili9225_get_letter(uint16_t *fbuf,char l,uint16_t color,uint16_t bgcolor) {
	uint8_t letter[8];
	uint8_t row;
	
	switch(l)
	{
		case 'a':
		case 'A':
		{
			const uint8_t letter_[8]={0b00111100,
							              0b01100110,
							              0b01100110,
							              0b01111110,
							              0b01100110,
							              0b01100110,
							              0b01100110,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'b':
		case 'B':
		{
			const uint8_t letter_[8]={0b01111100,
							              0b01100110,
							              0b01100110,
							              0b01111100,
							              0b01100110,
							              0b01100110,
							              0b01111100,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'c':
		case 'C':
		{
			const uint8_t letter_[8]={0b00011110,
							              0b00110000,
							              0b01100000,
							              0b01100000,
							              0b01100000,
							              0b00110000,
							              0b00011110,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'd':
		case 'D':
		{
			const uint8_t letter_[8]={0b01111000,
							              0b01101100,
							              0b01100110,
							              0b01100110,
							              0b01100110,
							              0b01101100,
							              0b01111000,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'e':
		case 'E':
		{
			const uint8_t letter_[8]={0b01111110,
							              0b01100000,
							              0b01100000,
							              0b01111000,
							              0b01100000,
							              0b01100000,
							              0b01111110,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'f':
		case 'F':
		{
			const uint8_t letter_[8]={0b01111110,
							              0b01100000,
							              0b01100000,
							              0b01111000,
							              0b01100000,
							              0b01100000,
							              0b01100000,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'g':
		case 'G':
		{
			const uint8_t letter_[8]={0b00111100,
							              0b01100110,
							              0b01100000,
							              0b01101110,
							              0b01100110,
							              0b01100110,
							              0b00111110,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'h':
		case 'H':
		{
			const uint8_t letter_[8]={0b01100110,
							              0b01100110,
							              0b01100110,
							              0b01111110,
							              0b01100110,
							              0b01100110,
							              0b01100110,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'i':
		case 'I':
		{
			const uint8_t letter_[8]={0b00111100,
							              0b00011000,
							              0b00011000,
							              0b00011000,
							              0b00011000,
							              0b00011000,
							              0b00111100,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'j':
		case 'J':
		{
			const uint8_t letter_[8]={0b00000110,
							              0b00000110,
							              0b00000110,
							              0b00000110,
							              0b00000110,
							              0b01100110,
							              0b00111100,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'k':
		case 'K':
		{
			const uint8_t letter_[8]={0b11000110,
							              0b11001100,
							              0b11011000,
							              0b11110000,
							              0b11011000,
							              0b11001100,
							              0b11000110,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'l':
		case 'L':
		{
			const uint8_t letter_[8]={0b01100000,
							              0b01100000,
							              0b01100000,
							              0b01100000,
							              0b01100000,
							              0b01100000,
							              0b01111110,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'm':
		case 'M':
		{
			const uint8_t letter_[8]={0b11000110,
							              0b11101110,
							              0b11111110,
							              0b11010110,
							              0b11000110,
							              0b11000110,
							              0b11000110,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'n':
		case 'N':
		{
			const uint8_t letter_[8]={0b11000110,
							              0b11100110,
							              0b11110110,
							              0b11011110,
							              0b11001110,
							              0b11000110,
							              0b11000110,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'o':
		case 'O':
		{
			const uint8_t letter_[8]={0b00111100,
							              0b01100110,
							              0b01100110,
							              0b01100110,
							              0b01100110,
							              0b01100110,
							              0b00111100,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'p':
		case 'P':
		{
			const uint8_t letter_[8]={0b01111100,
							              0b01100110,
							              0b01100110,
							              0b01111100,
							              0b01100000,
							              0b01100000,
							              0b01100000,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'q':
		case 'Q':
		{
			const uint8_t letter_[8]={0b01111000,
							              0b11001100,
							              0b11001100,
							              0b11001100,
							              0b11001100,
							              0b11011100,
							              0b01111110,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'r':
		case 'R':
		{
			const uint8_t letter_[8]={0b01111100,
							              0b01100110,
							              0b01100110,
							              0b01111100,
							              0b01101100,
							              0b01100110,
							              0b01100110,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 's':
		case 'S':
		{
			const uint8_t letter_[8]={0b00111100,
							              0b01100110,
							              0b01110000,
							              0b00111100,
							              0b00001110,
							              0b01100110,
							              0b00111100,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 't':
		case 'T':
		{
			const uint8_t letter_[8]={0b01111110,
							              0b00011000,
							              0b00011000,
							              0b00011000,
							              0b00011000,
							              0b00011000,
							              0b00011000,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'u':
		case 'U':
		{
			const uint8_t letter_[8]={0b01100110,
							              0b01100110,
							              0b01100110,
							              0b01100110,
							              0b01100110,
							              0b01100110,
							              0b00111100,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'v':
		case 'V':
		{
			const uint8_t letter_[8]={0b01100110,
							              0b01100110,
							              0b01100110,
							              0b01100110,
							              0b00111100,
							              0b00111100,
							              0b00011000,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'w':
		case 'W':
		{
			const uint8_t letter_[8]={0b11000110,
							              0b11000110,
							              0b11000110,
							              0b11010110,
							              0b11111110,
							              0b11101110,
							              0b11000110,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'x':
		case 'X':
		{
			const uint8_t letter_[8]={0b11000011,
							              0b01100110,
							              0b00111100,
							              0b00011000,
							              0b00111100,
							              0b01100110,
							              0b11000011,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'y':
		case 'Y':
		{
			const uint8_t letter_[8]={0b11000011,
							              0b01100110,
							              0b00111100,
							              0b00011000,
							              0b00011000,
							              0b00011000,
							              0b00011000,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case 'z':
		case 'Z':
		{
			const uint8_t letter_[8]={0b11111110,
							              0b00001100,
							              0b00011000,
							              0b00110000,
							              0b01100000,
							              0b11000000,
							              0b11111110,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case '-':
		{
			const uint8_t letter_[8]={0b00000000,
							              0b00000000,
							              0b00000000,
							              0b01111110,
							              0b00000000,
							              0b00000000,
							              0b00000000,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case '(':
		case '[':
		case '{':
		{
			const uint8_t letter_[8]={0b00001100,
							              0b00011000,
							              0b00110000,
							              0b00110000,
							              0b00110000,
							              0b00011000,
							              0b00001100,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case ')':
		case ']':
		case '}':
		{
			const uint8_t letter_[8]={0b00110000,
							              0b00011000,
							              0b00001100,
							              0b00001100,
							              0b00001100,
							              0b00011000,
							              0b00110000,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case ',':
		{
			const uint8_t letter_[8]={0b00000000,
							              0b00000000,
							              0b00000000,
							              0b00000000,
							              0b00000000,
							              0b00011000,
							              0b00011000,
							              0b00110000};
			memcpy(letter,letter_,8);
			break;
		}

		case '.':
		{
			const uint8_t letter_[8]={0b00000000,
							              0b00000000,
							              0b00000000,
							              0b00000000,
							              0b00000000,
							              0b00011000,
							              0b00011000,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case '!':
		{
			const uint8_t letter_[8]={0b00011000,
							              0b00011000,
							              0b00011000,
							              0b00011000,
							              0b00011000,
							              0b00000000,
							              0b00011000,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case '&':
		{
			const uint8_t letter_[8]={0b00111000,
							              0b01101100,
							              0b01101000,
							              0b01110110,
							              0b11011100,
							              0b11001110,
							              0b01111011,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case '\'':
		{
			const uint8_t letter_[8]={0b00011000,
							              0b00011000,
							              0b00110000,
							              0b00000000,
							              0b00000000,
							              0b00000000,
							              0b00000000,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case '0':
		{
			const uint8_t letter_[8]={0b00111100,
							              0b01100110,
							              0b01101110,
							              0b01111110,
							              0b01110110,
							              0b01100110,
							              0b00111100,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case '1':
		{
			const uint8_t letter_[8]={0b00011000,
							              0b00111000,
							              0b01111000,
							              0b00011000,
							              0b00011000,
							              0b00011000,
							              0b00011000,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case '2':
		{
			const uint8_t letter_[8]={0b00111100,
							              0b01100110,
							              0b00000110,
							              0b00001100,
							              0b00011000,
							              0b00110000,
							              0b01111110,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case '3':
		{
			const uint8_t letter_[8]={0b00111100,
							              0b01100110,
							              0b00000110,
							              0b00011100,
							              0b00000110,
							              0b01100110,
							              0b00111100,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case '4':
		{
			const uint8_t letter_[8]={0b00011100,
							              0b00111100,
							              0b01101100,
							              0b11001100,
							              0b11111110,
							              0b00001100,
							              0b00001100,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case '5':
		{
			const uint8_t letter_[8]={0b01111110,
							              0b01100000,
							              0b01111100,
							              0b00000110,
							              0b00000110,
							              0b01100110,
							              0b00111100,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case '6':
		{
			const uint8_t letter_[8]={0b00011100,
							              0b00110000,
							              0b01100000,
							              0b01111100,
							              0b01100110,
							              0b01100110,
							              0b00111100,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case '7':
		{
			const uint8_t letter_[8]={0b01111110,
							              0b00000110,
							              0b00000110,
							              0b00001100,
							              0b00011000,
							              0b00011000,
							              0b00011000,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case '8':
		{
			const uint8_t letter_[8]={0b00111100,
							              0b01100110,
							              0b01100110,
							              0b00111100,
							              0b01100110,
							              0b01100110,
							              0b00111100,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		case '9':
		{
			const uint8_t letter_[8]={0b00111100,
							              0b01100110,
							              0b01100110,
							              0b00111110,
							              0b00000110,
							              0b00001100,
							              0b00111000,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}

		default:
		{
			const uint8_t letter_[8]={0b00000000,
							              0b00000000,
							              0b00000000,
							              0b00000000,
							              0b00000000,
							              0b00000000,
							              0b00000000,
							              0b00000000};
			memcpy(letter,letter_,8);
			break;
		}
	}

	for(uint8_t y=0;y<8;y++) {
		row=letter[y];
		for(uint8_t x=0;x<8;x++) {
			if(row & 128) {
				fbuf[y*8+x]=color;
			} else {
				fbuf[y*8+x]=bgcolor;
			}
			row=row<<1;
		}
	}
}

void mk_ili9225_text(const char *s,uint8_t x,uint8_t y,uint16_t color,uint16_t bgcolor) {
	uint16_t fbuf[8*8];
	for(uint8_t i=0;i<strlen(s);i++) {
		mk_ili9225_get_letter(fbuf,s[i],color,bgcolor);
		mk_ili9225_blit(fbuf,x,y,8,8);
		x+=8;
		if(x > (DISPLAY_WIDTH - 8u)) {
			break;
		}
	}
}