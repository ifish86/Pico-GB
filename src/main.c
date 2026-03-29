/**
 * Copyright (C) 2022 by Mahyar Koshkouei <mk@deltabeard.com>
 * 
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted.
 * 
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES WITH
 * REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY
 * AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY SPECIAL, DIRECT,
 * INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM
 * LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR
 * OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR
 * PERFORMANCE OF THIS SOFTWARE.
 */

// Peanut-GB emulator settings
#define ENABLE_LCD	1
#define ENABLE_SOUND	1
#define ENABLE_SDCARD	1
#define PEANUT_GB_HIGH_LCD_ACCURACY 1
#define PEANUT_GB_USE_BIOS 0

/* Use DMA for all drawing to LCD. Benefits aren't fully realised at the moment
 * due to busy loops waiting for DMA completion. */
#define USE_DMA		0

/**
 * Reducing VSYNC calculation to lower multiple.
 * When setting a clock IRQ to DMG_CLOCK_FREQ_REDUCED, count to
 * SCREEN_REFRESH_CYCLES_REDUCED to obtain the time required each VSYNC.
 * DMG_CLOCK_FREQ_REDUCED = 2^18, and SCREEN_REFRESH_CYCLES_REDUCED = 4389.
 * Currently unused.
 */
#define VSYNC_REDUCTION_FACTOR 16u
#define SCREEN_REFRESH_CYCLES_REDUCED (SCREEN_REFRESH_CYCLES/VSYNC_REDUCTION_FACTOR)
#define DMG_CLOCK_FREQ_REDUCED (DMG_CLOCK_FREQ/VSYNC_REDUCTION_FACTOR)

/* C Headers */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* RP2040 Headers */
#include <hardware/pio.h>
#include <hardware/clocks.h>
#include <hardware/dma.h>
#include <hardware/spi.h>
#include <hardware/sync.h>
#include <hardware/flash.h>
#include <hardware/timer.h>
#include <hardware/vreg.h>
#include <pico/bootrom.h>
#include <pico/stdio.h>
#include <pico/stdlib.h>
#include <pico/multicore.h>
#include <sys/unistd.h>
#include <hardware/irq.h>

/* Project headers */
#include "hedley.h"
#include "minigb_apu.h"
#include "peanut_gb.h"
#include "mk_ili9225.h"
#include "sdcard.h"
#include "i2s.h"
#include "gbcolors.h"
#include "pico_boy_splash.h"

/* GPIO Connections. */
#define GPIO_UP		2
#define GPIO_DOWN	3
#define GPIO_LEFT	4
#define GPIO_RIGHT	5
#define GPIO_A		6
#define GPIO_B		7
#define GPIO_SELECT	8
#define GPIO_START	9
#define GPIO_CS		17
#define GPIO_CLK	18
#define GPIO_SDA	19
#define GPIO_RS		20
#define GPIO_RST	21
#define GPIO_LED	22

#if ENABLE_SOUND
/**
 * Global variables for audio task
 * stream contains N=AUDIO_SAMPLES samples
 * each sample is 32 bits
 * 16 bits for the left channel + 16 bits for the right channel in stereo interleaved format)
 * This is intended to be played at AUDIO_SAMPLE_RATE Hz
 */
uint16_t *stream;
#endif

/** Definition of ROM data
 * We're going to erase and reprogram a region 1Mb from the start of the flash
 * Once done, we can access this at XIP_BASE + 1Mb.
 * Game Boy DMG ROM size ranges from 32768 bytes (e.g. Tetris) to 1,048,576 bytes (e.g. Pokemod Red)
 */
#define FLASH_TARGET_OFFSET (1024 * 1024)
const uint8_t *rom = (const uint8_t *) (XIP_BASE + FLASH_TARGET_OFFSET);
static unsigned char rom_bank0[65536];

static uint8_t ram[32768];
static int lcd_line_busy = 0;
static palette_t palette;	// Colour palette
static uint8_t manual_palette_selected=0;
static uint8_t sound_volume_level = I2S_VOLUME_LEVEL_DEFAULT;
static volatile unsigned int button_press_counter = 0;

/* Counter display buffer - for rendering in separate area */
static uint16_t counter_display_buffer[176 * 30];  /* 176x30 pixels for status bar */
static volatile uint8_t counter_needs_update = 0;
static unsigned int last_counter_display_value = 0;

static struct
{
	unsigned a	: 1;
	unsigned b	: 1;
	unsigned select	: 1;
	unsigned start	: 1;
	unsigned right	: 1;
	unsigned left	: 1;
	unsigned up	: 1;
	unsigned down	: 1;
} prev_joypad_bits;

#define ROMS_PER_PAGE 22
#define SELECTOR_TITLE_Y 0
#define SELECTOR_LIST_START_Y 16
#define SELECTOR_CONFIG_LIST_START_Y 24
#define SELECTOR_FOOTER_LINE1_Y 204
#define SELECTOR_FOOTER_LINE2_Y 212

typedef enum launcher_pane_e {
	LAUNCHER_PANE_ROMS = 0,
	LAUNCHER_PANE_CONFIG,
} launcher_pane_t;

typedef enum config_menu_item_e {
	CONFIG_MENU_ITEM_VOLUME = 0,
	CONFIG_MENU_ITEM_BOOT_MODE,
	CONFIG_MENU_ITEM_COUNT,
} config_menu_item_t;

