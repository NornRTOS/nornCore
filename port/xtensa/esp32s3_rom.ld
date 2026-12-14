/* ESP32-S3 ROM functions (addresses from ESP-IDF v5.5.2 esp32s3.rom.ld). The cache and
   SPI flash ones are for nornInternal/nornCore/port_plan.md step 2; listed now so that
   the port files link the same way on both chips. */
PROVIDE ( ets_delay_us = 0x40000600 );
PROVIDE ( ets_update_cpu_frequency = 0x40001a4c );
PROVIDE ( software_reset = 0x400006d8 );
PROVIDE ( ets_set_appcpu_boot_addr = 0x40000720 );
PROVIDE ( rom_i2c_writeReg = 0x40005d60 );
PROVIDE ( rom_i2c_readReg = 0x40005d48 );
/* Cache: two caches on the S3, with the MMU set per bus. */
PROVIDE ( Cache_Invalidate_ICache_All = 0x400016d4 );
PROVIDE ( Cache_Invalidate_DCache_All = 0x400016e0 );
PROVIDE ( Cache_WriteBack_All = 0x400016f8 );
PROVIDE ( Cache_Disable_ICache = 0x4000186c );
PROVIDE ( Cache_Enable_ICache = 0x40001878 );
PROVIDE ( Cache_Disable_DCache = 0x40001884 );
PROVIDE ( Cache_Enable_DCache = 0x40001890 );
PROVIDE ( Cache_Resume_ICache = 0x400018a8 );
PROVIDE ( Cache_Resume_DCache = 0x400018c0 );
PROVIDE ( Cache_Ibus_MMU_Set = 0x400019a4 );
PROVIDE ( Cache_Dbus_MMU_Set = 0x400019b0 );
/* SPI flash driver of the ROM (results 0 ok, 1 error, 2 timeout). The chip descriptor is
   behind the pointer rom_spiflash_legacy_data. */
PROVIDE ( esp_rom_spiflash_read = 0x40000a20 );
PROVIDE ( esp_rom_spiflash_write = 0x40000a14 );
PROVIDE ( esp_rom_spiflash_erase_sector = 0x400009fc );
PROVIDE ( esp_rom_spiflash_read_status = 0x40000ab0 );
PROVIDE ( esp_rom_spiflash_write_status = 0x40000ac8 );
PROVIDE ( esp_rom_spiflash_unlock = 0x40000a2c );
PROVIDE ( rom_spiflash_legacy_data = 0x3fceffe4 );
