/* Board settings the SDK's drivers read: the SPI ports. Only SPI2 is used (the external flash, port 'B':
 * clock on USB D+, data out on USB D-, data in on PA13, as the vendor firmware sets it); the SDK's SPI driver
 * also refers to the other two, which are never opened. */
#include "system/includes.h"
#include "asm/spi.h"

const struct spi_platform_data spi0_p_data = { .port = 'A', .mode = SPI_MODE_BIDIR_1BIT, .role = SPI_ROLE_MASTER, .clk = 1000000 };
const struct spi_platform_data spi1_p_data = { .port = 'A', .mode = SPI_MODE_BIDIR_1BIT, .role = SPI_ROLE_MASTER, .clk = 1000000 };
const struct spi_platform_data spi2_p_data = { .port = 'B', .mode = SPI_MODE_BIDIR_1BIT, .role = SPI_ROLE_MASTER, .clk = 12000000 };