/* Multicore command structure. */
union core_cmd {
    struct {
	/* Does nothing. */
#define CORE_CMD_NOP		0
	/* Set line "data" on the LCD. Pixel data is in pixels_buffer. */
#define CORE_CMD_LCD_LINE	1
	/* Control idle mode on the LCD. Limits colours to 2 bits. */
#define CORE_CMD_IDLE_SET	2
	/* Set a specific pixel. For debugging. */
#define CORE_CMD_SET_PIXEL	3
	/* Render counter status bar. */
#define CORE_CMD_RENDER_COUNTER	4
	uint8_t cmd;
	uint8_t unused1;
	uint8_t unused2;
	uint8_t data;
    };
    uint32_t full;
};

/* Pixel data is stored in here. */
static uint8_t pixels_buffer[LCD_WIDTH];

#define putstdio(x) write(1, x, strlen(x))

/* Forward declarations */

/* Functions required for communication with the ILI9225. */
void mk_ili9225_set_rst(bool state)
{
	gpio_put(GPIO_RST, state);
}

void mk_ili9225_set_rs(bool state)
{
	gpio_put(GPIO_RS, state);
}

void mk_ili9225_set_cs(bool state)
{
	gpio_put(GPIO_CS, state);
}

void mk_ili9225_set_led(bool state)
{
	gpio_put(GPIO_LED, state);
}

void mk_ili9225_spi_write16(const uint16_t *halfwords, size_t len)
{
	spi_write16_blocking(spi0, halfwords, len);
}

void mk_ili9225_delay_ms(unsigned ms)
{
	sleep_ms(ms);
}

/**
 * Returns a byte from the ROM file at the given address.
 */
uint8_t gb_rom_read(struct gb_s *gb, const uint_fast32_t addr)
{
	(void) gb;
	if(addr < sizeof(rom_bank0))
		return rom_bank0[addr];

	return rom[addr];
}

/**
 * Returns a byte from the cartridge RAM at the given address.
 */
uint8_t gb_cart_ram_read(struct gb_s *gb, const uint_fast32_t addr)
{
	(void) gb;
	return ram[addr];
}

/**
 * Writes a given byte to the cartridge RAM at the given address.
 */
void gb_cart_ram_write(struct gb_s *gb, const uint_fast32_t addr,
		       const uint8_t val)
{
	ram[addr] = val;
}

/**
 * Ignore all errors.
 */
void gb_error(struct gb_s *gb, const enum gb_error_e gb_err, const uint16_t addr)
{
#if 1
	const char* gb_err_str[4] = {
			"UNKNOWN",
			"INVALID OPCODE",
			"INVALID READ",
			"INVALID WRITE"
		};
	printf("Error %d occurred: %s at %04X\n.\n", gb_err, gb_err_str[gb_err], addr);
//	abort();
#endif
}

#if ENABLE_LCD
void core1_lcd_draw_line(const uint_fast8_t line)
{
	static uint16_t fb[LCD_WIDTH];

	for(unsigned int x = 0; x < LCD_WIDTH; x++)
	{
		fb[x] = palette[(pixels_buffer[x] & LCD_PALETTE_ALL) >> 4]
				[pixels_buffer[x] & 3];
	}

	mk_ili9225_set_x(line + 16);
	mk_ili9225_write_pixels(fb, LCD_WIDTH);
	__atomic_store_n(&lcd_line_busy, 0, __ATOMIC_SEQ_CST);
}

_Noreturn
void main_core1(void)
{
	union core_cmd cmd;

	/* Initialise and control LCD on core 1. */
	mk_ili9225_init();

	/* Clear LCD screen. */
	mk_ili9225_fill(0x0000);

	/* Set LCD window to DMG size. */
	mk_ili9225_fill_rect(31,16,LCD_WIDTH,LCD_HEIGHT,0x0000);

	// Sleep used for debugging LCD window.
	//sleep_ms(1000);

	/* Handle commands coming from core0. */
	while(1)
	{
		cmd.full = multicore_fifo_pop_blocking();
		switch(cmd.cmd)
		{
		case CORE_CMD_LCD_LINE:
			core1_lcd_draw_line(cmd.data);
			break;

		case CORE_CMD_IDLE_SET:
			mk_ili9225_display_control(true, cmd.data);
			break;

		case CORE_CMD_RENDER_COUNTER:
		{
			/* Render counter status bar to bottom of screen (y=190-219) */
			for(uint16_t y = 0; y < 30; y++) {
				mk_ili9225_set_x(190 + y);
				mk_ili9225_write_pixels(&counter_display_buffer[y * 176], 176);
			}
			break;
		}

		case CORE_CMD_NOP:
		default:
			break;
		}
	}

	HEDLEY_UNREACHABLE();
}
#endif

#if ENABLE_LCD
void lcd_draw_line(struct gb_s *gb, const uint8_t pixels[LCD_WIDTH],
		   const uint_fast8_t line)
{
	union core_cmd cmd;

	/* Wait until previous line is sent. */
	while(__atomic_load_n(&lcd_line_busy, __ATOMIC_SEQ_CST))
		tight_loop_contents();

	memcpy(pixels_buffer, pixels, LCD_WIDTH);
	
	/* Populate command. */
	cmd.cmd = CORE_CMD_LCD_LINE;
	cmd.data = line;

	__atomic_store_n(&lcd_line_busy, 1, __ATOMIC_SEQ_CST);
	multicore_fifo_push_blocking(cmd.full);
}
#endif

#if ENABLE_SDCARD
/**
 * Load a save file from the SD card
 */
void read_cart_ram_file(struct gb_s *gb) {
	char filename[16];
	uint_fast32_t save_size;
	UINT br;
	
	gb_get_rom_name(gb,filename);
	save_size=gb_get_save_size(gb);
	if(save_size>0) {
		sd_card_t *pSD=sd_get_by_num(0);
		FRESULT fr=f_mount(&pSD->fatfs,pSD->pcName,1);
		if (FR_OK!=fr) {
			printf("E f_mount error: %s (%d)\n",FRESULT_str(fr),fr);
			return;
		}

		FIL fil;
		fr=f_open(&fil,filename,FA_READ);
		if (fr==FR_OK) {
			f_read(&fil,ram,f_size(&fil),&br);
		} else {
			printf("E f_open(%s) error: %s (%d)\n",filename,FRESULT_str(fr),fr);
		}
		
		fr=f_close(&fil);
		if(fr!=FR_OK) {
			printf("E f_close error: %s (%d)\n", FRESULT_str(fr), fr);
		}
		f_unmount(pSD->pcName);
	}
	printf("I read_cart_ram_file(%s) COMPLETE (%lu bytes)\n",filename,save_size);
}

/**
 * Write a save file to the SD card
 */
void write_cart_ram_file(struct gb_s *gb) {
	char filename[16];
	uint_fast32_t save_size;
	UINT bw;
	
	gb_get_rom_name(gb,filename);
	save_size=gb_get_save_size(gb);
	if(save_size>0) {
		sd_card_t *pSD=sd_get_by_num(0);
		FRESULT fr=f_mount(&pSD->fatfs,pSD->pcName,1);
		if (FR_OK!=fr) {
			printf("E f_mount error: %s (%d)\n",FRESULT_str(fr),fr);
			return;
		}

		FIL fil;
		fr=f_open(&fil,filename,FA_CREATE_ALWAYS | FA_WRITE);
		if (fr==FR_OK) {
			f_write(&fil,ram,save_size,&bw);
		} else {
			printf("E f_open(%s) error: %s (%d)\n",filename,FRESULT_str(fr),fr);
		}
		
		fr=f_close(&fil);
		if(fr!=FR_OK) {
			printf("E f_close error: %s (%d)\n", FRESULT_str(fr), fr);
		}
		f_unmount(pSD->pcName);
	}
	printf("I write_cart_ram_file(%s) COMPLETE (%lu bytes)\n",filename,save_size);
}

/**
 * Load a .gb rom file in flash from the SD card 
 */ 
void load_cart_rom_file(char *filename) {
	printf("DEBUG: load_cart_rom_file(%s) START\n", filename);
	UINT br;
	uint8_t buffer[FLASH_SECTOR_SIZE];
	sd_card_t *pSD=sd_get_by_num(0);
	
	printf("DEBUG: Mounting SD card...\n");
	FRESULT fr=f_mount(&pSD->fatfs,pSD->pcName,1);
	if (FR_OK!=fr) {
		printf("E f_mount error: %s (%d)\n",FRESULT_str(fr),fr);
		return;
	}
	printf("DEBUG: SD card mounted\n");
	
	FIL fil;
	printf("DEBUG: Opening ROM file: %s\n", filename);
	fr=f_open(&fil,filename,FA_READ);
	if (fr==FR_OK) {
		uint32_t file_size = f_size(&fil);
		printf("DEBUG: ROM file opened, size: %lu bytes\n", file_size);
		
		// Sanity check: GB ROMs should be at least 32KB
		if (file_size < 32768) {
			printf("ERROR: ROM file too small (%lu bytes). Aborting.\n", file_size);
			f_close(&fil);
			f_unmount(pSD->pcName);
			return;
		}
		
		// Sanity check: Can't exceed available flash (1MB at offset 1MB)
		if (FLASH_TARGET_OFFSET + file_size > PICO_FLASH_SIZE_BYTES) {
			printf("ERROR: ROM + offset (0x%lx + 0x%lx) exceeds flash size (0x%x). Aborting.\n", 
				FLASH_TARGET_OFFSET, file_size, PICO_FLASH_SIZE_BYTES);
			f_close(&fil);
			f_unmount(pSD->pcName);
			return;
		}
		
		printf("DEBUG: FLASH_TARGET_OFFSET = 0x%lx, PICO_FLASH_SIZE = 0x%x\n", FLASH_TARGET_OFFSET, PICO_FLASH_SIZE_BYTES);
		printf("DEBUG: Starting sector erase/program...\n");
		
		uint32_t flash_target_offset=FLASH_TARGET_OFFSET;
		uint32_t sector_count=0;
		uint32_t max_sectors = (1024 * 1024) / FLASH_SECTOR_SIZE;  // Max 1MB ROM
		
		for(;;) {
			printf("DEBUG: Reading sector %lu...\n", sector_count + 1);
			f_read(&fil,buffer,sizeof buffer,&br);
			printf("DEBUG: Read %u bytes\n", br);
			if(br==0) {
				printf("DEBUG: End of file reached\n");
				break;
			}
			
			sector_count++;
			
			// Safety check: abort if we exceed 1MB
			if (sector_count > max_sectors) {
				printf("ERROR: ROM exceeds maximum size (>1MB). Aborting.\n");
				break;
			}
			
			if(sector_count % 10 == 0) {
				printf("DEBUG: Programmed sector %lu (%lu bytes total)\n", sector_count, sector_count * FLASH_SECTOR_SIZE);
			}

			printf("DEBUG: Erasing flash at offset 0x%lx\n", flash_target_offset);
			fflush(stdout);
			
			// Disable interrupts to prevent USB/other interference with flash ops
			uint32_t irq_status = save_and_disable_interrupts();
			
			uint64_t erase_start = time_us_64();
			flash_range_erase(flash_target_offset,FLASH_SECTOR_SIZE);
			uint64_t erase_time = time_us_64() - erase_start;
			
			// Re-enable interrupts
			restore_interrupts(irq_status);
			
			printf("DEBUG: Erase complete (%llu us), programming...\n", erase_time);
			fflush(stdout);
			
			// Disable interrupts again for program
			irq_status = save_and_disable_interrupts();
			
			uint64_t prog_start = time_us_64();
			flash_range_program(flash_target_offset,buffer,FLASH_SECTOR_SIZE);
			uint64_t prog_time = time_us_64() - prog_start;
			
			// Re-enable interrupts
			restore_interrupts(irq_status);
			
			printf("DEBUG: Program complete (%llu us)\n", prog_time);
			fflush(stdout);

			/* Next sector */
			flash_target_offset+=FLASH_SECTOR_SIZE;
		}
		printf("DEBUG: All sectors programmed. Total: %lu sectors\n", sector_count);
	} else {
		printf("E f_open(%s) error: %s (%d)\n",filename,FRESULT_str(fr),fr);
	}
	
	printf("DEBUG: Closing ROM file...\n");
	fr=f_close(&fil);
	if(fr!=FR_OK) {
		printf("E f_close error: %s (%d)\n", FRESULT_str(fr), fr);
	}
	printf("DEBUG: Unmounting SD card...\n");
	f_unmount(pSD->pcName);

	printf("I load_cart_rom_file(%s) COMPLETE (%lu bytes)\n",filename,br);
}

/**
 * Function used by the rom file selector to display one page of .gb rom files
 */
uint16_t rom_file_selector_display_page(char filename[ROMS_PER_PAGE][256],uint16_t num_page) {
	sd_card_t *pSD=sd_get_by_num(0);
    DIR dj;
    FILINFO fno;
    FRESULT fr;

    fr=f_mount(&pSD->fatfs,pSD->pcName,1);
    if (FR_OK!=fr) {
        printf("E f_mount error: %s (%d)\n",FRESULT_str(fr),fr);
        return 0;
    }

	/* clear the filenames array */
	for(uint8_t ifile=0;ifile<ROMS_PER_PAGE;ifile++) {
		strcpy(filename[ifile],"");
	}

    /* search *.gb files */
	uint16_t num_file=0;
	fr=f_findfirst(&dj, &fno, "", "*.gb");

	/* skip the first N pages */
	if(num_page>0) {
		while(num_file<num_page*ROMS_PER_PAGE && fr == FR_OK && fno.fname[0]) {
			num_file++;
			fr=f_findnext(&dj, &fno);
		}
	}

	/* store the filenames of this page */
	num_file=0;
    while(num_file<ROMS_PER_PAGE && fr == FR_OK && fno.fname[0]) {
		strcpy(filename[num_file],fno.fname);
        num_file++;
        fr=f_findnext(&dj, &fno);
    }
	f_closedir(&dj);
	f_unmount(pSD->pcName);

	return num_file;
}

static void rom_file_selector_cycle_volume(bool forward)
{
	if(forward) {
		sound_volume_level = (sound_volume_level + 1) % I2S_VOLUME_LEVEL_COUNT;
	} else if(sound_volume_level == 0) {
		sound_volume_level = I2S_VOLUME_LEVEL_COUNT - 1;
	} else {
		sound_volume_level--;
	}
}

static void rom_file_selector_draw_text(const char *text, uint16_t x,
						 uint16_t y, bool highlighted)
{
	mk_ili9225_text(text, x, y, 0xFFFF, highlighted ? 0xF800 : 0x0000);
}

static void display_boot_mode_screen(void)
{
	mk_ili9225_fill(0x0000);
	mk_ili9225_text("BOOT MODE", 0, 0, 0x07E0, 0x0000);
	mk_ili9225_text("Entering USB update", 0, 32, 0xFFFF, 0x0000);
	mk_ili9225_text("mode...", 0, 40, 0xFFFF, 0x0000);
	mk_ili9225_text("Connect new firmware", 0, 64, 0xFFFF, 0x0000);
	mk_ili9225_text("over USB.", 0, 72, 0xFFFF, 0x0000);
	mk_ili9225_text("Display should remain", 0, 96, 0xFFFF, 0x0000);
	mk_ili9225_text("until power changes.", 0, 104, 0xFFFF, 0x0000);
	sleep_ms(500);
}

static void rom_file_selector_render(char filename[ROMS_PER_PAGE][256],
					  uint16_t num_file, uint16_t num_page,
					  uint8_t selected_rom, launcher_pane_t active_pane,
					  config_menu_item_t selected_config_item)
{
	char page_text[24];
	char volume_text[32];

	mk_ili9225_fill(0x0000);

	if(active_pane == LAUNCHER_PANE_ROMS) {
		mk_ili9225_text("ROMS", 0, SELECTOR_TITLE_Y, 0x07E0, 0x0000);
		snprintf(page_text, sizeof(page_text), "Page %u", (unsigned)num_page + 1);
		mk_ili9225_text(page_text, 112, SELECTOR_TITLE_Y, 0x07E0, 0x0000);

		if(num_file == 0) {
			mk_ili9225_text("No ROM files found", 0, SELECTOR_LIST_START_Y, 0xFFFF, 0x0000);
		} else {
			for(uint8_t ifile = 0; ifile < num_file; ifile++) {
				rom_file_selector_draw_text(filename[ifile], 0,
					SELECTOR_LIST_START_Y + (ifile * 8),
					ifile == selected_rom);
			}
		}
	} else {
		mk_ili9225_text("CONFIG", 0, SELECTOR_TITLE_Y, 0x07E0, 0x0000);
		snprintf(volume_text, sizeof(volume_text), "Sound Volume: %u%%",
			(unsigned)i2s_volume_level_to_percent(sound_volume_level));
		rom_file_selector_draw_text(volume_text, 0, SELECTOR_CONFIG_LIST_START_Y,
			selected_config_item == CONFIG_MENU_ITEM_VOLUME);
		rom_file_selector_draw_text("USB Boot Mode", 0, SELECTOR_CONFIG_LIST_START_Y + 16,
			selected_config_item == CONFIG_MENU_ITEM_BOOT_MODE);
	}

	mk_ili9225_text("A to Select", 0, SELECTOR_FOOTER_LINE1_Y, 0xFFFF, 0x0000);
	mk_ili9225_text("B to toggle roms/config", 0, SELECTOR_FOOTER_LINE2_Y, 0xFFFF, 0x0000);
}

/**
 * Display the Pico-Boy splash screen for 3 seconds
 */
void display_splash_screen() {
	// Display the embedded splash image centered on screen (176x220)
	// Image is 100x100, so center at (60, 38)
	mk_ili9225_blit((uint16_t *)splash_image, 60, 38, SPLASH_WIDTH, SPLASH_HEIGHT);
	
	// Display splash for 3 seconds
	sleep_ms(3000);
	
	// Clear screen
	mk_ili9225_fill(0x0000);
	
	printf("I splash: Splash screen displayed\n");
}

/**
 * Display loading screen with splash logo and ROM name
 */
void display_loading_rom_screen(char *rom_name) {
	printf("DEBUG: display_loading_rom_screen(%s) START\n", rom_name);
	
	// Clear screen
	printf("DEBUG: Clearing screen\n");
	mk_ili9225_fill(0x0000);
	
	// Display the splash image (same position as startup)
	printf("DEBUG: Drawing splash image\n");
	mk_ili9225_blit((uint16_t *)splash_image, 60, 38, SPLASH_WIDTH, SPLASH_HEIGHT);
	
	// Display "Loading ROM" text centered below splash
	printf("DEBUG: Drawing 'Loading ROM' text\n");
	mk_ili9225_text("Loading ROM", 55, 150, 0xFFFF, 0x0000);
	
	// Display ROM name centered below that (y=160)
	printf("DEBUG: Drawing ROM name: %s\n", rom_name);
	int rom_name_len = strlen(rom_name);
	int rom_name_pixels = rom_name_len * 6;
	int rom_name_x = (176 - rom_name_pixels) / 2;
	if (rom_name_x < 0) rom_name_x = 0;
	
	mk_ili9225_text(rom_name, rom_name_x, 160, 0x07E0, 0x0000);
	printf("DEBUG: display_loading_rom_screen COMPLETE\n");
}



/**
 * The ROM selector displays pages of up to 22 rom files
 * allowing the user to select which rom file to start
 * Copy your *.gb rom files to the root directory of the SD card
 */
void rom_file_selector() {
	printf("DEBUG: rom_file_selector() START\n");
	uint16_t num_page = 0;
	char filename[ROMS_PER_PAGE][256];
	uint16_t num_file;
	uint8_t selected_rom = 0;
	launcher_pane_t active_pane = LAUNCHER_PANE_ROMS;
	config_menu_item_t selected_config_item = CONFIG_MENU_ITEM_VOLUME;
	
	printf("DEBUG: Displaying ROM file page\n");
	/* display the first page with up to 22 rom files */
	num_file=rom_file_selector_display_page(filename,num_page);
	printf("DEBUG: Found %u ROM files\n", num_file);
	rom_file_selector_render(filename, num_file, num_page, selected_rom, active_pane,
		selected_config_item);

	/* get user's input */
	bool up,down,left,right,a,b,start;
	while(true) {
		up=gpio_get(GPIO_UP);
		down=gpio_get(GPIO_DOWN);
		left=gpio_get(GPIO_LEFT);
		right=gpio_get(GPIO_RIGHT);
		a=gpio_get(GPIO_A);
		b=gpio_get(GPIO_B);
		start=gpio_get(GPIO_START);
		if(!start) {
			/* re-start the last game (no need to reprogram flash) */
			break;
		}

		if(!b) {
			active_pane = (active_pane == LAUNCHER_PANE_ROMS) ?
				LAUNCHER_PANE_CONFIG : LAUNCHER_PANE_ROMS;
			rom_file_selector_render(filename, num_file, num_page, selected_rom, active_pane,
				selected_config_item);
			sleep_ms(150);
			continue;
		}

		if(!a) {
			if(active_pane == LAUNCHER_PANE_ROMS && num_file > 0) {
				display_loading_rom_screen(filename[selected_rom]);
				load_cart_rom_file(filename[selected_rom]);
				break;
			}

			if(active_pane == LAUNCHER_PANE_CONFIG) {
				if(selected_config_item == CONFIG_MENU_ITEM_VOLUME) {
					rom_file_selector_cycle_volume(true);
					rom_file_selector_render(filename, num_file, num_page, selected_rom, active_pane,
						selected_config_item);
					sleep_ms(150);
					continue;
				}

				if(selected_config_item == CONFIG_MENU_ITEM_BOOT_MODE) {
					display_boot_mode_screen();
					reset_usb_boot(0, 0);
				}

				sleep_ms(150);
				continue;
			}
		}

		if(!down && active_pane == LAUNCHER_PANE_ROMS && num_file > 0) {
			/* select the next rom */
			selected_rom++;
			if(selected_rom>=num_file) selected_rom=0;
			rom_file_selector_render(filename, num_file, num_page, selected_rom, active_pane,
				selected_config_item);
			sleep_ms(150);
		}
		if(!up && active_pane == LAUNCHER_PANE_ROMS && num_file > 0) {
			/* select the previous rom */
			if(selected_rom==0) {
				selected_rom=num_file-1;
			} else {
				selected_rom--;
			}
			rom_file_selector_render(filename, num_file, num_page, selected_rom, active_pane,
				selected_config_item);
			sleep_ms(150);
		}
		if(!right && active_pane == LAUNCHER_PANE_ROMS) {
			/* select the next page */
			num_page++;
			num_file=rom_file_selector_display_page(filename,num_page);
			if(num_file==0) {
				/* no files in this page, go to the previous page */
				num_page--;
				num_file=rom_file_selector_display_page(filename,num_page);
			}
			/* select the first file */
			selected_rom=0;
			rom_file_selector_render(filename, num_file, num_page, selected_rom, active_pane,
				selected_config_item);
			sleep_ms(150);
		}
		if((!left) && active_pane == LAUNCHER_PANE_ROMS && num_page>0) {
			/* select the previous page */
			num_page--;
			num_file=rom_file_selector_display_page(filename,num_page);
			/* select the first file */
			selected_rom=0;
			rom_file_selector_render(filename, num_file, num_page, selected_rom, active_pane,
				selected_config_item);
			sleep_ms(150);
		}
		if(!down && active_pane == LAUNCHER_PANE_CONFIG) {
			selected_config_item++;
			if(selected_config_item >= CONFIG_MENU_ITEM_COUNT) {
				selected_config_item = 0;
			}
			rom_file_selector_render(filename, num_file, num_page, selected_rom, active_pane,
				selected_config_item);
			sleep_ms(150);
		}
		if(!up && active_pane == LAUNCHER_PANE_CONFIG) {
			if(selected_config_item == 0) {
				selected_config_item = CONFIG_MENU_ITEM_COUNT - 1;
			} else {
				selected_config_item--;
			}
			rom_file_selector_render(filename, num_file, num_page, selected_rom, active_pane,
				selected_config_item);
			sleep_ms(150);
		}
		if(!right && active_pane == LAUNCHER_PANE_CONFIG &&
			selected_config_item == CONFIG_MENU_ITEM_VOLUME) {
			rom_file_selector_cycle_volume(true);
			rom_file_selector_render(filename, num_file, num_page, selected_rom, active_pane,
				selected_config_item);
			sleep_ms(150);
		}
		if(!left && active_pane == LAUNCHER_PANE_CONFIG &&
			selected_config_item == CONFIG_MENU_ITEM_VOLUME) {
			rom_file_selector_cycle_volume(false);
			rom_file_selector_render(filename, num_file, num_page, selected_rom, active_pane,
				selected_config_item);
			sleep_ms(150);
		}
		tight_loop_contents();
	}
}

#endif

int main(void)
{
	static struct gb_s gb;
	enum gb_init_error_e ret;
	
	/* Overclock. */
	{
		const unsigned vco = 1596*1000*1000;	/* 266MHz */
		const unsigned div1 = 6, div2 = 1;

		vreg_set_voltage(VREG_VOLTAGE_1_15);
		sleep_ms(2);
		set_sys_clock_pll(vco, div1, div2);
		sleep_ms(2);
	}

	/* Initialise USB serial connection for debugging. */
	stdio_init_all();
	sleep_ms(500);  // Give USB time to connect
	printf("DEBUG: Pico starting...\n");
	time_init();
	// sleep_ms(5000);
	printf("DEBUG: Time initialized\n");
	putstdio("INIT: ");

	/* Initialise GPIO pins. */
	gpio_set_function(GPIO_UP, GPIO_FUNC_SIO);
	gpio_set_function(GPIO_DOWN, GPIO_FUNC_SIO);
	gpio_set_function(GPIO_LEFT, GPIO_FUNC_SIO);
	gpio_set_function(GPIO_RIGHT, GPIO_FUNC_SIO);
	gpio_set_function(GPIO_A, GPIO_FUNC_SIO);
	gpio_set_function(GPIO_B, GPIO_FUNC_SIO);
	gpio_set_function(GPIO_SELECT, GPIO_FUNC_SIO);
	gpio_set_function(GPIO_START, GPIO_FUNC_SIO);
	gpio_set_function(GPIO_CS, GPIO_FUNC_SIO);
	gpio_set_function(GPIO_CLK, GPIO_FUNC_SPI);
	gpio_set_function(GPIO_SDA, GPIO_FUNC_SPI);
	gpio_set_function(GPIO_RS, GPIO_FUNC_SIO);
	gpio_set_function(GPIO_RST, GPIO_FUNC_SIO);
	gpio_set_function(GPIO_LED, GPIO_FUNC_SIO);

	gpio_set_dir(GPIO_UP, false);
	gpio_set_dir(GPIO_DOWN, false);
	gpio_set_dir(GPIO_LEFT, false);
	gpio_set_dir(GPIO_RIGHT, false);
	gpio_set_dir(GPIO_A, false);
	gpio_set_dir(GPIO_B, false);
	gpio_set_dir(GPIO_SELECT, false);
	gpio_set_dir(GPIO_START, false);
	gpio_set_dir(GPIO_CS, true);
	gpio_set_dir(GPIO_RS, true);
	gpio_set_dir(GPIO_RST, true);
	gpio_set_dir(GPIO_LED, true);
	gpio_set_slew_rate(GPIO_CLK, GPIO_SLEW_RATE_FAST);
	gpio_set_slew_rate(GPIO_SDA, GPIO_SLEW_RATE_FAST);
	
	gpio_pull_up(GPIO_UP);
	gpio_pull_up(GPIO_DOWN);
	gpio_pull_up(GPIO_LEFT);
	gpio_pull_up(GPIO_RIGHT);
	gpio_pull_up(GPIO_A);
	gpio_pull_up(GPIO_B);
	gpio_pull_up(GPIO_SELECT);
	gpio_pull_up(GPIO_START);

	/* Set SPI clock to use high frequency. */
	clock_configure(clk_peri, 0,
			CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS,
			125 * 1000 * 1000, 125 * 1000 * 1000);
	spi_init(spi0, 30*1000*1000);
	spi_set_format(spi0, 16, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);

#if ENABLE_SOUND
	// Allocate memory for the stream buffer
	stream=malloc(AUDIO_BUFFER_SIZE_BYTES);
    assert(stream!=NULL);
    memset(stream,0,AUDIO_BUFFER_SIZE_BYTES);  // Zero out the stream buffer
	
	// Initialize I2S sound driver
	i2s_config_t i2s_config = i2s_get_default_config();
	i2s_config.sample_freq=AUDIO_SAMPLE_RATE;
	i2s_config.dma_trans_count =AUDIO_SAMPLES;
	i2s_volume(&i2s_config,sound_volume_level);
	i2s_init(&i2s_config);
#endif

while(true)
{
#if ENABLE_LCD
#if ENABLE_SDCARD
	printf("DEBUG: Initializing LCD...\n");
	/* ROM File selector */
	mk_ili9225_init();
	printf("DEBUG: LCD initialized\n");
	mk_ili9225_fill(0x0000);
	printf("DEBUG: LCD cleared\n");
	
	/* Display splash screen for 3 seconds */
	printf("DEBUG: Displaying splash screen\n");
	display_splash_screen();
	printf("DEBUG: Splash complete\n");
	
	printf("DEBUG: Starting ROM selector\n");
	rom_file_selector();
	printf("DEBUG: ROM selector exited\n");
#if ENABLE_SOUND
	i2s_volume(&i2s_config, sound_volume_level);
#endif
#endif
#endif

	/* Initialise GB context. */
	memcpy(rom_bank0, rom, sizeof(rom_bank0));
	ret = gb_init(&gb, &gb_rom_read, &gb_cart_ram_read,
		      &gb_cart_ram_write, &gb_error, NULL);
	putstdio("GB ");

	if(ret != GB_INIT_NO_ERROR)
	{
		printf("Error: %d\n", ret);
		sleep_ms(2000);
		goto out;
	}

	/* Automatically assign a colour palette to the game */
	char rom_title[16];
	auto_assign_palette(palette, gb_colour_hash(&gb),gb_get_rom_name(&gb,rom_title));
	
#if ENABLE_LCD
	gb_init_lcd(&gb, &lcd_draw_line);

	/* Start Core1, which processes requests to the LCD. */
	putstdio("CORE1 ");
	multicore_launch_core1(main_core1);
	
	putstdio("LCD ");
	/* Core1 now controls LCD - stop display updates to avoid conflicts */
#endif

#if ENABLE_SOUND
	// Initialize audio emulation
	audio_init();
	
	putstdio("AUDIO ");
#endif

#if ENABLE_SDCARD
	/* Load Save File. */
	read_cart_ram_file(&gb);
#endif

	putstdio("\n> ");
	printf("DEBUG: Starting emulation loop...\n");
	uint_fast32_t frames = 0;
	uint64_t start_time = time_us_64();
	button_press_counter = 0; // Reset counter when ROM loads
	while(1)
	{
		int input;

		gb.gb_frame = 0;

		do {
			__gb_step_cpu(&gb);
			tight_loop_contents();
		} while(HEDLEY_LIKELY(gb.gb_frame == 0));

		frames++;
#if ENABLE_SOUND
		if(!gb.direct.frame_skip) {
			audio_callback(NULL, stream, AUDIO_BUFFER_SIZE_BYTES);
			i2s_dma_write(&i2s_config, stream);
		}
#endif

		/* Update buttons state */
		prev_joypad_bits.up=gb.direct.joypad_bits.up;
		prev_joypad_bits.down=gb.direct.joypad_bits.down;
		prev_joypad_bits.left=gb.direct.joypad_bits.left;
		prev_joypad_bits.right=gb.direct.joypad_bits.right;
		prev_joypad_bits.a=gb.direct.joypad_bits.a;
		prev_joypad_bits.b=gb.direct.joypad_bits.b;
		prev_joypad_bits.select=gb.direct.joypad_bits.select;
		prev_joypad_bits.start=gb.direct.joypad_bits.start;
		gb.direct.joypad_bits.up=gpio_get(GPIO_UP);
		gb.direct.joypad_bits.down=gpio_get(GPIO_DOWN);
		gb.direct.joypad_bits.left=gpio_get(GPIO_LEFT);
		gb.direct.joypad_bits.right=gpio_get(GPIO_RIGHT);
		gb.direct.joypad_bits.a=gpio_get(GPIO_A);
		gb.direct.joypad_bits.b=gpio_get(GPIO_B);
		gb.direct.joypad_bits.select=gpio_get(GPIO_SELECT);
		gb.direct.joypad_bits.start=gpio_get(GPIO_START);

		/* Detect button presses and increment counter */
		if((!gb.direct.joypad_bits.up && prev_joypad_bits.up) ||
		   (!gb.direct.joypad_bits.down && prev_joypad_bits.down) ||
		   (!gb.direct.joypad_bits.left && prev_joypad_bits.left) ||
		   (!gb.direct.joypad_bits.right && prev_joypad_bits.right) ||
		   (!gb.direct.joypad_bits.a && prev_joypad_bits.a) ||
		   (!gb.direct.joypad_bits.b && prev_joypad_bits.b) ||
		   (!gb.direct.joypad_bits.select && prev_joypad_bits.select) ||
		   (!gb.direct.joypad_bits.start && prev_joypad_bits.start)) {
			button_press_counter++;
			counter_needs_update = 1;  /* Flag to render status bar */
		}
		
		/* Periodically update counter display (every 10 frames = ~600ms at 60fps) */
		if(counter_needs_update && (frames % 10 == 0)) {
			/* Render counter value as colored boxes in the buffer */
			uint16_t count_color = 0xF800;  /* Red color */
			memset(counter_display_buffer, 0, sizeof(counter_display_buffer));  /* Clear to black */
			
			/* Draw boxes representing count (each box = 1 press, max 80 boxes) */
			uint16_t boxes = button_press_counter > 80 ? 80 : button_press_counter;
			for(uint16_t i = 0; i < boxes; i++) {
				uint16_t box_x = (i % 16) * 11;  /* 16 boxes per row */
				uint16_t box_y = (i / 16) * 7;   /* Multiple rows */
				
				/* Draw 10x6 box */
				for(uint16_t y = box_y; y < box_y + 6 && y < 30; y++) {
					for(uint16_t x = box_x; x < box_x + 10 && x < 176; x++) {
						counter_display_buffer[y * 176 + x] = count_color;
					}
				}
			}
			
			/* Send render command to core1 */
			union core_cmd cmd;
			cmd.cmd = CORE_CMD_RENDER_COUNTER;
			cmd.data = 0;
			multicore_fifo_push_blocking(cmd.full);
			counter_needs_update = 0;
		}

		/* hotkeys (select + * combo)*/
		if(!gb.direct.joypad_bits.select) {
#if ENABLE_SOUND
			if(!gb.direct.joypad_bits.up && prev_joypad_bits.up) {
				/* select + up: increase sound volume */
				i2s_increase_volume(&i2s_config);
				sound_volume_level = i2s_config.volume_level;
			}
			if(!gb.direct.joypad_bits.down && prev_joypad_bits.down) {
				/* select + down: decrease sound volume */
				i2s_decrease_volume(&i2s_config);
				sound_volume_level = i2s_config.volume_level;
			}
#endif
			if(!gb.direct.joypad_bits.right && prev_joypad_bits.right) {
				/* select + right: select the next manual color palette */
				if(manual_palette_selected<12) {
					manual_palette_selected++;
					manual_assign_palette(palette,manual_palette_selected);
				}	
			}
			if(!gb.direct.joypad_bits.left && prev_joypad_bits.left) {
				/* select + left: select the previous manual color palette */
				if(manual_palette_selected>0) {
					manual_palette_selected--;
					manual_assign_palette(palette,manual_palette_selected);
				}
			}
			if(!gb.direct.joypad_bits.start && prev_joypad_bits.start) {
				/* select + start: save ram and resets to the game selection menu */
#if ENABLE_SDCARD				
				write_cart_ram_file(&gb);
#endif				
				goto out;
			}
			if(!gb.direct.joypad_bits.a && prev_joypad_bits.a) {
				/* select + A: enable/disable frame-skip => fast-forward */
				gb.direct.frame_skip=!gb.direct.frame_skip;
				printf("I gb.direct.frame_skip = %d\n",gb.direct.frame_skip);
			}
		}

		/* Serial monitor commands */ 
		input = getchar_timeout_us(0);
		if(input == PICO_ERROR_TIMEOUT)
			continue;

		switch(input)
		{
#if 0
		static bool invert = false;
		static bool sleep = false;
		static uint8_t freq = 1;
		static ili9225_color_mode_e colour = ILI9225_COLOR_MODE_FULL;

		case 'i':
			invert = !invert;
			mk_ili9225_display_control(invert, colour);
			break;

		case 'f':
			freq++;
			freq &= 0x0F;
			mk_ili9225_set_drive_freq(freq);
			printf("Freq %u\n", freq);
			break;
#endif
		case 'c':
		{
			static ili9225_color_mode_e mode = ILI9225_COLOR_MODE_FULL;
			union core_cmd cmd;

			mode = !mode;
			cmd.cmd = CORE_CMD_IDLE_SET;
			cmd.data = mode;
			multicore_fifo_push_blocking(cmd.full);
			break;
		}

		case 'i':
			gb.direct.interlace = !gb.direct.interlace;
			break;

		case 'f':
			gb.direct.frame_skip = !gb.direct.frame_skip;
			break;

		case 'b':
		{
			uint64_t end_time;
			uint32_t diff;
			uint32_t fps;

			end_time = time_us_64();
			diff = end_time-start_time;
			fps = ((uint64_t)frames*1000*1000)/diff;
			printf("Frames: %u\n"
				"Time: %lu us\n"
				"FPS: %lu\n",
				frames, diff, fps);
			stdio_flush();
			frames = 0;
			start_time = time_us_64();
			break;
		}

		case '\n':
		case '\r':
		{
			gb.direct.joypad_bits.start = 0;
			break;
		}

		case '\b':
		{
			gb.direct.joypad_bits.select = 0;
			break;
		}

		case '8':
		{
			gb.direct.joypad_bits.up = 0;
			break;
		}

		case '2':
		{
			gb.direct.joypad_bits.down = 0;
			break;
		}

		case '4':
		{
			gb.direct.joypad_bits.left= 0;
			break;
		}

		case '6':
		{
			gb.direct.joypad_bits.right = 0;
			break;
		}

		case 'z':
		case 'w':
		{
			gb.direct.joypad_bits.a = 0;
			break;
		}

		case 'x':
		{
			gb.direct.joypad_bits.b = 0;
			break;
		}

		case 'q':
			goto out;

		default:
			break;
		}
	}
out:
	puts("\nEmulation Ended");
	/* stop lcd task running on core 1 */
	multicore_reset_core1(); 

}

}
